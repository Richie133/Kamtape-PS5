// KamTape PS5 - the app's screens.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "kt/app.hpp"

#include "core/tween.hpp"
#include "kt/address.hpp"
#include "kt/audio.hpp"
#include "kt/services.hpp"
#include "kt/style.hpp"
#include "platform/ps5/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace hui::kt
{

namespace
{

using gfx::Align;
using gfx::Color;
using gfx::Rect;

using namespace style;
constexpr int kSettingsRows = 6, kPerPage = 20;
constexpr const char *menu_items[] = {"Videos", "Spotlight", "Top Rated", "Most Viewed",
                                     "More...", "Search", "Sign In", "Settings", "About",
                                     "View Standard Version"};
const char *const kSoundNames[] = {"Off", "Low", "Medium", "High"};

bool is_shape(const char *which)
{
    const std::string w = which;
    return w == "cross" || w == "circle" || w == "triangle" || w == "square";
}

std::string trimmed(const std::string &s)
{
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t'))
        ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t'))
        --e;
    return s.substr(b, e - b);
}

std::string views_label(long long views)
{
    return format_count(views) + (views == 1 ? " view" : " views");
}

} // namespace

App::App(const Fonts &fonts, std::uint32_t logo, float logo_aspect, std::string settings_dir,
         std::string param_path)
    : fonts_(fonts), logo_(logo), logo_aspect_(logo_aspect), settings_dir_(std::move(settings_dir)),
      thumbs_(std::make_unique<Thumbs>()), api_(std::make_unique<ApiClient>()),
      updater_(std::make_unique<Updater>(std::move(param_path)))
{
    settings_ = Settings::load(settings_dir_ + "/settings.json");
    api_configure(settings_dir_);
    audio::set_volume(0.0f, settings_.sound_volume());
    push_list(ListKind::featured, "");
    pages_.back().menu = !settings_.open_xl_on_start;
}

App::~App() = default;

App::Screen App::screen() const
{
    if (screen_ == Screen::settings)
        return screen_;
    if (pages_.size() == 1 && panel_ == Panel::list)
        return Screen::home;
    return pages_.back().screen;
}

void App::save()
{
    settings_.save(settings_dir_ + "/settings.json");
}

void App::sound_move() const
{
    audio::play(audio::Sfx::move);
}

void App::show_status(std::string text, bool error)
{
    status_ = std::move(text);
    status_error_ = error;
    status_time_ = time_;
}

// ---- home -------------------------------------------------------------------

void App::open(const std::string &url, const std::string &what)
{
    if (time_ - last_open_ < 1.0f)
        return; // one press, one browser
    last_open_ = time_;
    if (services::open_browser(url))
    {
        audio::play(audio::Sfx::open);
        show_status("Opening " + fonts_.regular.font->fit(what, 26.0f, 700.0f) + " in the PS5 browser...", false);
    }
    else
    {
        audio::play(audio::Sfx::error);
        show_status("The PS5 browser didn't open. Try again in a moment.", true);
    }
}

void App::open_keyboard(Keyboard purpose, const std::string &start)
{
    const bool search = purpose == Keyboard::search;
    const std::string title = search ? "Search KamTape by tag" : "Go to a KamTape page";
    const std::string text = search ? start : (start.empty() ? "kamtape.com/" : start);
    keyboard_ = purpose;
    audio::play(audio::Sfx::select);
    if (settings_.system_keyboard && services::keyboard_open(title, text))
        return;
    // the app's own keyboard (also when the system one won't open)
    std::vector<std::string> suggestions;
    if (search)
    {
        suggestions = settings_.searches;
    }
    else
    {
        for (const std::string &url : settings_.recent)
            suggestions.push_back(short_address(url));
    }
    osk_.open(title, text, search ? OnScreenKeyboard::Mode::text : OnScreenKeyboard::Mode::address,
              std::move(suggestions));
}

bool App::begin_usb()
{
    if (settings_.usb_trying)
    {
        // the last start died while the USB keyboard was starting
        settings_.usb_trying = false;
        settings_.usb_input = false;
        save();
        show_status("USB keyboard is off: starting it failed last time. Settings turns it back on.", true);
        return false;
    }
    if (!settings_.usb_input)
        return false;
    settings_.usb_trying = true;
    save();
    return true;
}

void App::end_usb(bool opened)
{
    (void)opened;
    settings_.usb_trying = false;
    save();
}

void App::usb_navigation(const hid::Frame &usb, InputFrame &input)
{
    const auto press = [&](Action a) { input.pressed |= action_bit(a); };
    for (std::uint16_t key : usb.pressed)
    {
        switch (key)
        {
        case hid::key::kUp:
            input.nav = Direction::up;
            break;
        case hid::key::kDown:
            input.nav = Direction::down;
            break;
        case hid::key::kLeft:
            input.nav = Direction::left;
            break;
        case hid::key::kRight:
            input.nav = Direction::right;
            break;
        case hid::key::kPageUp: press(Action::page_prev); break;
        case hid::key::kPageDown: press(Action::page_next); break;
        case hid::key::kSpace:
            if (screen() == Screen::details)
                press(Action::west);
            break;
        case hid::key::kEnter:
            press(Action::confirm);
            break;
        case hid::key::kEscape:
        case hid::key::kBackspace:
            press(Action::back);
            break;
        case hid::key::kTab:
            press(Action::menu);
            break;
        default:
            break;
        }
    }
    // typing a letter starts a tag search with it
    const Screen now = screen();
    if ((now == Screen::home || now == Screen::videos) && !usb.text.empty())
    {
        const char c = usb.text.front();
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            open_keyboard(Keyboard::search, std::string(1, c));
    }
}

void App::finish_keyboard(const std::string &text)
{
    const Keyboard purpose = keyboard_;
    keyboard_ = Keyboard::none;
    if (purpose == Keyboard::search)
    {
        const std::string tag = trimmed(text);
        if (!tag.empty())
        {
            settings_.remember_search(tag);
            save();
            push_list(ListKind::tag, tag);
        }
        return;
    }
    const Address address = normalize_address(text);
    switch (address.error)
    {
    case AddressError::empty:
        return;
    case AddressError::other_site:
        audio::play(audio::Sfx::error);
        show_status("Only KamTape pages open here.", true);
        return;
    case AddressError::spaces:
        audio::play(audio::Sfx::error);
        show_status("Type an address, like kamtape.com/xl/", true);
        return;
    case AddressError::none:
        break;
    }
    settings_.remember(address.url);
    save();
    watch_address(address.url);
}

void App::open_settings()
{
    audio::play(audio::Sfx::select);
    screen_ = Screen::settings;
    settings_focus_ = 0;
}

void App::watch_address(const std::string &url)
{
    const std::string prefix = std::string(kOrigin) + "/watch?v=";
    if (url.starts_with(prefix))
    {
        Video v;
        v.id = url.substr(prefix.size(), url.find_first_of("&#", prefix.size()) - prefix.size());
        if (!v.id.empty() && v.id.size() <= 64 && v.id.find_first_not_of(
                "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") == std::string::npos)
        {
            v.url = url;
            v.title = v.id;
            push_details(v);
            return;
        }
    }
    open(url, short_address(url));
}

void App::activate_menu()
{
    panel_focus_ = 0;
    const ListKind kinds[] = {ListKind::featured, ListKind::featured, ListKind::rated, ListKind::viewed};
    if (focus_ <= 3)
    {
        while (pages_.size() > 1)
            pop_page();
        if (kinds[focus_] != ListKind::featured)
            push_list(kinds[focus_], "");
        pages_.back().menu = false;
        return;
    }
    switch (focus_)
    {
    case 4: panel_ = Panel::more; break;
    case 5: open_keyboard(Keyboard::search); break;
    case 6: open(std::string(kOrigin) + "/login", "KamTape sign in"); break;
    case 7: open_settings(); break;
    case 8: panel_ = Panel::about; break;
    case 9: open(kSiteUrl, "KamTape"); break;
    }
}

std::vector<std::string> App::more_items() const
{
    std::vector<std::string> items = {"Favorites", "Go to a page", "KamTape XL in browser"};
    for (const auto &url : settings_.recent)
        items.push_back(short_address(url));
    return items;
}

void App::update_panel(const InputFrame &input)
{
    if (input.is_pressed(Action::back) || input.nav == Direction::left)
    {
        panel_ = Panel::list;
        return;
    }
    if (panel_ == Panel::about)
        return;
    const int last = int(more_items().size()) - 1;
    panel_focus_ = std::clamp(panel_focus_ + (input.nav == Direction::down) -
                              (input.nav == Direction::up), 0, last);
    if (!input.is_pressed(Action::confirm))
        return;
    switch (panel_focus_)
    {
    case 0: push_list(ListKind::favorites, ""); break;
    case 1: open_keyboard(Keyboard::go_to); break;
    case 2: open(kXlUrl, "KamTape XL"); break;
    default:
        const auto url = settings_.recent[panel_focus_ - 3];
        settings_.remember(url);
        save();
        watch_address(url);
        break;
    }
}

// ---- settings -----------------------------------------------------------------

void App::update_settings(const InputFrame &input)
{
    if (input.is_pressed(Action::back) || input.is_pressed(Action::menu))
    {
        audio::play(audio::Sfx::back);
        screen_ = Screen::home;
        return;
    }
    if (input.nav == Direction::up || input.nav == Direction::down)
    {
        const int next =
            std::clamp(settings_focus_ + (input.nav == Direction::down ? 1 : -1), 0, kSettingsRows - 1);
        if (next != settings_focus_)
        {
            settings_focus_ = next;
            sound_move();
        }
        return;
    }
    const bool confirm = input.is_pressed(Action::confirm);
    const bool left = input.nav == Direction::left;
    const bool right = input.nav == Direction::right;
    switch (settings_focus_)
    {
    case 0:
        if (confirm || left || right)
        {
            settings_.open_xl_on_start = !settings_.open_xl_on_start;
            save();
            audio::play(audio::Sfx::select);
        }
        break;
    case 1:
        if (confirm || left || right)
        {
            settings_.system_keyboard = !settings_.system_keyboard;
            save();
            audio::play(audio::Sfx::select);
        }
        break;
    case 2:
        if (confirm || left || right)
        {
            settings_.usb_input = !settings_.usb_input;
            save();
            audio::play(audio::Sfx::select);
            show_status(settings_.usb_input ? "The USB keyboard starts next time the app opens."
                                            : "The USB keyboard is off from the next start.",
                        false);
        }
        break;
    case 3:
    {
        int level = settings_.sounds;
        if (left)
            level = std::max(level - 1, 0);
        else if (right)
            level = std::min(level + 1, 3);
        else if (confirm)
            level = (level + 1) % 4;
        if (level != settings_.sounds)
        {
            settings_.sounds = level;
            audio::set_volume(0.0f, settings_.sound_volume());
            save();
            audio::play(audio::Sfx::select); // at the new level
        }
        break;
    }
    case 5:
        if (confirm)
        {
            if (update_state_ == Updater::State::available)
            {
                audio::play(audio::Sfx::select);
                dialog_ = true;
                dialog_button_ = 0;
                dialog_time_ = 0.0f;
            }
            else if (update_state_ != Updater::State::checking)
            {
                audio::play(audio::Sfx::select);
                check_updates(true);
            }
        }
        break;
    case 4:
        if (confirm)
        {
            if (settings_.recent.empty() && settings_.searches.empty())
            {
                audio::play(audio::Sfx::error);
                show_status("There is nothing to clear.", false);
            }
            else
            {
                panel_focus_ = 0;
                settings_.recent.clear();
                settings_.searches.clear();
                save();
                audio::play(audio::Sfx::select);
                show_status("Recent pages and searches cleared.", false);
            }
        }
        break;
    default:
        break;
    }
}

// ---- video lists ----------------------------------------------------------------

void App::push_list(ListKind kind, const std::string &arg)
{
    audio::play(audio::Sfx::select);
    Page page;
    page.screen = Screen::videos;
    page.list = kind;
    page.arg = arg;
    switch (kind)
    {
    case ListKind::featured:
        break;
    case ListKind::rated:
    case ListKind::viewed:
        page.title = kind == ListKind::rated ? "Top Rated in Spotlight" : "Most Viewed in Spotlight";
        break;
    case ListKind::favorites:
        page.title = "Favorites on this PS5";
        break;
    case ListKind::tag:
        page.title = "Videos tagged \"" + arg + "\"";
        break;
    case ListKind::user:
        page.title = "Videos by " + arg;
        break;
    }
    if (!pages_.empty() && pages_.back().screen == Screen::details)
    {
        pages_.back().resume = player_.state().position;
        player_.stop();
    }
    panel_ = Panel::list;
    pages_.push_back(std::move(page));
    load_more(pages_.back());
}

void App::load_more(Page &page)
{
    if (page.ticket != 0)
        return;
    page.error.clear();
    std::string url;
    switch (page.list)
    {
    case ListKind::favorites:
        page.videos.clear();
        for (const auto &item : settings_.favorites)
        {
            const auto split = item.find(' ');
            if (split == std::string::npos)
                continue;
            Video v;
            v.id = item.substr(0, split);
            v.title = item.substr(split + 1);
            v.thumbnail_url = std::string(kOrigin) + "/get_still?video_id=" + http::escape(v.id);
            page.videos.push_back(std::move(v));
        }
        page.focus = std::min(page.focus, std::max(0, int(page.videos.size()) - 1));
        page.top_row = page.focus / 5 * 5;
        return;
    case ListKind::rated:
    case ListKind::viewed:
    case ListKind::featured:
        url = url_featured();
        break;
    case ListKind::tag:
        url = url_by_tag(page.arg, page.next_page, kPerPage);
        break;
    case ListKind::user:
        url = url_by_user(page.arg);
        break;
    }
    page.ticket = api_->fetch(url);
}

void App::push_details(const Video &video)
{
    audio::play(audio::Sfx::select);
    Page page;
    page.screen = Screen::details;
    page.details.video = video;
    panel_ = Panel::list;
    player_.start(video.id);
    page.controls_until = 3;
    page.title = video.title;
    if (!video.id.empty())
        page.ticket = api_->fetch(url_details(video.id));
    else
        page.details_loaded = true;
    pages_.push_back(std::move(page));
}

void App::pop_page()
{
    audio::play(audio::Sfx::back);
    api_->forget(pages_.back().ticket); // an answer still on its way has nobody to go to
    if (pages_.back().related_ticket > 0)
        api_->forget(pages_.back().related_ticket);
    if (pages_.back().screen == Screen::details)
        player_.stop();
    pages_.pop_back();
    if (pages_.back().screen == Screen::details)
    {
        auto &watch = pages_.back();
        player_.start(watch.details.video.id, watch.resume);
        watch.zone = WatchFocus::video;
    }
    else if (pages_.back().list == ListKind::favorites)
        load_more(pages_.back());
}

// Picks up the answer to a page's request, if it has come back.
void App::collect(Page &page)
{
    if (page.ticket == 0)
        return;
    http::Response response;
    if (!api_->take(page.ticket, &response))
        return;
    page.ticket = 0;
    if (!response.ok())
    {
        const std::string why =
            response.status > 0 ? "HTTP " + std::to_string(response.status) : response.error;
        if (page.screen == Screen::details)
        {
            page.details_loaded = true; // keep what the list had
            return;
        }
        // an API error can come with a failing status: say what it says
        std::vector<Video> ignored;
        const ApiError api = parse_video_list(response.body, &ignored);
        const std::string message = api.failed && api.message.rfind("KamTape: ", 0) == 0
                                        ? api.message
                                        : "Couldn't reach KamTape (" + why + ").";
        sys::log("[KT] list failed: %s", message.c_str());
        if (page.videos.empty())
        {
            page.error = message;
        }
        else
        {
            // the first videos are there: keep them, try the next page again a little later
            page.retry_at = time_ + 5.0f;
            show_status("Couldn't load more videos. " + message, true);
        }
        return;
    }
    if (page.screen == Screen::details)
    {
        VideoDetails details;
        const ApiError error = parse_video_details(response.body, page.details.video.id, &details);
        if (!error.failed)
        {
            Video &v = page.details.video;
            const Video &d = details.video;
            // the list's fields stay where the details leave them empty (the url is only in lists)
            if (!d.title.empty())
                v.title = d.title;
            if (!d.author.empty())
                v.author = d.author;
            if (!d.description.empty())
                v.description = d.description;
            if (!d.tags.empty())
                v.tags = d.tags;
            if (!d.thumbnail_url.empty() && v.thumbnail_url.empty())
                v.thumbnail_url = d.thumbnail_url;
            if (d.length_seconds > 0)
                v.length_seconds = d.length_seconds;
            if (d.rating_count > 0)
            {
                v.rating_avg = d.rating_avg;
                v.rating_count = d.rating_count;
            }
            if (d.view_count > 0)
                v.view_count = d.view_count;
            if (d.upload_time > 0)
                v.upload_time = d.upload_time;
            page.details.comments = std::move(details.comments);
            page.details.channels = std::move(details.channels);
            page.details.update_time = details.update_time;
            if (v.comment_count < static_cast<int>(page.details.comments.size()))
                v.comment_count = static_cast<int>(page.details.comments.size());
        }
        else
        {
            sys::log("[KT] details failed: %s", error.message.c_str());
        }
        page.details_loaded = true;
        return;
    }
    std::vector<Video> videos;
    const ApiError error = parse_video_list(response.body, &videos);
    if (error.failed)
    {
        sys::log("[KT] list failed: %s", error.message.c_str());
        if (page.videos.empty())
        {
            page.error = error.message;
        }
        else
        {
            page.retry_at = time_ + 5.0f;
            show_status("Couldn't load more videos. " + error.message, true);
        }
        return;
    }
    page.more = page.list == ListKind::tag && static_cast<int>(videos.size()) >= kPerPage;
    ++page.next_page;
    for (Video &v : videos)
        page.videos.push_back(std::move(v));
    if (page.list == ListKind::rated || page.list == ListKind::viewed)
        std::stable_sort(page.videos.begin(), page.videos.end(), [&](const Video &a, const Video &b) {
            return page.list == ListKind::rated ? a.rating_avg > b.rating_avg : a.view_count > b.view_count;
        });
}

void App::update_videos(Page &page, const InputFrame &in)
{
    const bool back = in.is_pressed(Action::back);
    const int dy = (in.nav == Direction::down) - (in.nav == Direction::up);
    if (back && pages_.size() > 1)
    {
        pop_page();
        return;
    }
    if (in.is_pressed(Action::west) && !page.videos.empty())
    {
        page.menu = false;
        push_details(page.videos[page.focus]);
        pages_.back().fullscreen = true;
        return;
    }
    if (page.menu)
    {
        if (back || in.nav == Direction::right)
            page.menu = false;
        else if (dy)
        {
            focus_ = std::clamp(focus_ + dy, 0, 9);
            sound_move();
        }
        else if (in.is_pressed(Action::confirm))
            activate_menu();
        return;
    }
    if (back || in.nav == Direction::left)
    {
        page.menu = true;
        focus_ = page.list == ListKind::rated ? 2 : page.list == ListKind::viewed ? 3 :
                 page.list == ListKind::favorites ? 4 : page.list == ListKind::tag ? 5 : 1;
        return;
    }
    const int count = int(page.videos.size());
    if (!count)
    {
        if (in.is_pressed(Action::confirm))
            load_more(page);
        return;
    }
    int step = dy + 5 * (in.is_pressed(Action::page_next) - in.is_pressed(Action::page_prev));
    const int next = std::clamp(page.focus + step, 0, count - 1);
    if (next != page.focus)
        sound_move();
    page.focus = next;
    page.top_row = next / 5 * 5;
    if (page.more && !page.ticket && time_ >= page.retry_at && next >= count - 3)
        load_more(page);
    if (in.is_pressed(Action::confirm))
        push_details(page.videos[next]);
}

bool App::favorite(const Video &v) const
{
    for (const auto &item : settings_.favorites)
        if (item.starts_with(v.id + " "))
            return true;
    return false;
}

void App::update_related(Page &page)
{
    if (!page.details_loaded || page.related_ticket == -1)
        return;
    const auto &v = page.details.video;
    if (page.related_ticket == 0)
    {
        const auto tags = split_tags(v.tags);
        if (tags.empty() && v.author.empty())
        {
            page.related_ticket = -1;
            return;
        }
        page.related_ticket = api_->fetch(tags.empty() ? url_by_user(v.author) : url_by_tag(tags.front(), 1, 20));
        return;
    }
    http::Response response;
    if (!api_->take(page.related_ticket, &response))
        return;
    page.related_ticket = -1;
    if (response.ok())
    {
        parse_video_list(response.body, &page.videos);
        std::erase_if(page.videos, [&](const auto &item) { return item.id == v.id; });
    }
}

void App::switch_video(Video video)
{
    bool full = pages_.back().fullscreen;
    pop_page();
    push_details(video);
    pages_.back().fullscreen = full;
}

void App::update_details(Page &page, const InputFrame &in)
{
    const auto &v = page.details.video;
    const auto &state = player_.state();
    const auto browser = [&] {
        if (!state.failed && !state.paused && !state.ended)
            player_.toggle();
        const Address address = normalize_address(watch_url(v));
        if (address.error == AddressError::none)
            open(address.url, "KamTape video");
        else if (!v.id.empty())
            open(std::string(kOrigin) + "/watch?v=" + http::escape(v.id), "KamTape video");
        else
            show_status("No KamTape watch address is available.", true);
    };
    const bool cross = in.is_pressed(Action::confirm);
    const int dx = (in.nav == Direction::right) - (in.nav == Direction::left);
    const int dy = (in.nav == Direction::down) - (in.nav == Direction::up);
    if (in.pressed || dx || dy)
        page.controls_until = page.time + 3;
    if (in.focus_lost && !state.paused && !state.failed && !state.ended)
        player_.toggle();
    if (in.is_pressed(Action::back))
    {
        if (page.fullscreen)
            page.fullscreen = false;
        else if (page.zone != WatchFocus::video)
            page.zone = WatchFocus::video;
        else
            pop_page();
        return;
    }
    if (in.is_pressed(Action::north))
    {
        if (!state.paused && !state.failed && !state.ended)
            player_.toggle();
        open_keyboard(Keyboard::search);
        return;
    }
    if (in.is_pressed(Action::menu))
    {
        browser();
        return;
    }
    if (in.is_pressed(Action::west))
    {
        page.zone = WatchFocus::video;
        page.fullscreen = !page.fullscreen;
        return;
    }
    if (in.is_pressed(Action::page_next) || in.is_pressed(Action::page_prev))
    {
        Page &list = pages_[pages_.size() - 2];
        int next = list.focus + (in.is_pressed(Action::page_next) ? 1 : -1);
        if (next >= 0 && next < int(list.videos.size()))
        {
            list.focus = next;
            list.top_row = next / 5 * 5;
            switch_video(list.videos[next]);
        }
        return;
    }
    if (page.zone == WatchFocus::video)
    {
        if (cross)
            player_.toggle();
        else if (dx && !in.nav_repeat)
            player_.seek(10 * dx);
        else if (dy > 0 && !page.fullscreen)
            page.zone = WatchFocus::buttons;
        else if (dy < 0 && !page.fullscreen && page.side != Side::share)
            page.zone = WatchFocus::side;
        return;
    }
    const auto tags = split_tags(v.tags);
    if (page.zone == WatchFocus::side)
    {
        int count = page.side == Side::info ? int(tags.size()) + 1 : int(page.videos.size());
        if (dx < 0)
            page.zone = WatchFocus::video;
        else if (page.side_index + dy >= count && dy > 0)
            page.zone = WatchFocus::buttons;
        else if (dy)
            page.side_index = std::max(0, page.side_index + dy);
        else if (cross && page.side_index < count)
        {
            if (page.side == Side::related)
                switch_video(page.videos[page.side_index]);
            else if (page.side_index)
                push_list(ListKind::tag, tags[page.side_index - 1]);
            else if (!v.author.empty())
                push_list(ListKind::user, v.author);
        }
        return;
    }
    page.action = std::clamp(page.action + dx, 0, 4);
    if (dy < 0)
        page.zone = page.action >= 3 && page.side != Side::share ? WatchFocus::side : WatchFocus::video;
    if (!cross)
        return;
    switch (page.action)
    {
    case 0:
    {
        if (v.id.empty())
            return;
        const bool saved = favorite(v);
        auto &items = settings_.favorites;
        if (saved)
            std::erase_if(items, [&](const auto &item) { return item.starts_with(v.id + " "); });
        else
        {
            items.insert(items.begin(), v.id + " " + fonts_.regular.font->fit(v.title, 30, 3000));
            if (items.size() > 40)
                items.pop_back();
        }
        save();
        show_status(saved ? "Removed from Favorites" : "Added to Favorites on this PS5", false);
        break;
    }
    case 1:
        browser();
        break;
    case 2: page.side = Side::share; break;
    case 3: page.side = Side::info; break;
    case 4: page.side = Side::related; break;
    }
    page.side_index = 0;
    if (page.action >= 3)
        page.zone = WatchFocus::side;
}

void App::update(const InputFrame &pad_input, const hid::Frame &usb, float dt)
{
    time_ += dt;
    thumbs_->pump();
    for (Page &page : pages_)
    {
        page.time += dt;
        collect(page);
        if (page.screen == Screen::details)
            update_related(page);
    }
    if (screen() == Screen::details)
        player_.pump(dt);
    if (time_ > 0.85f || pad_input.pressed || pad_input.nav != Direction::none || !usb.pressed.empty())
        splash_ = false;

    watch_updates();
    if (!update_checked_ && time_ >= 4.0f)
        check_updates(false); // once per launch, after KamTape XL has had its turn
    if (quit_at_ >= 0.0f && time_ >= quit_at_)
        sys::quit(); // the helper puts the new version in place once the app is gone

    InputFrame input = pad_input;
    bool typing = false;
    if (dialog_)
    {
        dialog_time_ += dt;
        update_dialog(input);
        typing = true; // the dialog has the controller
    }
    else if (osk_.is_open())
    {
        typing = true; // the on-screen keyboard has the controller
        switch (osk_.update(input, usb, dt))
        {
        case OnScreenKeyboard::Result::done:
            finish_keyboard(osk_.text());
            break;
        case OnScreenKeyboard::Result::cancelled:
            keyboard_ = Keyboard::none;
            break;
        case OnScreenKeyboard::Result::none:
            break;
        }
    }
    else if (keyboard_ != Keyboard::none)
    {
        std::string text;
        switch (services::keyboard_poll(&text))
        {
        case services::KeyboardState::open:
            typing = true; // the keyboard has the controller
            break;
        case services::KeyboardState::done:
            finish_keyboard(text);
            typing = true; // this frame's buttons were for the keyboard
            break;
        case services::KeyboardState::cancelled:
        case services::KeyboardState::idle:
            keyboard_ = Keyboard::none;
            typing = true;
            break;
        }
    }
    if (!typing && keyboard_ == Keyboard::none)
        usb_navigation(usb, input);
    if (!typing && keyboard_ == Keyboard::none)
    {
        Page &page = pages_.back();
        if (screen_ == Screen::settings)
            update_settings(input);
        else if (page.screen == Screen::details)
            update_details(page, input);
        else if (input.is_pressed(Action::menu))
            open_settings();
        else if (input.is_pressed(Action::north))
            open_keyboard(Keyboard::search);
        else if (panel_ != Panel::list)
            update_panel(input);
        else
            update_videos(page, input);
    }
}

bool App::idle() const
{
    return !splash_ && !api_->busy() && screen() != Screen::details;
}

// ---- updates --------------------------------------------------------------------------

void App::check_updates(bool asked)
{
    update_checked_ = true;
    check_asked_ = asked;
    if (asked)
        show_status("Checking GitHub for a new version...", false);
    updater_->check();
}

// Follows the check and the install; opens the dialog when an update turns up.
void App::watch_updates()
{
    const Updater::State state = updater_->state();
    if (state != update_state_)
    {
        update_state_ = state;
        if (state != Updater::State::checking && status_.rfind("Checking GitHub", 0) == 0)
            status_time_ = -10.0f; // the answer replaces "Checking..."
        switch (state)
        {
        case Updater::State::available:
            update_release_ = updater_->release();
            if (check_asked_ || (!dialog_dismissed_ && screen() == Screen::home && !osk_.is_open() &&
                                 keyboard_ == Keyboard::none))
            {
                dialog_ = true;
                dialog_button_ = 0;
                dialog_time_ = 0.0f;
                audio::play(audio::Sfx::open);
            }
            break;
        case Updater::State::up_to_date:
            if (check_asked_)
                show_status(std::string(kAppName) + " is up to date.", false);
            break;
        case Updater::State::unknown:
            if (check_asked_)
                show_status("Couldn't check for updates: " + updater_->why() + ".", true);
            break;
        default:
            break;
        }
        if (state != Updater::State::checking && state != Updater::State::idle)
            check_asked_ = false;
    }
    // an update found while the user was elsewhere waits for the home screen
    if (update_state_ == Updater::State::available && !dialog_ && !dialog_dismissed_ && screen() == Screen::home &&
        !osk_.is_open() && keyboard_ == Keyboard::none && time_ > 2.0f)
    {
        dialog_ = true;
        dialog_button_ = 0;
        dialog_time_ = 0.0f;
    }

    const self_update_phase before = install_.phase;
    install_ = updater_->poll();
    if (install_.phase == SELF_UPDATE_READY && quit_at_ < 0.0f)
    {
        // staged and checked: go ahead, then close so the helper can swap the files
        if (updater_->apply())
        {
            install_ = updater_->poll();
            quit_at_ = time_ + 1.8f;
            audio::play(audio::Sfx::select);
        }
        else
        {
            install_ = updater_->poll();
        }
    }
    if (install_.phase != before)
    {
        if (install_.phase == SELF_UPDATE_FAILED)
        {
            audio::play(audio::Sfx::error);
            dialog_button_ = 0;
        }
        else if (install_.phase == SELF_UPDATE_CANCELLED)
        {
            show_status("Update cancelled. Nothing was changed.", false);
            install_ = self_update_status{};
            dialog_button_ = 0;
        }
    }
}

std::vector<std::string> App::dialog_buttons() const
{
    switch (install_.phase)
    {
    case SELF_UPDATE_STARTING:
    case SELF_UPDATE_DOWNLOADING:
    case SELF_UPDATE_UNPACKING:
    case SELF_UPDATE_READY:
        return {"Cancel"};
    case SELF_UPDATE_APPLYING:
        return {};
    case SELF_UPDATE_FAILED:
        return {"Try again", "Release page", "Close"};
    default:
        return {"Update now", "Later", "Release page"};
    }
}

void App::update_dialog(const InputFrame &input)
{
    const std::vector<std::string> buttons = dialog_buttons();
    if (buttons.empty())
        return; // restarting
    dialog_button_ = std::clamp(dialog_button_, 0, static_cast<int>(buttons.size()) - 1);
    if (input.nav == Direction::left || input.nav == Direction::right)
    {
        const int n = static_cast<int>(buttons.size());
        const int next = std::clamp(dialog_button_ + (input.nav == Direction::left ? -1 : 1), 0, n - 1);
        if (next != dialog_button_)
        {
            dialog_button_ = next;
            sound_move();
        }
    }
    std::string choice;
    if (input.is_pressed(Action::confirm))
        choice = buttons[static_cast<std::size_t>(dialog_button_)];
    else if (input.is_pressed(Action::back))
        choice = buttons.size() == 1 ? buttons[0] : (install_.phase == SELF_UPDATE_FAILED ? "Close" : "Later");
    if (choice.empty())
        return;
    if (choice == "Update now" || choice == "Try again")
    {
        audio::play(audio::Sfx::select);
        status_time_ = -10.0f; // an old message would cover the progress
        updater_->start();
        install_ = updater_->poll();
    }
    else if (choice == "Cancel")
    {
        audio::play(audio::Sfx::back);
        updater_->cancel();
    }
    else if (choice == "Release page")
    {
        open(update_release_.page.empty() ? kReleasesPage : update_release_.page, "the release page");
    }
    else // Later, Close
    {
        audio::play(audio::Sfx::back);
        dialog_ = false;
        dialog_dismissed_ = true;
        if (install_.phase == SELF_UPDATE_FAILED)
        {
            updater_->clear();
            install_ = self_update_status{};
        }
    }
}

void App::draw_update_dialog(gfx::DrawList &list) const
{
    const float t = std::min(dialog_time_ / 0.2f, 1.0f);
    list.rounded_rect({0, 0, gfx::kVirtualWidth, gfx::kVirtualHeight}, 0, Color{0, 0, 0, 0.62f * t});
    list.push_opacity(t);
    list.push_transform(1.0f, 0, 0, 0, (1.0f - t) * 24.0f);
    const Rect p{360, 200, 1200, 640};
    list.shadow(p, 30, 48, Color{0, 0, 0, 0.6f});
    list.rounded_rect(p, 30, kPanel);
    list.bordered_rect(p, 30, kClear, 1.5f, kLine);
    const float x = p.x + 56;
    const float w = p.w - 112;

    // a small badge: an arrow into a tray
    const float bx = x + 34;
    const float by = p.y + 86;
    list.circle(bx, by, 34, install_.phase == SELF_UPDATE_FAILED ? kError.with_alpha(0.2f) : kAccent.with_alpha(0.18f));
    const Color mark = install_.phase == SELF_UPDATE_FAILED ? kError : kAccent;
    list.line(bx, by - 16, bx, by + 6, 5, mark);
    list.triangle({bx - 11, by + 1, 22, 13}, mark, 0.0f, 3.14159f);
    list.line(bx - 16, by + 17, bx + 16, by + 17, 4, mark);

    const std::string have = std::string("You have ") + kVersion;
    const auto progress_bar = [&](float y, double fraction) {
        const Rect bar{x, y, w, 18};
        list.rounded_rect(bar, 9, kBadge);
        if (fraction > 0.0)
            list.rounded_rect({bar.x, bar.y, std::max(18.0f, bar.w * static_cast<float>(std::min(fraction, 1.0))), bar.h},
                              9, kAccent);
    };
    const auto megabytes = [](std::uint64_t bytes) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return std::string(buf);
    };

    switch (install_.phase)
    {
    case SELF_UPDATE_STARTING:
    case SELF_UPDATE_DOWNLOADING:
    case SELF_UPDATE_UNPACKING:
    case SELF_UPDATE_READY:
    case SELF_UPDATE_APPLYING:
    {
        const char *title = install_.phase == SELF_UPDATE_STARTING      ? "Starting the update..."
                            : install_.phase == SELF_UPDATE_DOWNLOADING ? "Downloading the update"
                            : install_.phase == SELF_UPDATE_UNPACKING   ? "Unpacking the update"
                                                                        : "Restarting to finish";
        ui::text(list, fonts_.bold, title, x + 92, p.y + 84, 44, kText);
        ui::text(list, fonts_.regular, std::string(kAppName) + " " + update_release_.version, x + 92, p.y + 124, 26,
                 kMuted);
        const float y = p.y + 210;
        double fraction = 0.0;
        std::string detail;
        if (install_.phase == SELF_UPDATE_DOWNLOADING || install_.phase == SELF_UPDATE_UNPACKING)
        {
            fraction = install_.total > 0 ? static_cast<double>(install_.done) / static_cast<double>(install_.total) : 0.0;
            detail = install_.total > 0 ? megabytes(install_.done) + " of " + megabytes(install_.total)
                                        : megabytes(install_.done);
            if (install_.time_left[0] != '\0')
                detail += "  \xC2\xB7  " + std::string(install_.time_left);
        }
        else if (install_.phase == SELF_UPDATE_STARTING)
        {
            detail = "Handing the update to the update helper";
        }
        else
        {
            fraction = 1.0;
            detail = "The app closes now. Open it again in a moment to use the new version.";
        }
        if (install_.phase == SELF_UPDATE_STARTING)
            draw_spinner(list, x + 16, y + 9, 14);
        else
            progress_bar(y, fraction);
        ui::text(list, fonts_.regular, detail, x, y + 70, 28, kText);
        ui::paragraph(list, fonts_.regular,
                      install_.phase == SELF_UPDATE_APPLYING
                          ? "The new files go in place once the app has closed, and a notification says when."
                          : "The download is checked against the release before anything is replaced. Cancel "
                            "any time before the restart and nothing changes.",
                      x, y + 130, 24, w, 34, kMuted, 3);
        break;
    }
    case SELF_UPDATE_FAILED:
    {
        ui::text(list, fonts_.bold, "The update didn't finish", x + 92, p.y + 84, 44, kText);
        ui::text(list, fonts_.regular, "Nothing was changed. " + have + ".", x + 92, p.y + 124, 26, kMuted);
        float y = p.y + 214;
        y = ui::paragraph(list, fonts_.bold, install_.error[0] ? install_.error : "The update failed.", x, y, 30, w,
                          40, kText, 3);
        ui::paragraph(list, fonts_.regular,
                      "Updating from the app needs a payload loader listening on port 9021 (etaHEN, or kstuff "
                      "with elfldr), and a folder install, not an image. You can also update from ProsperoStore, "
                      "or download PPSA52005.zip from the release page.",
                      x, y + 24, 26, w, 38, kMuted, 5);
        break;
    }
    default:
    {
        ui::text(list, fonts_.bold, "A new version is out", x + 92, p.y + 84, 44, kText);
        ui::text(list, fonts_.regular,
                 std::string(kAppName) + " " + update_release_.version + "  \xC2\xB7  " + have, x + 92, p.y + 124, 26,
                 kMuted);
        ui::text(list, fonts_.bold, "WHAT'S NEW", x, p.y + 206, 18, kDim, Align::left, 3);
        const std::string notes = update_release_.notes.empty() ? "See the release page for what changed."
                                                                : update_release_.notes;
        list.push_clip({x, p.y + 220, w, 300});
        float y = p.y + 254;
        std::size_t start = 0;
        int lines = 0;
        while (start < notes.size() && lines < 7)
        {
            std::size_t end = notes.find('\n', start);
            if (end == std::string::npos)
                end = notes.size();
            const std::string line = notes.substr(start, end - start);
            start = end + 1;
            if (line.empty())
            {
                y += 14;
                continue;
            }
            const bool item = line.rfind("- ", 0) == 0;
            if (item)
                list.circle(x + 8, y - 8, 4, kAccent);
            y = ui::paragraph(list, fonts_.regular, item ? line.substr(2) : line, x + (item ? 26 : 0), y, 25,
                              w - (item ? 26 : 0), 35, item ? kText : kAccentText, 2);
            ++lines;
        }
        list.pop_clip();
        break;
    }
    }

    // the buttons
    const std::vector<std::string> buttons = dialog_buttons();
    float bx2 = x;
    const float row_y = p.y + p.h - 112;
    for (std::size_t i = 0; i < buttons.size(); ++i)
    {
        const bool primary = i == 0 && (buttons[i] == "Update now" || buttons[i] == "Try again");
        const float bw = fonts_.bold.measure(buttons[i], 28) + 72;
        const Rect r{bx2, row_y, bw, 68};
        if (static_cast<int>(i) == dialog_button_)
            draw_focus(list, r, 34);
        list.rounded_rect(r, 34, primary ? kAccent : kPanelHi);
        if (!primary)
            list.bordered_rect(r, 34, kClear, 1.5f, kLine);
        ui::text(list, fonts_.bold, buttons[i], r.cx(), r.cy() + 10, 28, primary ? kOnAccent : kText, Align::center);
        bx2 += bw + 20;
    }
    list.pop_transform();
    list.pop_opacity();
}

