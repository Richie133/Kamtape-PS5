// SPDX-License-Identifier: GPL-3.0-or-later
#include "kt/player.hpp"
#include "kt/audio.hpp"
#include "kt/http.hpp"
#include "kt/media.hpp"
#include <GL/glcorearb.h>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace hui::kt
{
namespace
{
// FFmpeg only sees this seekable byte source. It cannot open URLs from the media.
struct Source
{
    std::string url;
    const std::atomic<bool> &cancel;
    http::Range range;
    int64_t cursor = 0, base = 0;

    static int read(void *ptr, uint8_t *dst, int count)
    {
        auto &s = *static_cast<Source *>(ptr);
        if (s.cancel)
            return AVERROR_EXIT;
        if (s.cursor >= s.range.size)
            return AVERROR_EOF;
        if (s.cursor < s.base || s.cursor - s.base >= static_cast<int64_t>(s.range.bytes.size()))
        {
            auto chunk = http::media_range(s.url, s.cursor, s.cancel);
            if (chunk.size != s.range.size || chunk.bytes.empty())
                return AVERROR(EIO);
            s.base = s.cursor;
            s.range = std::move(chunk);
        }
        const size_t offset = s.cursor - s.base;
        count = std::min(count, static_cast<int>(s.range.bytes.size() - offset));
        std::memcpy(dst, s.range.bytes.data() + offset, count);
        s.cursor += count;
        return count;
    }

    static int64_t seek(void *ptr, int64_t off, int mode)
    {
        auto &s = *static_cast<Source *>(ptr);
        mode &= ~AVSEEK_FORCE;
        if (mode == AVSEEK_SIZE)
            return s.range.size;
        if (mode != SEEK_SET && mode != SEEK_CUR && mode != SEEK_END)
            return AVERROR(EINVAL);
        int64_t origin = mode == SEEK_CUR ? s.cursor : mode == SEEK_END ? s.range.size : 0;
        if (off < -origin || off > s.range.size - origin)
            return AVERROR(EINVAL);
        return s.cursor = origin + off;
    }
};

struct Decoder
{
    AVFormatContext *format = avformat_alloc_context();
    AVIOContext *io = nullptr;
    AVCodecContext *video = nullptr, *sound = nullptr;
    AVPacket *packet = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    SwsContext *scale = nullptr;
    SwrContext *resample = nullptr;
    int vi = -1, ai = -1;

    ~Decoder()
    {
        av_frame_free(&frame);
        av_packet_free(&packet);
        swr_free(&resample);
        sws_freeContext(scale);
        avcodec_free_context(&video);
        avcodec_free_context(&sound);
        avformat_close_input(&format);
        if (io)
            av_freep(&io->buffer);
        avio_context_free(&io);
    }

    bool open_track(int index, AVCodecContext *&ctx)
    {
        auto *params = format->streams[index]->codecpar;
        auto *codec = avcodec_find_decoder(params->codec_id);
        if (!codec || !(ctx = avcodec_alloc_context3(codec)) ||
            avcodec_parameters_to_context(ctx, params) < 0)
            return false;
        ctx->thread_count = 1;
        ctx->max_pixels = 2048 * 1152;
        ctx->pkt_timebase = format->streams[index]->time_base;
        return avcodec_open2(ctx, codec, nullptr) >= 0;
    }

    bool open(Source &src, double at)
    {
        if (!format || !frame || !packet || src.range.bytes.empty())
            return false;
        auto *buf = static_cast<uint8_t *>(av_malloc(32768));
        if (!buf)
            return false;
        io = avio_alloc_context(buf, 32768, 0, &src, Source::read, nullptr, Source::seek);
        if (!io)
        {
            av_free(buf);
            return false;
        }
        format->pb = io;
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        format->probesize = 2 << 20;
        format->max_analyze_duration = 3 * AV_TIME_BASE;
        format->max_streams = 16;
        AVDictionary *options = nullptr;
        av_dict_set(&options, "format_whitelist", "matroska,webm,mov,mp4,m4a,3gp,3g2,mj2,flv", 0);
        av_dict_set(&options, "protocol_whitelist", "none", 0);
        int rc = avformat_open_input(&format, nullptr, nullptr, &options);
        av_dict_free(&options);
        if (rc < 0 || avformat_find_stream_info(format, nullptr) < 0)
            return false;
        vi = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        ai = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, vi, nullptr, 0);
        if (vi < 0 || !open_track(vi, video) || (ai >= 0 && !open_track(ai, sound)))
            return false;
        if (at > 0 && av_seek_frame(format, -1, static_cast<int64_t>((at + origin()) * AV_TIME_BASE),
                                    AVSEEK_FLAG_BACKWARD) < 0)
            return false;
        return true;
    }

    double origin() const
    {
        return format->start_time == AV_NOPTS_VALUE ? 0 : format->start_time / double(AV_TIME_BASE);
    }
};

struct Picture
{
    double pts;
    int width, height;
    float aspect;
    std::vector<uint8_t> rgba;
};
struct Samples
{
    int64_t first;
    std::vector<int16_t> pcm;
};
constexpr int rate = 48000;
}

