# ReflectDesk · Always-on Desktop Terminal

> An always-on reflective screen holding weather, time, games, reading, music, and news.

**English (current)** · [简体中文](README.md)

ReflectDesk runs on the **ESP32-S3** and a **4.2-inch reflective LCD (RLCD)**. It is an all-in-one terminal made to sit on a desk for the long haul, packing a weather clock, Pomodoro timer, Game Boy emulator, e-book reader, music player, and news board onto one 400×300 monochrome screen. The reflective screen forms its image from ambient light and needs no backlight, so it stays readable for long periods, while Wi-Fi, Bluetooth, and audio are kept strictly to the few seconds they are actually used. Unlike e-paper, it does not hold its image when power is removed; the picture is maintained by continuous low-power refreshing and disappears as soon as power is cut.

On boot you get a card-style main menu, two rows by four columns, operable with both the physical buttons and a Bluetooth gamepad. This branch does not include OTA online updating; to update, flash the firmware from a [Release](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases).

![Main menu](RLCD_CLOCK/tests/mainmenu_preview.png)

*This image is rendered offline by `RLCD_CLOCK/tests/mainmenu_preview.py` with the same dot matrix and fonts as the firmware, so it matches the actual display.*

## Relationship to Upstream

ReflectDesk derives from [`wickenzh/ESP32-S3-RLCD-4.2`](https://github.com/wickenzh/ESP32-S3-RLCD-4.2). The original author is **wickenzh**, who owns the copyright and license, and all upstream attribution, licensing, and links are kept intact. The non-commercial restrictions on original work are described in [`LICENSE`](LICENSE).

On top of that, this branch turns "one screen" into "one desktop terminal":

- **New home page** as a card-style main menu, with 8 cards tying the features together.
- **Rebuilt weather clock**, with large seven-segment digits refreshed per second, weather from Open-Meteo, and a full CJK font on the TF card so it is no longer limited by a firmware font subset.
- **Five new work pages**: Pomodoro, Game Boy emulator, reading, music, and news, all fully usable rather than placeholders.
- **New browser file service** for managing the TF card over the local network.
- **Dropped unused modules** (the Xiaozhi AI runtime, `weather_city_mcp`, the publishing workflow, and web build scripts) to free up the app partition.

The current version is **v1.9**. See the table below for supported features and [Releases](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases) for the changelog.

## Feature Overview

| Module | In one line | Status |
|---|---|---|
| Weather clock | Large seven-segment time + calendar + online weather, always-on fallback page | Available |
| Pomodoro | Classic 25/5/15 rhythm, daily stats survive power loss | Available |
| Games | Game Boy emulator, Bluetooth gamepad, battery-backed saves | Available |
| Reading | TXT / EPUB plain text, table of contents, bookmarks, full screen | Available |
| Music | Play / pause / skip, per-line highlighted lyrics | Available |
| News | Four categories of daily hot lists, scrolling titles + intro popups | Available |
| File service | Manage the TF card in a browser, upload / download / rename / delete | Available |
| Settings | Page toggles, ordering, provisioning, sound, system | Available |
| AI assistant | Agent context usage, LAN session details, spoken reply clips | Available |

The AI assistant page reads the Agent status service on the PC (by default `http://<PC-IP>:8791/status`). Its AI status view shows context usage, session title, and sync latency, while the AI assistant view shows conversation content only. The PC address is stored in device NVS and can be updated over the LAN when DHCP changes. The page also provides a HachimoDock-compatible LAN service: it accepts session snapshots and, when an Agent reply finishes, randomly plays a voice clip stored under `/sdcard/voice/<tag>/` on the TF card. Clips are raw 16 kHz mono S16LE PCM; synthesis happens on the PC.

The UI is built mainly with **LVGL**; large clock digits, images, and curves use custom LVGL Canvas drawing, and the underlying RLCD driver handles monochrome output with partial refresh prioritized.

## Quick Start

- [Quick user guide](docs/User_zh.md) · [Detailed user guide](docs/User_Detailed_zh.md) (flashing, provisioning, page settings, troubleshooting)
- [Contributing guide](CONTRIBUTING.md) · [Security policy](SECURITY.md)
- [AGENTS.md for AI agents](AGENTS.md) (architecture, build workflow, and pitfalls — read before changing code)
- [Third-party notices](THIRD_PARTY_NOTICES.md) · [Project license](LICENSE)
- [Minimum-power Power Demo](docs/Power%20Demo/README.md) · [Device simulation preview](https://wickenzh.github.io/ESP32-S3-RLCD-4.2/#screens)

### Related Projects

- [Official Waveshare product page](https://www.waveshare.com/product/esp32-s3-rlcd-4.2.htm) · [Official documentation](https://docs.waveshare.com/ESP32-S3-RLCD-4.2): board specs and hardware resources
- [Upstream web client](https://wickenzh.github.io/ESP32-S3-RLCD-4.2/): the upstream project's tool for configuring resources, converting images, verifying flashing, and reading serial logs (this branch does not include its source; the firmware uses its own setup portal and file service)
- [ESP32-S3-RLCD-4.2_UP](https://github.com/wickenzh/ESP32-S3-RLCD-4.2_UP): upstream OTA firmware image repository

## Main Menu and Controls

The main menu is a 400×300 monochrome canvas with 8 cards in two rows by four columns; the selected card gets a bold double-line inner frame. The top status bar holds date and time, temperature and humidity, Wi-Fi, Bluetooth, and battery on one line; under the weather clock card it shows the weekday, with a solar term appended when applicable, for example "Wed · Spring Equinox", updated across days with partial refresh only. The games and settings pages can only be entered from the main menu, and left/right page switching elsewhere skips the games page so you cannot accidentally enter it.

### Physical Buttons

| Context | Action | Effect |
|---|---|---|
| Main menu | BOOT single / double click | Move right one card / enter gamepad pairing page |
| Main menu | KEY single click / long press | Move left one card / enter the selected module |
| Any page | BOOT + KEY together | Return to main menu |

> A single click settles only after the double-click window passes; a long press is used to enter a module. All three share the same two buttons and are told apart by duration.

### Bluetooth Gamepad (Global)

Outside the game running page, the gamepad works on every page:

| Button | Effect |
|---|---|
| LB + RB together | Return to main menu (highest priority, on all non-game-running pages) |
| D-pad up/down, left/right short press | Move selection or focus |
| Left/right long press | Switch work page (right = next, left = previous) |
| A / B | Confirm / back |

The gamepad service stays resident on all pages and does not disconnect when switching pages; it powers off after 5 minutes idle to save energy, and double-clicking BOOT on the main menu brings Bluetooth back up for easy reconnection. The device runs NimBLE Central with a built-in HID 1.11 report descriptor parser; Hat directions are self-calibrated at runtime to work around inconsistent vendor descriptors, and the pairing page requires pressing the same key three times in a row to avoid cross-key confusion.

## Weather Clock

The always-on fallback page has two sub-pages, "Time and Calendar" and "Weather Forecast". A physical BOOT short press switches between the two sub-pages, a KEY short press returns to the main menu, and neither switches to another work page; gamepad B or LB+RB returns as well.

- **Time and Calendar**: DSEG7 large seven-segment time, month and date card, weekday and lunar date, analog dial, and the current month's calendar. The second hand and large seconds digits are refreshed per second.
- **Weather Forecast**: current conditions and "feels like", high and low, wind and UV, 24-hour hourly and 5-day forecasts, from an online cache; placeholders are shown when offline.

| Time and Calendar | Weather Forecast |
|:---:|:---:|
| ![Time and calendar](RLCD_CLOCK/tests/time_calendar_render_2x.png) | ![Weather forecast](RLCD_CLOCK/tests/time_calendar_weather_render_2x.png) |

Both pages follow "partial refresh whenever possible", and hidden pages are no longer drawn. The weather source can be QWeather or Open-Meteo and the two are never auto-mixed; without a QWeather key it falls back to Open-Meteo, which shows US AQI. The city can be set manually and defaults to Chengdu, Sichuan. Data comes from [Open-Meteo](https://open-meteo.com/) / [CAMS](https://atmosphere.copernicus.eu/), city lookup uses [GeoNames](https://www.geonames.org/), and the public services are for non-commercial use only.

## Pomodoro

The classic 25 / 5 / 15 minute rhythm; the countdown is refreshed per second and the screen updates only when the digits change.

| Phase | Duration | Flow |
|---|---|---|
| Focus FOCUS | 25 minutes | 4 consecutive rounds per cycle |
| Short break SHORT BREAK | 5 minutes | After each completed focus round |
| Long break LONG BREAK | 15 minutes | After the 4th focus round, then back to focus |

When time is up it automatically enters the next phase and starts counting; SESSION records which round it is. Today's pomodoros, accumulated focus time, and interruption count are written to NVS and survive power loss, with the daily count reset across days. Double-click reset returns to focus round 1 at 25:00 and goes idle, but does not clear the statistics. The Pomodoro card on the main menu shows the current mode duration and the number of completed blocks today.

| Context | Action | Effect |
|---|---|---|
| Pomodoro | Gamepad A / BOOT single click | Start / pause |
| Pomodoro | Gamepad A double click / KEY double click | Reset |
| Pomodoro | Gamepad D-pad / BOOT double click | Switch MODE |
| Pomodoro | Gamepad B / KEY single click / LB+RB | Return to main menu |

![Pomodoro screen](RLCD_CLOCK/tests/pomodoro_preview.png)

## Games

The Game Boy emulator uses the Peanut-GB core with minigb_apu for sound, reads ROMs from the TF card, and supports a Bluetooth gamepad, battery-backed saves, and 4-level grayscale.

![Game page body-sidebar layout](RLCD_CLOCK/tests/chrome_preview.png)

### Adding ROMs

Put ROMs in `rom/gb` at the root of the TF card (`/sdcard/rom/gb` on the device; the directory is created automatically on first entering the games page). The card must be FAT32, with at most 64 ROMs, each up to 4MB; filenames support Chinese (UTF-8). If you would rather not remove the card, the setup portal lets you upload from a browser on the same network, via `/roms/list`, `/roms/upload?name=xxx.gb`, and `/roms/delete?name=xxx.gb`, with a 1300 KiB per-upload limit. With no card inserted it prompts you to insert a TF card.

### Controls

| Context | Action | Effect |
|---|---|---|
| ROM list | BOOT short press / gamepad up-down | Move focus among 4 ROM rows and the volume bar |
| ROM list | KEY short press / gamepad A, B | Start game / adjust volume |
| ROM list | Gamepad left-right | Volume down / up one step |
| In game | Gamepad buttons | A/B/D-pad/START/SELECT map directly |
| In game | Both buttons held 600ms / 1.5s | Pause / exit |
| In game | LB + RB | Return to main menu |
| Main menu | BOOT double click | Enter gamepad pairing page |

The 160×144 picture is scaled 2× to 320×288 and centered, with 40px on each side drawn as a Game Boy body sidebar showing battery, time, date, gamepad state, and volume.

### 4-level Grayscale

The original handheld had 4 gray levels, but the panel is pure black and white, so **spatial dithering** trades area for gray. The reflective screen refreshes slowly, so temporal dithering is out (alternating patterns frame to frame become a slow, harsh flicker and amplify ghosting); the pattern stays fixed every frame. The default is **4×4 Bayer ordered dithering**: at the native 160×144 resolution a 4×4 threshold matrix decides each pixel black or white, then nearest-neighbor scales 2×, giving fine texture and even transitions. A 2×2 spatial PWM mode is also available (better pixel-art fidelity). Gray density uses `{16,12,4,0}` from the real DMG palette's relative luminance rather than an even split, preserving highlight detail. Neither mode adds framebuffer or SPI cost.

![4-level grayscale dithering comparison](RLCD_CLOCK/tests/dither_preview.png)

*Left is 2×2 spatial PWM, right is 4×4 Bayer ordered dithering; Bayer is the current default.*

### Saves and Volume

- **Saves**: cartridge RAM is written to `<rom name>.sav`, marked dirty only when a value actually changes, written on pause and exit, and read back at startup. Cutting power without pausing loses progress since the last write, which is inherent to battery-backed saves.
- **Volume**: a volume bar at the bottom of the list page, mute + 5 steps (20/40/60/80/100), defaulting to 80% and stored in NVS. Volume can only be changed outside the game and takes effect the next time the game starts.

## Reading

The library and text share one 400×300 canvas, written directly pixel by pixel with precise partial refresh. TXT is auto-detected as UTF-8 / UTF-16 (BOM) / GB2312-GBK; EPUB is unpacked and XHTML body text extracted in OPF spine order, stripping tags, scripts, styles, and images to keep only text (this screen is text-only), with entities decoded, and simplified epubs without an OPF falling back to package order. A single plain-text book is capped at 4MB; unpacking a two- or three-million-character novel takes about 3 to 4 seconds.

![Reading page](RLCD_CLOCK/tests/reading_preview_12px.png)

- **Library**: 6 books per screen (2 columns by 3 rows), sorted by most recently read.
- **Text**: about 26 full-width characters per line, a top bar showing `PAGE current / total`, a right column with bookmark, table of contents, and progress buttons plus a vertical progress bar, and a bottom bar with this session's and total reading time and pages remaining.
- **Table of contents**: scans chapter headings on open (Chapter X/Section/Volume, Volume One, Prologue, Chapter N, etc.), up to 600 entries.
- **Bookmarks**: up to 8 per book, stored in NVS in ascending page order.
- **Full screen**: press A twice within 350ms in the text, or hold BOOT 800ms (with no overlay open) to toggle. In full screen the text is repaginated at 376px wide and 21 lines, nearly doubling the characters per screen, and a byte anchor resumes the exact position on exit.

![Table of contents overlay](RLCD_CLOCK/tests/reading_panel_preview.png)

The table of contents and bookmarks share one overlay; left/right switches tabs, up/down selects entries, A jumps, and B closes. It is fully usable without a gamepad: in the overlay, a long press on BOOT adds or removes a bookmark. A BOOT single click settles only after the 350ms double-click window passes, so paging is slightly slower than with a gamepad.

Books and fonts live on the TF card; the firmware does not bundle library content:

```
/sdcard/book/*.txt                  body text, encoding auto-detected
/sdcard/book/*.epub                 zip container, plain text extracted in OPF spine order
/sdcard/font/fusion_pixel_12.bin    12px Chinese dot-matrix font
```

When `book/` is empty the firmware writes a built-in classical Chinese sample. Reading progress and total time are stored in NVS keyed by a filename hash, with progress stored as both page number and the byte offset of the page's first line, so switching fonts or full screen still returns you to the same place. A full CJK font is about 640KB and does not fit in the app partition, so it is loaded from the card at runtime; if the file is missing it falls back to the built-in 16px font. See `RLCD_CLOCK/tools/gen_sd_font.py` for how to generate it.

## Music

Entered from the main menu, it plays audio from `/music` on the TF card. Leaving the page does not stop playback; the song keeps playing in the background and the main menu music card shows NOW PLAYING; the player releases audio resources on its own after pausing for more than 5 minutes or when the playlist ends.

![Music playback and lyrics](RLCD_CLOCK/tests/music_preview_lrc.png)

Lyrics come from a same-named `.lrc` file and show **current line + next line**; the current line is highlighted in reverse video (white on black) and advances with playback, with no flicker thanks to partial refresh on the reflective screen. With no lyrics file the lyric area is left blank.

| Context | Action | Effect |
|---|---|---|
| Music | BOOT single / double click | Play-pause / next track |
| Music | KEY single click / gamepad B short press | Return to main menu (playback continues) |
| Music | Gamepad A | Play / pause |
| Music | Gamepad left-right / up-down | Previous-next track / volume |
| Music | Gamepad START / SELECT | Repeat mode / shuffle |
| Music | Gamepad B long press 800ms | Stop playback and release audio resources |

A BOOT single click takes effect only after the 300ms double-click window passes; the second press of a double click skips the track immediately without first triggering play-pause.

## News

Entered from the main menu, data comes from rebang.today with four categories, general / tech / news / finance, each taking today's top 10. First entry loads the TF card cache and auto-syncs once when online; offline it reads the cache back.

![News page](RLCD_CLOCK/tests/news_preview.png)

On the left is the news list (selected row in reverse video, overly long titles shown in full with a scrolling partial-refresh marquee), and on the right is a TOP 10 popularity board. Tap a title to pop up its intro and tap again to close. The first three of TOP 10 show no progress bar. The shopping category is temporarily folded away; its parsing code is kept in the source and can be re-enabled later.

| Context | Action | Effect |
|---|---|---|
| News | Gamepad ◀ / ▶ | Switch category tabs |
| News | Gamepad ▲ / ▼ | Browse up and down |
| News | Gamepad A / BOOT single click | Open intro popup / close |
| News | Gamepad START / BOOT double click | Refresh data |
| News | KEY single / double click | Next item / next category |
| News | KEY long press | Return to main menu |

The cache is written to `/sdcard/news/` on the TF card, with the sync time on the first line. A manual refresh brings Wi-Fi up, and it shuts down automatically after sync according to the idle policy.

## AI Assistant

Open the AI Assistant card from the main menu. It has two views, switched with a gamepad A or a short KEY press.

**The AI status view** shows the current Agent state, a context usage bar, the session title, sync time, and HTTP round-trip latency. Data comes from the PC status service at `GET /status`. The copy in this repo, `tools/agent-status-server/server.py`, is such a service and only reads `~/.workbuddy/workbuddy.db` in read-only mode, without modifying any session data. The device stores the service address in NVS, defaulting to `http://192.168.31.91:8791/status`; when the PC IP changes it can be updated over the LAN without reflashing. While the page is open it syncs every 5 seconds, and a BOOT press triggers an immediate sync.

![AI status view](RLCD_CLOCK/tests/ai_preview_a.png)

**The AI assistant view** only draws conversation content from LAN snapshots. State, context usage, and project names never appear here, they are confined to the AI status view. A MIC status bar sits at the bottom; voice input is not wired up yet.

![AI assistant view](RLCD_CLOCK/tests/ai_preview_detail.png)

| Context | Action | Effect |
|---|---|---|
| AI Assistant | Gamepad A / KEY single click | Switch between the AI status and AI assistant views |
| AI Assistant | BOOT single click | Sync PC status immediately |
| AI Assistant | BOOT double click | Clear the local LAN pairing key to allow re-pairing |
| AI Assistant | Gamepad B / KEY long press | Return to the main menu |

### LAN integration

Entering the AI Assistant page starts a HachimoDock-compatible LAN service. Leaving the page stops it and gives the radio back. It uses TCP port 29461 and supports PROBE, SNAPSHOT, SRP-6a pairing, DEVICE_STATUS, RTC handshake, and the key mailbox. The pairing key is stored locally and can be cleared with a BOOT double click.

- **mode 2** pushes a session snapshot. The device parses `source` / `status` / `speech` and renders conversation bubbles in the AI assistant view. Top-level keys are strictly validated and any extra key is rejected.
- **mode 30** triggers a voice reply. The body is a tag string and the device randomly picks one clip stored on the TF card for that tag. The reply carries `ok` / `err` / `clips`.
- **mode 31** sets the PC status service address and persists it in NVS.
- The mode 6 status reply also carries `rtcErr` / `vclErr` / `vclBusy` / `statusUrl` so failures can be read over the LAN.

### Voice clips

Common replies are synthesized ahead of time and stored under `/sdcard/voice/<tag>/` on the TF card as raw 16 kHz mono S16LE PCM. The firmware never synthesizes speech. There are nine tags, `greet`, `ack`, `wait`, `done`, `fail`, `ask`, `note`, `bye`, and `default`, with random selection within a tag so the same line is not always the same recording. Playback uses the same path as notification chimes, yields background music first, and applies lead silence plus fades. Volume follows the chime setting.

The LAN service is currently only enabled while the AI Assistant page is open. Snapshot pushes and voice triggers stop after leaving the page.

### PC bridge service

`tools/bridge/` contains the PC-side bridge. It combines the local `/status` service, mode 2 snapshot pushes, mode 31 address updates, and mode 30 voice triggers when an Agent reply finishes into one daemon, with a launchd template for auto-start. It only reads the local Agent state and forwards voice tags; there is no local LLM, and audio synthesis happens on the PC via Volcano TTS. See `tools/bridge/README.md` for usage.

## File Service

Once the file service is started from the settings page, a browser on the same local network can manage the TF card directly: upload (with progress and speed), download, rename, delete (folders recursively with contents), and create folders. Wi-Fi stays up while the service is active and power saving resumes after exit; a popup shows the connection address on start. The service has a built-in font converter that rasterizes TTF/OTF files uploaded from the browser glyph by glyph into a device FPX1 font and sends it to `/sdcard/font/`, ready to pick in the reading page.

![Provisioning popup](RLCD_CLOCK/tests/setup_dialog_preview.png)

## Configuration and Networking

First-time setup is done through the device portal: a primary Wi-Fi network and an optional backup, with failover to the backup when the primary is repeatedly unavailable; online weather needs a QWeather key and the account-specific API Host (not needed with Open-Meteo); the city can be set manually and defaults to Chengdu; without Wi-Fi you can enter a local time to start in offline mode. The portal also offers a ROM upload entry.

Networking runs on demand: weather is fetched on the hour and to fill missing data, the daily text separately, NTP at startup and scheduled time checks, and network checks and manual sync only on explicit action. Weather and daily text use local caches, short failures do not wipe existing content, and retries are bounded with backoff to avoid repeated Wi-Fi power cycling. Offline mode, low battery, and provisioning block unsuitable background network tasks. Reminders include hourly and all-day alerts and multiple volume levels; alarm and Pomodoro states are independent with conflict protection for identical trigger times.

## Low-power Design

Built for long-term placement, the design focus is "do as little work as possible while keeping information readable":

- ESP-IDF Dynamic Power Management and FreeRTOS Tickless Idle are enabled, scaling the CPU from 240MHz down to 40MHz when load permits and entering Light Sleep when idle; networking and audio hold performance temporarily with PM locks.
- Per-second pages use partial refresh, and static pages suspend periodic drawing when there are no events.
- Temperature, humidity, battery, and history sampling are scheduled by time of day and charging state; weather, daily text, and NTP are staggered to avoid concentrating memory and Wi-Fi use at startup.
- Audio codec resources are released as soon as playback ends; game audio runs only on the game page at a fixed 32kHz; the Bluetooth gamepad powers off after 5 minutes idle.
- The TF card is accessed only when entering games, reading news, or uploading ROMs; the Wi-Fi icon matches the real radio state so you can see whether high-power networking is still running.
- Low-battery mode switches to a minimal display and blocks high-power operations.

`docs/Power Demo/` is a standalone experiment that verifies the power boundary with the screen kept on, minute-level wakeups, and minimal peripherals; it is not part of the production firmware build.

## Hardware and Software

- Board: [Waveshare ESP32-S3-RLCD-4.2](https://www.waveshare.com/product/esp32-s3-rlcd-4.2.htm)
- MCU: ESP32-S3-WROOM-1-N16R8, 16MB Flash, 8MB PSRAM (Octal 80MHz)
- Display: 4.2-inch 400 × 300 reflective LCD (RLCD), monochrome 1bpp, forming its image from ambient light with no backlight; the picture is maintained by continuous refreshing and disappears on power loss (unlike e-paper, which retains its image)
- Storage: onboard TF card slot (SDMMC 1-bit); NVS for configuration and state, and a separate resource partition for updatable assets
- Peripherals: RTC, temperature and humidity sensor, battery ADC, two physical buttons; ES8311 codec + amplifier + speaker + microphone
- Network: Wi-Fi (provisioning, weather, file service, ROM upload) and BLE (NimBLE Central/Observer, up to 1 connection)
- Framework: ESP-IDF `v5.5.3`; GUI: LVGL `v8.4.0`; audio codec: `esp_audio_codec` `v2.4.1`

## Source Layout

```
RLCD_CLOCK/
├─ main/
│  ├─ ui/          main menu, weather clock, Pomodoro, games, reading, music, news, settings pages
│  ├─ news/        news fetch, parse, TF card cache, and background sync (news_store)
│  ├─ game/        Game Boy emulator: core/adaptation, rendering, ROM saves, audio, gamepad HID/BLE, lifecycle
│  ├─ book/        TXT / EPUB parsing and pagination
│  ├─ music/       player and lyrics
│  ├─ network/     provisioning, weather, file service, ROM upload, HTTP client
│  ├─ audio/       audio gate, alert sounds, codec management
│  ├─ input/       physical buttons and gamepad input, global navigation
│  ├─ core/        task orchestration, metadata, runtime health
│  └─ assets/      dot-matrix fonts and icons
├─ components/     board support, display driver, audio, minigb_apu, and other third-party components
├─ simulator/      SDL page preview generator
├─ tests/          host unit tests and offline UI previews (source of the images in this document)
└─ tools/          font / icon generation, dependency direction guard
```

`main/game/engine_api.h` is the only facade the engine layer exposes upward, checked at build time by `tools/check_deps.py`; the UI and input layers must not include `game/` sub-headers directly. Images are rendered offline by same-named scripts under `tests/` using the same fonts and icon dot matrices as the firmware, keeping the document consistent with the display.

## Build and Flash

```bash
cd RLCD_CLOCK
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/cu.usbmodem21101 flash monitor
```

The first build pulls dependencies (LVGL, esp_audio_codec, etc.) per `dependencies.lock` into `RLCD_CLOCK/managed_components/` via the ESP-IDF component manager; that directory is not checked in and needs network access.

Firmware is released on GitHub Release with four artifacts per version, flashed at their own offsets:

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem21101 -b 460800 \
  --before default_reset --after hard_reset write_flash \
  --flash_mode dio --flash_size 16MB --flash_freq 80m \
  0x0 bootloader.bin \
  0x8000 partition-table.bin \
  0xf000 ota_data_initial.bin \
  0x20000 weather_clock.bin
```

Existing devices only need the app at `0x20000` flashed to upgrade. This branch offers no OTA. The app partition is 12MiB; the v1.9 firmware is about 6.20MiB, leaving about 5.80MiB (48%).

## Known Issues

- Game volume can only be adjusted outside the game and takes effect the next time the game starts.
- Game saves are written only on pause and exit; cutting power without pausing loses progress.
- ROM uploads are capped at 1300 KiB per file; copy larger ROMs directly to the TF card.
- EPUB plain text is capped at 4MB and truncated beyond that; opening a large book has 3 to 4 seconds of unresponsiveness.
- The AI assistant page only enables the LAN service while it is open. Voice triggers and snapshot pushes stop after leaving the page.

## Open-source Origin and Licenses

The Game Boy emulator uses the following third-party projects, all under the MIT License with license text kept alongside the source:

- [`Peanut-GB`](https://github.com/deltabeard/Peanut-GB) (`main/game/peanut_gb.h`), Copyright (c) 2018-2023 Mahyar Koshkouei
- [`minigb_apu`](https://github.com/deltabeard/minigb_apu) (`components/minigb_apu/`), Copyright (c) 2019 Mahyar Koshkouei, Copyright (c) 2017 Alex Baines, based on [MiniGBS](https://github.com/baines/MiniGBS)

The upstream Xiaozhi AI page was ported from [`78/xiaozhi-esp32`](https://github.com/78/xiaozhi-esp32); this branch has removed its page and source, while the MIT copyright notice and disclaimer remain in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

## Contributing and Security

Read the [contributing guide](CONTRIBUTING.md) and [security policy](SECURITY.md) before opening an issue or pull request. Do not publish Wi-Fi passwords, QWeather API keys, API Hosts, tokens, NVS images, device private keys, absolute local paths, or private service endpoints in issues, logs, screenshots, or commits.

## Usage Restrictions

This project is for personal study, research, evaluation, and other non-commercial use only. **Commercial use is strictly prohibited.** Without prior written permission from the project owner, no part of the original work owned by the maintainers may be used in commercial products, paid services, bulk sales, resale, or for-profit distribution. Third-party components remain governed by their own licenses; see [`LICENSE`](LICENSE).