// ---- drawing ------------------------------------------------------------------

float App::draw_button(gfx::DrawList &list, const char *which, float x, float cy) const
{
    if (is_shape(which))
    {
        const float s = 32.0f;
        const float c = x + s / 2.0f;
        const std::string w = which;
        list.circle(c, cy, s / 2.0f, kPanelHi);
        if (w == "cross")
        {
            list.line(c - 6, cy - 6, c + 6, cy + 6, 2.6f, kText);
            list.line(c - 6, cy + 6, c + 6, cy - 6, 2.6f, kText);
        }
        else if (w == "circle")
        {
            list.ring(c, cy, 7.0f, 2.6f, kText);
        }
        else if (w == "triangle")
        {
            list.line(c, cy - 7, c - 7, cy + 5.5f, 2.6f, kText);
            list.line(c - 7, cy + 5.5f, c + 7, cy + 5.5f, 2.6f, kText);
            list.line(c + 7, cy + 5.5f, c, cy - 7, 2.6f, kText);
        }
        else
        {
            list.bordered_rect({c - 6, cy - 6, 12, 12}, 1, kClear, 2.6f, kText);
        }
        return s;
    }
    const float tw = fonts_.bold.measure(which, 16.0f, 1.0f);
    list.bordered_rect({x, cy - 15, tw + 20, 30}, 8, kPanelHi, 1.0f, kLine);
    ui::text(list, fonts_.bold, which, x + 10, cy + 6, 16.0f, kText, Align::left, 1.0f);
    return tw + 20;
}