struct Player::Session
{
    std::atomic<bool> cancel{false};
    std::mutex lock;
    std::condition_variable space;
    std::deque<Picture> pictures;
    std::deque<Samples> samples;
    int64_t clock = 0;
    double duration = 0, last = 0, tail = 0;
    bool paused = false, eof = false, failure = false, ready = false, audio_clock = false;
    bool buffering = true;

    // The output thread advances the clock even for a silent clip. Stop at
    // underrun so a slow range fetch doesn't skip the rest of the video.
    void mix(float *dst, int frames)
    {
        std::lock_guard guard(lock);
        if (paused || !ready || failure || cancel)
            return;
        buffering = !eof && pictures.empty() && clock > (last + 0.12) * rate;
        if (buffering)
            return;
        while (!samples.empty())
        {
            const auto &block = samples.front();
            const auto start = block.first - clock;
            const auto end = start + static_cast<int64_t>(block.pcm.size() / 2);
            if (start >= frames)
                break;
            if (dst)
                for (int64_t i = std::max<int64_t>(0, start); i < std::min<int64_t>(end, frames); ++i)
                    for (int c = 0; c < 2; ++c)
                        dst[i * 2 + c] += block.pcm[(i - start) * 2 + c] / 32768.f;
            if (end > frames)
                break;
            samples.pop_front();
        }
        clock += frames;
    }

    bool picture(Decoder &d, double pts)
    {
        auto &f = *d.frame;
        if (f.width < 1 || f.height < 1 || f.width > 2048 || f.height > 1152)
            return false;
        const double factor = std::min({1., 1280. / f.width, 720. / f.height});
        const int w = std::max(1, int(f.width * factor)), h = std::max(1, int(f.height * factor));
        d.scale = sws_getCachedContext(d.scale, f.width, f.height, AVPixelFormat(f.format),
                                       w, h, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!d.scale)
            return false;
        const double sar = av_q2d(f.sample_aspect_ratio);
        Picture p{pts, w, h, float(f.width * (sar > 0 && sar < 10 ? sar : 1.) / f.height), {}};
        p.rgba.resize(w * h * 4 + 64);
        uint8_t *planes[4] = {p.rgba.data()};
        int strides[4] = {w * 4};
        if (sws_scale(d.scale, f.data, f.linesize, 0, f.height, planes, strides) != h)
            return false;
        std::unique_lock guard(lock);
        space.wait(guard, [&] { return cancel || pictures.size() < 6; });
        if (cancel)
            return false;
        tail = std::max(tail, pts + 0.04);
        pictures.push_back(std::move(p));
        ready = pictures.size() >= 3 || ready;
        return true;
    }

    bool sound(Decoder &d, double pts)
    {
        auto &f = *d.frame;
        if (f.sample_rate < 8000 || f.sample_rate > 192000 || f.ch_layout.nb_channels > 8)
            return false;
        if (!d.resample)
        {
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            if (swr_alloc_set_opts2(&d.resample, &stereo, AV_SAMPLE_FMT_S16, rate, &f.ch_layout,
                                    AVSampleFormat(f.format), f.sample_rate, 0, nullptr) < 0 ||
                swr_init(d.resample) < 0)
                return false;
        }
        int capacity = swr_get_out_samples(d.resample, f.nb_samples);
        if (capacity < 0 || capacity > rate * 2)
            return false;
        Samples block{int64_t(pts * rate), {}};
        block.pcm.resize(capacity * 2);
        auto *dst = reinterpret_cast<uint8_t *>(block.pcm.data());
        int n = swr_convert(d.resample, &dst, capacity, f.extended_data, f.nb_samples);
        if (n < 0)
            return false;
        block.pcm.resize(n * 2);
        std::lock_guard guard(lock);
        if (block.first + n > clock)
        {
            if (samples.size() >= 512)
                return false;
            tail = std::max(tail, pts + double(n) / rate);
            samples.push_back(std::move(block));
        }
        return true;
    }

