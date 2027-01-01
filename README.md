# KamTape XL for PS5

A native PS5 homebrew client for [KamTape](https://www.kamtape.com/).
The interface follows the [YouTube XL layout preserved by YT2009](https://github.com/ftde0/yt2009/tree/main/xl).
This is an unofficial beta based on v0.4.0. The desktop tests use sample data
and a generated test pattern. Live playback on a real PS5 still needs verification.

![Spotlight with five videos and the XL menu](docs/media/xl.jpg)

## Try the XL build

1. Sign into GitHub and open the latest successful **Build** check on this branch.
2. Download **PPSA52005** from the run's **Artifacts** section. Extract the outer archive, then extract `PPSA52005.zip`.
3. Back up any existing install. Copy the `PPSA52005` folder to `/data/homebrew/` on a PS5 that runs homebrew, then open KamTape.

This branch retains the beta's title ID and content version. The original
v0.4.0-beta release still has the earlier interface.

## Browse

- **Spotlight** loads the existing featured feed. **Top Rated** and **Most Viewed** sort that feed on the console.
- **Search** uses the KamTape tag API. Selecting the author on the Info panel lists their videos. Related uses the first tag or falls back to the author.
- **More...** contains local Favorites, recent addresses, Go to a page and the browser version of XL. A KamTape `watch?v=...` address can start the native player directly.
- **Sign In** and **Flag** open KamTape in the browser. Flag opens the video's page for manual reporting. Share displays its address. The app saves up to 40 favorites on this PS5.
- **Settings** controls initial focus, keyboards, interface sounds, recent history and GitHub updates.

The API settings file remains `/download0/kamtape/api.json`. The default developer ID is blank.
If the service reports a missing developer ID, use your KamTape ID in that file, for example
`{"base":"https://www.kamtape.com/api2_rest","devId":"YOUR_ID"}`. Avoid committing personal IDs.

![Watch screen showing the generated test pattern](docs/media/watch.jpg)

## Controls

| Input | Browse | Watch |
|---|---|---|
| Cross | Select or watch | Play, pause, retry, replay or select |
| Circle | Back or toggle menu at home | Leave full screen, return focus to video or go back |
| Left / Right | Enter or leave the menu | Seek 10 seconds when the player has focus |
| Up / Down | Move | Focus side panel or bottom buttons |
| L1 / R1 | Previous or next page | Previous or next video in the list |
| Square | Watch full screen | Toggle full screen |
| Triangle | Search by tag | Pause and search |
| OPTIONS | Settings | Pause and open the watch page in the browser |

A USB keyboard can navigate with arrows, Enter, Escape, Page Up and Page Down.
Tab maps to OPTIONS. Space toggles full screen on the watch screen.

![Related videos in the watch panel](docs/media/related.jpg)

On the KamTape keyboard:

| | Controller | USB keyboard |
|---|---|---|
| Type the focused key | ✕ | any key |
| Delete | □ | Backspace, Delete |
| Space (`/` on Go to a page) | △ | Space |
| Move the cursor | L1, R1 (L2: to the start) | ←, →, Home, End |
| Caps | L3 | Shift |
| Done | OPTIONS or R2 | Enter |
| Cancel | ○ | Escape |

## How it works

The app is a native title (`eboot.bin`, `sce_sys/`) with its own OpenGL interface,
built on the same native-app tooling as
[Flashpoint PS5](https://github.com/Richie133/flashpointps5).

- **The KamTape API.** Lists and details come from KamTape's developer API
  (`kamtape.videos.list_featured`, `list_by_tag`, `list_by_user`, `get_details`),
  which follows YouTube's 2005 REST API: GET requests to
  `http://www.kamtape.com/api2_rest` with `method`, `dev_id` and the method's
  parameters, answered in XML. The endpoint and the developer ID are in
  [`src/kt/config.hpp`](src/kt/config.hpp). Requests and thumbnails go through
  libcurl and OpenSSL ([PacBrew](https://github.com/ps5-payload-dev/pacbrew-repo))
  with the boilerplate's console shim (`src/platform/ps5/console_curl.c`), on
  background threads.
- **Watching** requests KamTape `get_video` streams over HTTPS. The decoder tries WebM, MP4 and the default source. It reads 1 MiB byte ranges, with an 8 MiB limit for whole-file responses from servers that ignore ranges. A pinned FFmpeg build decodes frames on a worker thread, the GL renderer displays them, and the existing mixer plays 48 kHz stereo audio. Unsupported streams can be opened with OPTIONS.
- **Text** comes from the app's own keyboard (`src/kt/osk.cpp`), or from the system
  keyboard (`libSceImeDialog`) when Settings asks for it. A USB keyboard is read
  through `libSceKeyboard`, loaded by its sysmodule ID when the app starts, so a
  console without it still runs the app; if starting it ever crashes the app, the
  next start turns it off and says so. Settings are saved in the title's own
  storage (`/download0/kamtape/settings.json`).

### Updates

About four seconds after it starts, the app asks GitHub for this repository's
releases (`api.github.com/repos/Richie133/Kamtape-PS5/releases`) and looks for
one with a higher `contentVersion` than its own. A release qualifies when its
notes carry the two lines the release workflow writes,

    `PPSA52005.zip` sha256: `<sha256>`
    contentVersion: `01.000.004`

and `PPSA52005.zip` is attached (GitHub's own digest of the file is preferred to
the line in the notes). Older releases, made before the app could update itself,
are skipped. If one is newer, a dialog shows its notes; the badge on Settings and
**Settings ▸ Updates** keep it there after **Later**.

**Update now** hands the release to the self-update kit of the PS5 Native App
Boilerplate (`src/third_party/update_check/self_update.*`, as ProsperoRadio and
ProsperoEden carry it). The app sends `self-updater.elf`
(`third_party/self_update_helper`) to the console's payload loader on loopback port
9021, downloads the zip from github.com and streams it to the helper. Both check
the size and SHA-256; the helper unpacks it next to the installed folder and
checks that it is PPSA52005 at the version announced. The app then closes, and the
helper puts the new files in place and posts a notification. Until that moment,
Cancel, a failure or a lost connection leaves the installed app untouched. Apps
installed as an image (not a folder) are refused, and with no payload loader the
dialog says so and offers the release page.

## Building

On Linux or WSL with clang-18, lld, Python 3 and ninja:

```sh
make             # dist/PPSA52005/ and dist/PPSA52005.zip
make test        # the PC tests (addresses, the keyboard's text field, the XML reader, the API
                 # answers, reading releases) and a fuzz run of the parsers (SANITIZE=1: under ASan/UBSan)
make snapshots   # the app on a PC with the sample data in host/fixtures, pictures in build/snapshots
                 # (the update screens play against a stand-in helper; SANITIZE=1 works here too)
make help        # everything else
```

The first build downloads the pinned [PS5 Payload SDK](https://github.com/ps5-payload-dev/sdk),
[ps5-opengl](https://github.com/darkxex/ps5-opengl) and the PacBrew ports (libcurl,
OpenSSL) into `.deps/` and checks their checksums.

The first console build also needs Git to fetch the pinned FFmpeg revision in
`tools/build-decoder.sh`. The PC snapshot build needs Mesa EGL/OpenGL and FFmpeg 7
development libraries (avformat, avcodec, avutil, swscale, swresample).

Run `USE_CCACHE=0 bash tools/check-player.sh` with ffmpeg installed to generate
MP4 and WebM fixtures and check video texture upload, audio samples, pause,
seek, end, replay, cancellation and unavailable media. For watch screenshots run
`KT_TEST_MEDIA="$PWD/build/player/clip.webm" make snapshots USE_CCACHE=0`.
Without a test clip, the watch screen shows its unavailable-media state.

The PC build never touches the network: `host/http_host.cpp` answers from
`host/fixtures/`, invented videos in the API's layout drawn by
`host/fixtures/make_fixtures.py`.

### Releases

Pushing a tag such as `v0.2.0-beta`, or running the **Build** workflow with a
release tag, builds the app on GitHub Actions and publishes `PPSA52005.zip` on a
release for that tag (a pre-release when the tag has `alpha`, `beta` or `rc` in
it), with its sha256 and contentVersion in the notes, which is what the app's
updater reads. Raise `contentVersion` in `sce_sys/param.json` before every
release: that's how installed copies know there is something newer.

## Licence

GPL-3.0-or-later; see `LICENSE` and `THIRD_PARTY_NOTICES.md`. The KamTape name and logo
belong to KamTape.