float App::draw_hint(gfx::DrawList &list, const char *which, const char *label, float x, float cy) const
{
    x += draw_button(list, which, x, cy) + 10.0f;
    ui::text(list, fonts_.regular, label, x, cy + 8, 24.0f, kMuted);
    return x + fonts_.regular.measure(label, 24.0f) + 34.0f;
}

// YT2009 xl-default-vfl118365.css uses a 90% overscan-safe canvas.
// All dimensions below are in the renderer's virtual 1920 x 1080 space.
namespace
{
constexpr Rect browse{511, 137, 1286, 858};
constexpr Rect side{1153, 287, 673, 618};
constexpr Rect player{173, 178, 960, 722};
const Color black = Color::rgb(0);
const Color grey = Color::rgb(0x989898);

void button(gfx::DrawList &list, Rect r, bool selected, bool focused)
{
    const Color light = Color::rgb(focused ? 0x3886cc : selected ? 0x486d99 : 0x555555);
    const Color dark = Color::rgb(focused ? 0x0c315f : selected ? 0x24354b : 0x2c2c2c);
    list.gradient_rect(r, 0, light, dark);
    list.gradient_rect({r.x, r.y, r.w, r.h * 0.46f}, 0, kText.with_alpha(0.15f), kClear);
    list.line(r.x, r.y, r.x + r.w, r.y, 2, light);
    if (focused)
        list.bordered_rect(r, 0, kClear, 4, kAccent);
}

void paddle(gfx::DrawList &list, Rect r, bool up, bool enabled)
{
    button(list, r, false, false);
    const auto c = enabled ? kText : kDim;
    list.triangle({r.cx() - r.h * 0.46f, r.cy() - r.h * 0.26f, r.h * 0.92f, r.h * 0.52f},
                  c, 0, up ? 0 : 3.14159f);
}

void search_box(gfx::DrawList &list, const ui::FontRef &font, Rect r, const std::string &query)
{
    const Rect field{r.x, r.y, r.w - 67, r.h};
    list.rounded_rect(field, 0, kText);
    ui::text(list, font, font.font->fit(query, 30, field.w - 20), r.x + 10, r.cy() + 10, 30, black);
    const float x = r.x + r.w - 60;
    button(list, {x, r.y, 60, r.h}, false, false);
    list.ring(x + 26, r.cy() - 4, 12, 4, kText);
    list.line(x + 34, r.cy() + 4, x + 45, r.cy() + 15, 5, kText);
}

void back_strip(gfx::DrawList &list, float y, float h)
{
    list.gradient_rect_h({96, y, 34, h}, 0, Color::rgb(0x525252), kPanelHi);
    list.triangle({102, y + h / 2 - 16, 20, 32}, kText, 0, -1.5708f);
}
}