    bool play(const std::string &url, double at)
    {
        Source src{url, cancel, http::media_range(url, 0, cancel)};
        Decoder d;
        if (cancel || !d.open(src, at))
            return false;
        {
            std::lock_guard guard(lock);
            duration = std::clamp(d.format->duration / double(AV_TIME_BASE), 0., 86400.);
        }
        bool seen = false;
        double next_video = at, next_audio = at;
        const auto decode = [&](int index, AVPacket *pkt) {
            const bool is_video = index == d.vi;
            auto *codec = is_video ? d.video : d.sound;
            if (avcodec_send_packet(codec, pkt) < 0)
                return false;
            while (!cancel)
            {
                const int result = avcodec_receive_frame(codec, d.frame);
                if (result < 0)
                    return result == AVERROR(EAGAIN) || result == AVERROR_EOF;
                double &next = is_video ? next_video : next_audio;
                const int64_t ts = d.frame->best_effort_timestamp;
                const double pts = ts == AV_NOPTS_VALUE ? next :
                    ts * av_q2d(d.format->streams[index]->time_base) - d.origin();
                if (!std::isfinite(pts) || std::abs(pts) > 86400.)
                    return false;
                next = pts + (is_video ? 1./30 : double(d.frame->nb_samples) / std::max(1, d.frame->sample_rate));
                if (is_video && pts + 0.001 >= at)
                {
                    if (!picture(d, pts))
                        return false;
                    seen = true;
                }
                if (!is_video && next > at && !sound(d, pts))
                    return false;
                av_frame_unref(d.frame);
            }
            return false;
        };
        int rc = 0;
        while (!cancel && (rc = av_read_frame(d.format, d.packet)) >= 0)
        {
            int i = d.packet->stream_index;
            if ((i == d.vi || i == d.ai) && !decode(i, d.packet))
                return false;
            av_packet_unref(d.packet);
        }
        return !cancel && rc == AVERROR_EOF && !d.io->error && decode(d.vi, nullptr) &&
               (d.ai < 0 || decode(d.ai, nullptr)) && seen;
    }

    void run(const std::string &id, double at)
    {
        const std::string base = "https://www.kamtape.com/get_video?video_id=" + http::escape(id);
        for (const char *suffix : {"&webm=1", "&mp4=1", ""})
        {
            if (cancel)
                return;
            const bool ok = !id.empty() && play(base + suffix, at);
            std::lock_guard guard(lock);
            if (ok || ready)
            {
                ready = eof = true;
                failure = !ok;
                return;
            }
            pictures.clear();
            samples.clear();
            tail = 0;
        }
        std::lock_guard guard(lock);
        failure = true;
    }
};

Player::~Player() { stop(); }

void Player::stop()
{
    if (session_)
    {
        {
            std::lock_guard guard(session_->lock);
            session_->cancel = true;
        }
        session_->space.notify_all();
        audio::set_stream({});
        session_.reset();
    }
    if (state_.texture)
        glDeleteTextures(1, &state_.texture);
    state_ = {};
}

void Player::start(const std::string &id, double at)
{
    stop();
    id_ = id;
    if (!worker_.started())
    {
        state_.failed = true;
        return;
    }
    auto s = session_ = std::make_shared<Session>();
    s->clock = int64_t(at * rate);
    state_.position = s->last = at;
    s->audio_clock = audio::set_stream([s](float *out, int frames) { s->mix(out, frames); });
    worker_.queue([s, id, at] { s->run(id, at); });
}

void Player::toggle()
{
    if (state_.ended || state_.failed)
        start(id_);
    else if (session_)
    {
        std::lock_guard guard(session_->lock);
        state_.paused = session_->paused = !session_->paused;
    }
}

void Player::seek(int delta)
{
    if (!session_ || state_.duration <= 0)
        return;
    const double target = std::clamp(state_.position + delta, 0., std::max(0., state_.duration - 0.5));
    const bool paused = state_.paused;
    start(id_, target);
    if (paused)
        toggle();
}

void Player::pump(float dt)
{
    if (!session_)
        return;
    auto &s = *session_;
    if (!s.audio_clock)
        s.mix(nullptr, int(dt * rate));
    Picture p{};
    {
        std::lock_guard guard(s.lock);
        state_.duration = s.duration;
        state_.position = s.clock / double(rate);
        state_.failed = s.failure;
        state_.buffering = !s.ready || (s.buffering && !s.paused);
        while (s.ready && !s.pictures.empty() &&
               (s.pictures.front().pts <= state_.position + 0.01 || (!state_.texture && p.rgba.empty())))
        {
            p = std::move(s.pictures.front());
            s.pictures.pop_front();
            s.last = p.pts;
            s.space.notify_one();
        }
        if (s.eof && s.pictures.empty() && state_.position >= s.tail)
        {
            state_.ended = true;
            s.paused = true;
        }
    }
    if (p.rgba.empty())
        return;
    state_.aspect = p.aspect;
    if (!state_.texture)
    {
        glGenTextures(1, &state_.texture);
        glBindTexture(GL_TEXTURE_2D, state_.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, state_.texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, p.width, p.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.rgba.data());
}
}