void App::draw_background(gfx::DrawList &list) const
{
    list.rounded_rect({0, 0, 1920, 1080}, 0, black);
    // A muted red halftone along the left edge, like XL's background bitmap.
    for (int y = 0; y < 1080; y += 12)
        for (int x = (y % 24) / 2; x < 960; x += 12)
        {
            const float intensity = 1 - x / 960.f - std::min(y, 1080 - y) / 680.f;
            if (intensity > 0)
                list.circle(x, y, 4, Color::rgb(0x85251d, 0.33f * intensity));
        }
}

void App::draw_logo(gfx::DrawList &list, const Rect &r) const
{
    const float w = std::min(r.h * logo_aspect_, r.w * 0.72f);
    const float h = w / logo_aspect_;
    if (logo_)
        list.image(logo_, {r.x, r.cy() - h / 2, w, h}, gfx::kFullUv, kText);
    else
        ui::text(list, fonts_.bold, "KamTape", r.x, r.cy() + h * 0.2f, h * 0.56f, kText);
    ui::text(list, fonts_.bold, "XL", r.x + w + h * 0.06f, r.cy() + h * 0.3f, h * 0.82f, kText);
}

void App::draw_menu(gfx::DrawList &list) const
{
    draw_logo(list, {122, 64, 375, 111});
    const Page &page = pages_.back();
    const bool settings = screen_ == Screen::settings;
    const bool navigating = page.menu && panel_ == Panel::list && !settings;
    const int selected = settings ? 7 : panel_ == Panel::about ? 8 : panel_ == Panel::more ? 4 :
                         page.list == ListKind::rated ? 2 : page.list == ListKind::viewed ? 3 :
                         page.list == ListKind::tag ? 5 : page.list == ListKind::favorites ? 4 : 1;
    if (pages_.size() > 1 || settings || panel_ != Panel::list)
        back_strip(list, 219, 772);
    for (int i = 0; i < 9; ++i)
    {
        const float x = i >= 1 && i <= 4 ? 192 : 148;
        const Rect r{x, 210 + i * 74.f, browse.x - x, 60};
        button(list, r, i == selected || (i == 0 && selected <= 4), navigating && focus_ == i);
        ui::text(list, fonts_.regular, menu_items[i], x + 18, r.cy() + 12, 35, kText);
    }
    const float w = fonts_.regular.measure(menu_items[9], 25);
    const bool link = navigating && focus_ == 9;
    if (link)
        list.bordered_rect({145, 928, 354, 48}, 0, kPanelHi, 3, kAccent);
    ui::text(list, fonts_.regular, menu_items[9], 322, 960, 25, kAccentText, Align::center);
    list.line(322 - w / 2, 965, 322 + w / 2, 965, 1, kAccentText);
    const std::string title = settings ? "Settings" : panel_ == Panel::about ? "About KamTape XL" :
                              panel_ == Panel::more ? "More..." : page.title;
    ui::text(list, fonts_.regular, fonts_.regular.font->fit(title, 36, 835), 533, 116, 36, kText);
    search_box(list, fonts_.regular, {1401, 81, 395, 44}, page.list == ListKind::tag ? page.arg : "");
    list.bordered_rect(browse, 0, black, 4, kLine);
}

void App::draw_row(gfx::DrawList &list, const Video &v, Rect r, bool focused, bool small) const
{
    if (focused)
        list.bordered_rect(r, 0, Color::rgb(0x3f3f3f), 3, kAccent);
    const Rect thumb{r.x + r.w * 0.007f, r.y + r.h * 0.059f, r.w * (small ? .20f : .14f), r.h * .88f};
    draw_thumbnail(list, v, thumb, 0);
    list.gradient_rect({thumb.x, thumb.y, thumb.w, thumb.h * 0.44f}, 0, kText.with_alpha(0.17f), kClear);
    const float x = r.x + r.w * (small ? .225f : .165f);
    const float fs = small ? 29 : 35;
    ui::text(list, fonts_.regular, fonts_.regular.font->fit(v.title.empty() ? "Untitled" : v.title,
             fs, r.x + r.w - x - 10), x, r.y + r.h * .40f, fs, kText);
    const float cy = r.y + r.h * .69f;
    draw_stars(list, v.rating_avg, x, cy, small ? 24 : 31);
    const float size = small ? 23 : 26;
    const auto detail = [&](float start, float width, const std::string &value) {
        ui::text(list, fonts_.regular, fonts_.regular.font->fit(value, size, r.w * width),
                 r.x + start * r.w, cy + size / 3, size, grey);
    };
    if (v.length_seconds > 0)
        detail(small ? .495f : .33f, small ? .14f : .13f, format_length(v.length_seconds));
    if (!v.author.empty() || v.view_count > 0)
        detail(small ? .64f : .465f, small ? .35f : .195f, views_label(v.view_count));
    if (!small)
        detail(.665f, .33f, v.author);
}

void App::draw_focus(gfx::DrawList &list, const Rect &r, float radius) const
{
    const float pulse = 0.5f + 0.5f * std::sin(time_ * 3.0f);
    list.glow(r, radius, 16.0f + 6.0f * pulse, kAccent.with_alpha(0.28f + 0.1f * pulse));
    list.bordered_rect(r.inset(-5.0f), radius + 5.0f, kClear, 4.0f, kAccent);
}

void App::draw_spinner(gfx::DrawList &list, float cx, float cy, float radius) const
{
    list.ring(cx, cy, radius, radius * 0.22f, kLine);
    list.arc(cx, cy, radius, radius * 0.22f, time_ * 5.0f, 1.6f, kAccent);
}

void App::draw_stars(gfx::DrawList &list, double rating, float x, float cy, float size) const
{
    for (int i = 0; i < 5; ++i)
    {
        const float cx = x + size * 0.5f + static_cast<float>(i) * (size + 6.0f);
        const double fill = std::clamp(rating - i, 0.0, 1.0);
        list.star(cx, cy, size * 0.5f, kBadge);
        if (fill >= 0.75)
        {
            list.star(cx, cy, size * 0.5f, kAmber);
        }
        else if (fill >= 0.25)
        {
            list.push_clip({cx - size * 0.5f, cy - size * 0.5f, size * 0.5f, size});
            list.star(cx, cy, size * 0.5f, kAmber);
            list.pop_clip();
        }
    }
}

void App::draw_thumbnail(gfx::DrawList &list, const Video &video, const Rect &r, float radius) const
{
    const Texture texture = video.thumbnail_url.empty() ? Texture{} : thumbs_->get(video.thumbnail_url);
    if (texture.id != 0 && texture.width > 0 && texture.height > 0)
    {
        // cover the rectangle, cropping the longer side
        const float ta = static_cast<float>(texture.width) / static_cast<float>(texture.height);
        const float ra = r.w / r.h;
        Rect uv = gfx::kFullUv;
        if (ta > ra)
        {
            uv.w = ra / ta;
            uv.x = (1.0f - uv.w) * 0.5f;
        }
        else
        {
            uv.h = ta / ra;
            uv.y = (1.0f - uv.h) * 0.5f;
        }
        list.image(texture.id, r, uv, Color{1, 1, 1, 1}, radius);
    }
    else
    {
        list.gradient_rect(r, radius, kBadge, kPanel);
        const float s = std::min(r.w, r.h) * 0.16f;
        list.circle(r.cx(), r.cy(), s * 1.25f, Color{1, 1, 1, 0.06f});
        list.triangle({r.cx() - s * 0.4f, r.cy() - s * 0.55f, s * 1.1f, s * 1.1f}, kDim, 0.0f, 1.5708f);
    }
}

void App::draw_panel(gfx::DrawList &list) const
{
    if (panel_ == Panel::about)
    {
        ui::text(list, fonts_.bold, std::string(kAppName) + " " + kVersion, 656, 274, 44, kText);
        ui::paragraph(list, fonts_.regular,
                      "An unofficial TV client for KamTape. The native interface follows YouTube XL as preserved "
                      "by YT2009. Video lists, comments and ratings come from KamTape. Favorites stay on this PS5.",
                      656, 360, 34, 980, 48, kText);
        ui::text(list, fonts_.regular, kSourceUrl, 656, 668, 32, kAccentText);
        ui::text(list, fonts_.regular, "GPL v3 or later     /     Playback powered by FFmpeg", 656, 730, 28, kMuted);
        return;
    }
    const auto items = more_items();
    for (int i = 0; i < int(items.size()); ++i)
    {
        Rect r{635, 200 + i * 94.f, 1045, 70};
        button(list, r, false, i == panel_focus_);
        ui::text(list, fonts_.regular, fonts_.regular.font->fit(items[i], 32, 985), r.x + 24, r.cy() + 11, 32, kText);
    }
}

void App::draw_settings(gfx::DrawList &list) const
{
    const char *labels[] = {"Focus videos on startup", "Keyboard", "USB keyboard", "Interface sounds",
                            "Clear recent pages and searches", "Updates"};
    const std::string values[] = {
        settings_.open_xl_on_start ? "On" : "Off",
        settings_.system_keyboard ? "PS5 keyboard" : "KamTape keyboard",
        settings_.usb_input ? "On" : "Off", kSoundNames[settings_.sounds],
        std::to_string(settings_.recent.size() + settings_.searches.size()) + " saved",
        update_state_ == Updater::State::checking ? "Checking..." :
        update_state_ == Updater::State::available ? "Install " + update_release_.version : "Check now"};
    for (int i = 0; i < kSettingsRows; ++i)
    {
        Rect r{628, 242 + i * 106.f, 1052, 75};
        button(list, r, false, i == settings_focus_);
        ui::text(list, fonts_.regular, labels[i], r.x + 25, r.cy() + 12, 35, kText);
        ui::text(list, fonts_.regular, values[i], r.x + r.w - 25, r.cy() + 10, 30, kAccentText, Align::right);
    }
    ui::text(list, fonts_.regular, std::string(kAppName) + " " + kVersion, 628, 915, 27, kMuted);
}

void App::draw_videos(gfx::DrawList &list, const Page &page) const
{
    const int count = int(page.videos.size());
    paddle(list, {515, 141, 1278, 37}, true, page.top_row > 0);
    paddle(list, {515, 954, 1278, 37}, false, page.top_row + 5 < count || page.more);
    if (!count)
    {
        const std::string message = !page.error.empty() ? page.error : page.ticket ? "Loading..." :
                                    page.list == ListKind::favorites ? "No favorites saved yet" : "No videos found";
        ui::paragraph(list, fonts_.regular, message, 1154, 550, 34, 1090, 47, kText, 3, Align::center);
        if (page.ticket)
            draw_spinner(list, 1154, 449, 32);
        else
            ui::text(list, fonts_.regular, !page.error.empty() ? "Press Cross to retry" : "Press Circle to go back",
                     1154, 732, 30, kMuted, Align::center);
        return;
    }
    for (int i = 0; i < 5 && page.top_row + i < count; ++i)
    {
        const int index = page.top_row + i;
        draw_row(list, page.videos[index], {527, 188 + i * 153.f, 1252, 141},
                 !page.menu && page.focus == index, false);
    }
    const auto counter = std::to_string(page.focus + 1) + " / " + std::to_string(count) + (page.more ? "+" : "");
    ui::text(list, fonts_.regular, counter, 1762, 1030, 26, kText, Align::right);
    if (page.ticket)
        draw_spinner(list, 1555, 1021, 14);
}

void App::draw_details(gfx::DrawList &list, const Page &page) const
{
    const auto &v = page.details.video;
    const auto &s = player_.state();
    const bool full = page.fullscreen;
    const bool focus = page.zone == WatchFocus::side;
    const Rect box = full ? Rect{0, 0, 1920, 1080} : player;
    list.rounded_rect(box, 0, black);
    if (s.texture)
    {
        const float w = std::min(box.w, box.h * s.aspect);
        const float h = w / s.aspect;
        list.image(s.texture, {box.cx() - w / 2, box.cy() - h / 2, w, h}, gfx::kFullUv, kText);
    }
    if (s.failed || s.ended || (!s.paused && s.buffering))
    {
        list.rounded_rect(box, 0, black.with_alpha(.65f));
        if (s.failed)
        {
            ui::text(list, fonts_.regular, "This video couldn't play in KamTape XL.", box.cx(), box.cy() - 20,
                     34, kText, Align::center);
            ui::text(list, fonts_.regular, "Cross to retry     OPTIONS to watch in browser", box.cx(),
                     box.cy() + 36, 28, kAccentText, Align::center);
        }
        else if (s.ended)
            ui::text(list, fonts_.regular, "Press Cross to replay", box.cx(), box.cy(), 36, kText, Align::center);
        else
            draw_spinner(list, box.cx(), box.cy(), 37);
    }
    if (!s.failed && (page.time < page.controls_until || s.paused || s.ended || s.buffering))
    {
        const float y = box.y + box.h - (full ? 98 : 49);
        const float x = box.x + (full ? 96 : 24);
        const float w = box.w - 2 * (x - box.x);
        list.gradient_rect({box.x, y - 60, box.w, box.y + box.h - y + 60}, 0, kClear, black);
        list.rounded_rect({x - 10, y - 34, w + 20, 68}, 0, black.with_alpha(0.75f));
        if (s.paused || s.ended)
            list.triangle({x + 12, y - 15, 26, 30}, kText, 0, 1.5708f);
        else
            for (int i = 0; i < 2; ++i)
                list.rounded_rect({x + 10 + i * 17.f, y - 14, 9, 28}, 0, kText);
        const double duration = s.duration > 0 ? s.duration : v.length_seconds;
        const std::string time = format_length(int(s.position)) + " / " + format_length(int(duration));
        const float width = w - 153 - fonts_.regular.measure(time, 26);
        const float frac = duration > 0 ? float(std::clamp(s.position / duration, 0., 1.)) : 0;
        list.rounded_rect({x + 60, y - 6, width, 12}, 0, kPanelHi);
        list.rounded_rect({x + 60, y - 6, width * frac, 12}, 0, Color::rgb(0xc2261d));
        list.circle(x + 60 + width * frac, y, 9, kText);
        ui::text(list, fonts_.regular, time, x + w - 67, y + 9, 26, kText, Align::right);
        for (int i : {-1, 1})
            for (int j : {-1, 1})
            {
                const float cx = x + w - 26 + i * 16.f, cy = y + j * 13.f;
                list.line(cx, cy, cx - i * 10, cy, 4, kText);
                list.line(cx, cy, cx, cy - j * 8, 4, kText);
            }
    }
    if (full)
        return;
    draw_logo(list, {97, 69, 272, 83});
    ui::text(list, fonts_.regular, fonts_.regular.font->fit(v.title, 59, 1420), 398, 142, 59, kText);
    back_strip(list, 176, 826);
    search_box(list, fonts_.regular, {1154, 178, 669, 46}, "");
    list.bordered_rect(side, 0, black, 4, kLine);
    if (page.side == Side::info)
    {
        const Rect author{1194, 313, 592, 57};
        button(list, author, false, focus && page.side_index == 0);
        ui::text(list, fonts_.regular, fonts_.regular.font->fit(v.author, 32, 562), author.cx(), 353, 32, kText,
                 Align::center);
        if (v.upload_time > 0)
            ui::text(list, fonts_.regular, "Added: " + format_date(v.upload_time), 1194, 409, 30, kText);
        ui::text(list, fonts_.regular, "Views: " + format_count(v.view_count), 1194, 452, 30, kText);
        draw_stars(list, v.rating_avg, 1569, 441, 37);
        ui::paragraph(list, fonts_.regular, v.description, 1194, 515, 31, 592, 39, kText, 4);
        auto tags = split_tags(v.tags);
        if (!tags.empty())
        {
            const int tag = std::clamp(page.side_index - 1, 0, int(tags.size()) - 1);
            const bool current = focus && page.side_index != 0;
            button(list, {1194, 673, 592, 55}, false, current);
            const std::string caption = "Tag " + std::to_string(tag + 1) + " / " + std::to_string(tags.size()) +
                                        "     " + tags[tag];
            ui::text(list, fonts_.regular, fonts_.regular.font->fit(caption, 28, 550), 1216, 710, 28, kText);
        }
        std::string channels;
        for (const auto &channel : page.details.channels)
            channels += (channels.empty() ? "" : ", ") + channel;
        ui::text(list, fonts_.regular, fonts_.regular.font->fit(channels, 24, 590), 1194, 765, 24, kMuted);
        for (int i = 0; i < std::min(2, int(page.details.comments.size())); ++i)
        {
            const auto &comment = page.details.comments[i];
            ui::text(list, fonts_.regular, fonts_.regular.font->fit(comment.author + ": " + comment.text, 25, 592),
                     1194, 812 + i * 38.f, 25, kMuted);
        }
    }
    else if (page.side == Side::related)
    {
        const int start = page.side_index / 5 * 5;
        const int count = int(page.videos.size());
        paddle(list, {1157, 291, 665, 26}, true, start > 0);
        paddle(list, {1157, 875, 665, 26}, false, start + 5 < count);
        if (count == 0)
            ui::text(list, fonts_.regular, page.related_ticket < 0 ? "No related videos" : "Loading...",
                     side.cx(), side.cy(), 31, kText, Align::center);
        for (int i = 0; i < 5 && start + i < count; ++i)
            draw_row(list, page.videos[start + i], {1165, 325 + i * 110.f, 649, 101},
                     focus && page.side_index == start + i, true);
    }
    else
    {
        ui::text(list, fonts_.regular, "Share this video", side.cx(), 490, 38, kText, Align::center);
        ui::paragraph(list, fonts_.regular, std::string(kOrigin) + "/watch?v=" + http::escape(v.id),
                      side.cx(), 589, 27, 610, 38, kAccentText, 3, Align::center);
    }
    const char *labels[] = {favorite(v) ? "Unfavorite" : "Favorite", "Flag", "Share", "Info", "Related"};
    const float edges[] = {173, 499, 826, 1153, 1498, 1843};
    for (int i = 0; i < 5; ++i)
    {
        const Rect r{edges[i], 926, edges[i + 1] - edges[i] - 19, 81};
        const bool selected = i == (page.side == Side::related ? 4 : page.side == Side::info ? 3 : 2);
        button(list, r, selected, page.zone == WatchFocus::buttons && i == page.action);
        ui::text(list, fonts_.regular, labels[i], r.cx(), r.cy() + 12, 35, kText, Align::center);
    }
}

void App::draw_footer(gfx::DrawList &list) const
{
    const Page &page = pages_.back();
    if (page.screen == Screen::details && page.fullscreen)
        return;
    const float y = 1035;
    float x = 174;
    const auto hint = [&](const char *key, const char *value) { x = draw_hint(list, key, value, x, y); };
    if (page.screen == Screen::details)
    {
        hint("cross", page.zone == WatchFocus::video ? "Play / Pause" : "Select");
        hint("square", "Full screen");
        hint("Left / Right", "Seek 10s");
        hint("L1 / R1", "Prev / Next");
        hint("triangle", "Search");
        hint("OPTIONS", "Browser");
        hint("circle", "Back");
    }
    else if (screen_ == Screen::settings || panel_ != Panel::list)
    {
        hint("cross", "Select");
        hint("circle", "Back");
    }
    else
    {
        x = 519;
        hint("cross", page.menu ? "Select" : "Watch");
        hint("square", "Full screen");
        hint("triangle", "Search");
        hint("L1 / R1", "Page");
        hint("circle", "Back");
    }
}

void App::draw_status(gfx::DrawList &list) const
{
    const float age = time_ - status_time_;
    if (status_.empty() || age < 0.0f || age > 4.0f)
        return;
    const float alpha = std::min(tween::cubic_out(age / 0.2f), std::clamp((4.0f - age) / 0.5f, 0.0f, 1.0f));
    const std::string text = fonts_.regular.font->fit(status_, 26.0f, 1200.0f);
    const float w = fonts_.regular.measure(text, 26.0f) + 72.0f;
    const Rect r{960.0f - w / 2.0f, 894.0f + (1.0f - alpha) * 12.0f, w, 56.0f};
    list.push_opacity(alpha);
    list.shadow(r, 28, 24, Color{0, 0, 0, 0.5f});
    list.rounded_rect(r, 28, status_error_ ? Color::rgb(0x4a1d1b) : kPanelHi);
    list.bordered_rect(r, 28, kClear, 1.5f, status_error_ ? kError : kLine);
    list.circle(r.x + 30, r.cy(), 6, status_error_ ? kError : kAmber);
    ui::text(list, fonts_.regular, text, r.x + 48, r.cy() + 9, 26, kText);
    list.pop_opacity();
}

void App::draw(gfx::DrawList &list) const
{
    draw_background(list);
    if (splash_)
    {
        draw_logo(list, {310, 354, 1300, 372});
        return;
    }
    const Page &page = pages_.back();
    if (page.screen == Screen::details)
        draw_details(list, page);
    else
    {
        draw_menu(list);
        if (screen_ == Screen::settings)
            draw_settings(list);
        else if (panel_ == Panel::list)
            draw_videos(list, page);
        else
            draw_panel(list);
    }
    draw_footer(list);
    osk_.draw(list, fonts_.regular, fonts_.bold);
    if (dialog_)
        draw_update_dialog(list);
    draw_status(list);
}

} // namespace hui::kt
