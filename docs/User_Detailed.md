# ReflectDesk Detailed User Guide

Always-on desk terminal · ReflectDesk

[Quick guide](User.md) · [简体中文](User_Detailed_zh.md)

Applies to firmware v1.9 and nearby versions. The device UI is primarily in Simplified Chinese; translated versions of this manual do not mean that the firmware provides a language selector. Before upgrading, also read the release notes for the corresponding version.

This branch grew out of upstream WeatherClock. The Xiaozhi AI runtime has been removed, and the interface has been changed to a card-style main menu plus multiple work pages. The display is a **reflective LCD (RLCD)**: it uses ambient light to form an image and needs no backlight, and the image is maintained by continuous low-power refresh. It **disappears at power-off** — it is not e-ink/e-paper and has no power-off image retention. This branch provides no OTA online update.

## 1. First use

1. Power the device and wait for startup to complete. On first use or after a factory reset, the device enters setup mode.
2. Connect your phone or computer to the hotspot shown on the screen. Its name starts with `WeatherClock-` (historical naming), and the password is the one displayed on the device screen.
3. Wait for the setup page to open automatically; if it does not appear, enter `http://192.168.4.1/` in your browser. If your phone reports no internet, choose to keep the connection and temporarily disable automatic switching to mobile data.
4. For online use, enter the primary Wi-Fi and password. Choose one weather provider: QWeather requires an API Key and your account-specific API Host; for Open-Meteo, turn on the corresponding switch and neither field is needed. The backup Wi-Fi and weather city are optional.
5. Save and wait for the validation result. On success, the device exits setup and opens the main menu. On failure, make the corrections indicated on the page rather than repeatedly performing a factory reset.

**API Host** is the account-specific domain assigned in your QWeather console. Copy the domain itself; do not enter an API path, the API Key, or a public domain. If weather validation fails, check the Host, Key, service permissions, and network together. Having saved Wi-Fi credentials does not mean the weather service is fully configured: new users need to prepare their own weather credentials and must not use keys published by others.

If you only want offline use, leave Wi-Fi blank and enter a valid local date and time; no weather credentials are needed. During online setup, the offline date/time fields may be left empty. The setup page also provides a ROM upload entry.

## 2. Buttons and status bar

On startup you see the card-style main menu: 8 cards in two rows and four columns. The selected card has a bold double-line inner border. The two physical buttons distinguish single-click, double-click, and long-press by duration.

| Context | Action | Effect |
|---|---|---|
| Main menu | BOOT single-click / double-click | Move one card right / open the gamepad binding page |
| Main menu | KEY single-click / long-press | Move one card left / enter the currently selected module |
| Any page | BOOT + KEY pressed together | Return to the main menu |

- A single-click is only resolved after the double-click window has passed; a long-press is used to enter a module. In the past, the main menu had a conflict between KEY double-click-to-enter and single-click-move-left; this was resolved by using long-press to enter modules.
- On the Weather Clock page, a short BOOT press switches between the two subpages, "Time & Calendar" and "Weather Forecast"; a short KEY press returns to the main menu. Neither switches to another work page.
- Each work page also has its own button semantics; see the corresponding section below, or first check the quick-reference table in the [Quick guide](User.md).
- When a notification sound is ringing, press either button first to stop the sound.

Status bar icons:

- The battery icon shows estimated charge; blinking is a software-inferred charging state, not a USB-connection indicator. Continuous USB connection does not mean the battery is always charging.
- The Wi-Fi icon means the radio is on; it does not guarantee an internet connection.
- The Bluetooth icon means the gamepad service is running; it is automatically turned off after 5 minutes offline to save power.
- Below the Weather Clock card, the weekday for the day is shown; on a solar term, the term name is appended, for example "Wed · Spring Equinox". It updates automatically at midnight and uses only a partial refresh.
- The top bar shows the time, temperature, humidity, and battery level on one line. Pages refresh partially as data changes, but a page switch or a larger content change may still cause a full-screen update.

## 3. Eight main-menu cards

| Card | Main content |
|---|---|
| Weather Clock | Large seven-segment time, calendar, and online weather; always-available fallback page |
| Pomodoro | 25 / 5 / 15 rhythm; today's statistics survive power-off |
| Game | Game Boy emulator, Bluetooth gamepad, battery-backed saves |
| Reading | Plain-text TXT / EPUB, TOC, bookmarks, fullscreen |
| Music | Play / pause / next track, line-by-line highlighted lyrics |
| News | Four categories of today's hot list, marquee titles + intro popups |
| File Service | Manage the TF card from a browser |
| Settings | Page toggles, ordering, setup, sound, system |

The AI Assistant page shows the Agent state, context usage, session title, and sync latency from the PC, refreshing every 5 seconds while open. Gamepad A or a short KEY press switches to the LAN detail view, a BOOT press syncs immediately, and a BOOT double press clears the LAN pairing key. The LAN service is only enabled while this page is open. The Game and Settings pages can only be entered from the main menu; when switching pages left/right elsewhere, the Game page is skipped automatically so you cannot enter it by accident.

## 4. Bluetooth gamepad (global)

Except on the running-game page, the gamepad works on every page.

| Button | Effect |
|---|---|
| LB + RB together | Return to the main menu (highest priority; active on all non-running-game pages) |
| Short Up / Down, Left / Right | Move through a menu or shift focus |
| Long Left / Right | Switch work pages (Right = next page, Left = previous page) |
| A / B | Confirm / Back |

The gamepad service stays resident on all pages and does not disconnect when switching pages; it is automatically turned off after 5 minutes offline to save power. Double-clicking BOOT on the main menu brings Bluetooth back up for easy reconnection at any time. The device runs NimBLE Central with a built-in HID 1.11 report descriptor parser. The Hat (D-pad) direction is self-calibrated at runtime to work around inconsistent vendor descriptors, and the binding page requires pressing the same button three times in a row to prevent cross-key binding.

## 5. Weather Clock

The always-available fallback page, split into two subpages.

- **Time & Calendar**: large DSEG7 seven-segment hours, minutes, and seconds; a month/date card; weekday and lunar date; an analog dial; and the current month's calendar. The second hand and the large seconds digits use a partial refresh once per second.
- **Weather Forecast**: current conditions and "feels like", high and low temperatures, wind and UV, 24-hour hourly and five-day forecasts, from the online cache; placeholders are shown when not connected.

The weather source can be QWeather or Open-Meteo; the two are never automatically mixed. When no QWeather Key is configured, Open-Meteo is used and shows US AQI, not China AQI. The city can be set manually and defaults to Chengdu, Sichuan; if left blank, IP-based location is used (which may be inaccurate). Weather is fetched on the hour and to fill missing data, daily text is fetched separately, and a brief failure does not clear the existing cache. Weather temperatures come from the server and are not measured at the same location as the device's local temperature and humidity.

## 6. Pomodoro

The classic 25 / 5 / 15-minute rhythm: one round consists of four consecutive focus sessions. The countdown uses a partial refresh once per second, and the screen updates only when the digits change. When time is up it automatically moves to the next phase and starts counting; SESSION records which session you are on.

Today's Pomodoro count, cumulative focus time, and interruption count are written to NVS and survive power-off; the daily count resets at midnight. Double-click reset returns to 25:00 of focus session 1 and enters idle, but does not clear the statistics. The Pomodoro card on the main menu shows the current mode's duration and the number of blocks completed today in real time.

| Action | Effect |
|---|---|
| BOOT single-click / gamepad A | Start / pause |
| KEY double-click / gamepad A double-click | Reset |
| BOOT double-click / gamepad D-pad | Switch MODE |
| KEY single-click / gamepad B / LB+RB | Return to the main menu |

## 7. Game

The Game Boy emulator uses the Peanut-GB core with minigb_apu for sound, and supports Bluetooth gamepads, battery-backed saves, and four-level grayscale.

### Adding ROMs

Put ROMs in `rom/gb` at the root of the TF card (on the device this is `/sdcard/rom/gb`; the directory is created automatically the first time you open the Game page). The card must be FAT32, with at most 64 ROMs of up to 4MB each; filenames support Chinese characters (UTF-8). If you would rather not remove the card, open the setup page and upload from a browser on the same LAN. The endpoints are `/roms/list`, `/roms/upload?name=xxx.gb`, and `/roms/delete?name=xxx.gb`, with a 1300 KiB per-upload limit; copy larger ROMs directly to the card. If no card is inserted, the device prompts you to insert a TF card.

### Controls

| Context | Action | Effect |
|---|---|---|
| ROM list | Short BOOT / gamepad Up or Down | Move focus among the four ROM rows and the volume bar |
| ROM list | Short KEY / gamepad A, B | Start the game / adjust volume |
| ROM list | gamepad Left / Right | Decrease / increase volume by one step |
| In game | gamepad buttons | A / B / D-pad / START / SELECT map directly |
| In game | BOOT + KEY held together for 600 ms / 1.5 s | Pause / exit |
| In game | LB + RB | Return to the main menu |

The 160×144 image is scaled 2× to 320×288 and centered, with 40 px on each side drawn as Game Boy body sidebars showing battery level, time, date, gamepad status, and volume. Four-level grayscale is produced by 4×4 Bayer spatial dithering; the dither pattern is used by default rather than frame-by-frame flicker (a reflective LCD refreshes slowly, so temporal dithering becomes harsh flicker and amplifies ghosting).

### Saves, volume, and known behavior

- **Saves**: cartridge RAM is written to disk as `<rom>.sav`. It is marked dirty only when a value actually changes, written on pause and exit, and read back at startup. Cutting power without pausing loses progress since the last write — this is inherent to battery-backed saves.
- **Volume**: a volume bar at the bottom of the list page, with mute plus 5 steps (20/40/60/80/100), defaulting to 80% and stored in NVS. Volume can only be adjusted outside the game and takes effect the next time a game is launched.
- Starting a game while music is playing still works: entering a game makes the music release its audio resources and aborts any background news sync, freeing memory and CPU for the emulator.

## 8. Reading

The library and the text share a single 400x300 canvas, writing pixels directly to the full screen with precise partial refreshes. TXT encoding is auto-detected: UTF-8 / UTF-16 (BOM) / GB2312-GBK. EPUB files are unpacked and the XHTML body text is extracted in OPF spine order, stripping tags, scripts, styles, and images to keep only text, with entities decoded. Plain text is capped at 4MB per book and truncated beyond that; unpacking a long novel of two or three million characters takes about 3 to 4 seconds, during which the UI may be unresponsive.

- **Library**: 6 books per screen (2 columns × 3 rows), sorted by most recently read, with the book you just read first.
- **Text**: about 26 full-width characters per line. The top bar shows `PAGE current / total`; the right column has three buttons — bookmark, TOC, and progress — plus a vertical progress bar; the bottom bar shows the current and cumulative reading time and the number of pages remaining.
- **TOC**: when opened it scans for chapter headings (Chapter/Section/Volume N, "Volume One", "Prologue", "Chapter N", and similar), up to 600 entries.
- **Bookmarks**: up to 8 per book, stored in NVS in ascending page order.
- **Fullscreen**: in the text view, press A twice within 350 ms, or hold BOOT for 800 ms (with no popup open), to toggle. In fullscreen the text is repaginated to 376 px wide and 21 lines, showing nearly twice as many characters per screen; on exit, a byte anchor returns you to the same place.

The TOC and bookmarks share one popup: switch tabs with Left/Right, select entries with Up/Down, jump with A, and close with B. Everything can also be done without a gamepad; in the popup, long-press BOOT to add or remove a bookmark. A BOOT single-click only executes after the 350 ms double-click window passes, so page turns are slightly slower than with a gamepad.

Both data and fonts live on the TF card; the firmware does not bundle any library content:

```
/sdcard/book/*.txt                  Text, encoding auto-detected
/sdcard/book/*.epub                 ZIP container, plain text extracted in OPF spine order
/sdcard/font/fusion_pixel_12.bin    12px Chinese bitmap font (fixed UI font)
```

When `book/` is empty, the firmware writes a built-in sample of classical Chinese text. Reading progress and cumulative time are stored in NVS keyed by a hash of the filename; progress stores both the page number and the byte offset of the page's first line, so you can return to the same place after changing fonts or toggling fullscreen. The full CJK font is about 640KB and does not fit in the app partition, so it is loaded from the card at runtime; if the file is missing, the built-in font is used as a fallback. File Service can convert TTF/OTF files uploaded from a browser into a device font, ready to select on the Reading page.

## 9. Music

Enter from the main menu to play audio from the `/music` directory on the TF card. Leaving the page does not stop playback — the song keeps playing in the background and the Music card on the main menu shows NOW PLAYING. The player releases its audio resources on its own after being paused for more than 5 minutes or when the playlist finishes.

Lyrics are read from the `.lrc` file with the same name. Two lines are shown — the current line and the next line — with the current line highlighted/inverted (white on black). They change with playback progress and use a partial refresh on the reflective LCD, so there is no flicker. If there is no lyrics file, the lyrics area is left blank.

| Context | Action | Effect |
|---|---|---|
| Music | BOOT single-click / double-click | Play/pause / next track |
| Music | KEY single-click / short gamepad B | Return to the main menu (playback continues) |
| Music | gamepad A | Play / pause |
| Music | gamepad Left / Right, Up / Down | Previous/next track / volume |
| Music | gamepad START / SELECT | Repeat mode / shuffle |
| Music | gamepad B long-press for 800 ms | Stop playback and release audio resources |

A BOOT single-click only takes effect after the double-click window (300 ms) has passed; the second press of a double-click skips the track immediately, without first triggering play/pause by mistake.

## 10. News

Enter from the main menu. Data comes from rebang.today, taking today's top 10 in each of four categories: All / Tech / News / Finance. The first time you open the page it loads the TF card cache and automatically syncs once if online; when offline it reads the cache back.

On the left is the news list, with the selected row highlighted/inverted; if a title is too long, a marquee partial refresh displays it in full. On the right is the TOP 10 heat list, with no progress bar on the top three. Tap a title to open a popup with the intro, and tap again to close. The shopping tab is temporarily disabled in this version; its parser code is kept in the source and can be re-enabled later.

| Context | Action | Effect |
|---|---|---|
| News | gamepad ◀ / ▶ | Switch category tabs |
| News | gamepad ▲ / ▼ | Browse up / down |
| News | gamepad A / BOOT single-click | Open the intro popup / close it |
| News | gamepad START / BOOT double-click | Refresh data |
| News | KEY single-click / double-click | Next item / next category |
| News | KEY long-press | Return to the main menu |

The cache is written to `/sdcard/news/` on the TF card, with the sync time on the first line, and is read back offline. A manual refresh brings up Wi-Fi, which is automatically turned off after sync according to the idle policy. The News card on the main menu shows the real sync status (syncing / updated at HH:MM / not synced).

## 11. City, offline mode, and weather source

Two Wi-Fi profiles, primary and backup, can be saved; the backup may be left empty. After repeated connection failures, the preferred profile falls back to the other, and the one that connects successfully becomes the new preferred profile. If neither works, retries are delayed with a backoff policy rather than continuously reconnecting quickly. Enter setup to change credentials.

If the city is left blank, automatic location is used; IP-based location may be inaccurate. You can specify a city through the setup page, and the city must be resolvable by the weather service. For duplicate city names, add region information and check the final display. IP location is cached in memory for up to 6 hours while the current Wi-Fi slot, SSID, and local IP remain unchanged; switching networks or changing the configuration triggers a fresh lookup. If the result is still inaccurate, set a manual city.

In offline mode, leave Wi-Fi blank and enter a valid local date and time; no weather credentials are needed. Offline mode stops ordinary networking and the weather page shows placeholders. When turning offline mode off, a complete saved online configuration is restored directly; if the configuration is incomplete, a second confirmation is required to enter setup. Offline mode does not mean all caches are erased.

The setup page offers a Use Open-Meteo switch, off by default. When off, QWeather is used and the existing Key/Host are required. When on, those two fields are not needed; saved QWeather credentials are not deleted and there is no automatic switch back. With the switch on, the QWeather Key/Host fields remain visible but are disabled; turn the switch off to edit them again. Network diagnostics use the current weather source. About shows the last successful sync time for the current source; after switching sources, wait for the first successful sync.

Open-Meteo uses model-based weather and explicitly labels air quality as US AQI, not China AQI. It does not provide weather alerts for this project, and the UI says so. The public API is for non-commercial use, requires network reachability, and does not guarantee freedom from timeouts. Data from [Open-Meteo](https://open-meteo.com/) / [CAMS](https://atmosphere.copernicus.eu/); city lookup uses [GeoNames](https://www.geonames.org/).

## 12. Settings menu

Settings are grouped into three categories — Network, Sound, and System — with additional entries for File Service, Bluetooth gamepad, offline mode, network diagnostics, and About.

- **Network**: enter setup, sync time, sync weather, weather city. The weather page uses the same weather cache.
- **Sound**: select the notification sound, adjust volume, and enable hourly or all-day reminders. Audio resources are managed centrally by the player and are released according to protection rules when a game or notification sound needs them.
- **System**: page toggles, page order, offline mode, factory reset, and About. Page order lists only enabled pages, with the first entry as the home page. The Game and Settings pages can only be entered from the main menu and do not participate in left/right page switching.
- **File Service**: once started, manage the TF card from a browser on the LAN.
- **Bluetooth gamepad**: open the gamepad binding page and press the same button three times in a row to complete binding, preventing cross-key binding.
- **Network diagnostics** and **About**: view network status and firmware, version, and weather-source information.

Settings exit after about 30 seconds of inactivity. Factory reset requires a second confirmation and clears Wi-Fi, weather Key/Host, the manual city, offline mode, sound and page settings, the one-shot alarm, and notification-sound settings. A full-chip erase and a factory reset are not the same operation. Factory reset does not affect ROMs, books, music, news cache, or fonts on the TF card.

## 13. File Service

After starting File Service from the Settings page, manage the TF card directly from a browser on the same LAN: upload (with progress and speed), download, rename, delete (folders recursively with their contents), and create folders. Wi-Fi stays on while the service is running and power saving resumes after you exit; a popup shows the connection address at startup. Both phones and computers can access it as long as they are on the same network.

The service has built-in font conversion: TTF/OTF files uploaded from the browser are rasterized character by character into a device FPX1 font and delivered to `/sdcard/font/`, ready to select on the Reading page. Conversion runs locally in the browser and does not use device compute. A given serial port or card is used by only one tool at a time to avoid interference.

## 14. Updates and flashing

**This branch provides no OTA online update**, and there is no "check for updates" entry in Settings. To update, download the firmware from [GitHub Release](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases) and flash it manually. Each release provides four artifacts to be written at their respective offsets:

| File | Flash offset | Description |
|---|---|---|
| bootloader.bin | `0x0` | |
| partition-table.bin | `0x8000` | Partition table |
| ota_data_initial.bin | `0xf000` | Boot marker |
| weather_clock.bin | `0x20000` | Application |

- To upgrade an existing device, only the app at `0x20000` needs flashing; the other three generally stay unchanged.
- **Do not flash the app bin at `0x0`**.
- When migrating from the old partition layout used in v1.6 and earlier, all four files must be reflashed in full at the offsets above. Existing custom gallery resources on the device may no longer match and need to be re-uploaded. If the partition table is already correct and you want to preserve NVS, flash only the app and do not perform a full-chip erase.
- Do not cut power during writing. If it fails, record the version and error log before deciding to retry, so you avoid repeatedly clearing NVS.
- The partition table has changed: the app partition is expanded to 12MB and redundant OTA slots have been removed. See `RLCD_CLOCK/partitions.csv` in the repository for details.

## 15. Battery, low battery, and troubleshooting

When not charging, battery level and temperature/humidity are normally sampled about once per minute during the day and every two minutes at night. There is no independent charging-status signal, and continuous USB connection does not mean the battery is always charging. The percentage, blinking, and full-charge time are all software estimates, not a precision fuel gauge. At very low charge the device enters a minimal mode, pausing nonessential networking and audio; when charge recovers it returns to the page it was on before low-power mode, or to the home page if that page is unavailable.

| Symptom | Suggestion |
|---|---|
| Hotspot connected but no setup page | Keep the hotspot connection, visit `http://192.168.4.1/` manually, and temporarily disable mobile-data switching |
| Weather waiting for data or showing placeholders | Check Key / Host / permissions / city and network; if using Open-Meteo, check the switch; wait for the backoff retry |
| Page still shows old weather | Check whether the last sync succeeded; cached data is not a live measurement |
| News shows "not synced" or no data | Open the News page to trigger a sync, or press START / double-click BOOT to refresh; a manual refresh brings up Wi-Fi |
| Game won't start or only the sidebars show | Check that the ROM is in `rom/gb`, that the card is FAT32, and that the file is under 4MB; exit Music first and try again |
| A book won't open in Reading | Check that the file is in `book/` and under 4MB; EPUB extracts plain text only |
| Celsius/degree or image anomalies | Verify firmware and resource versions; take a screenshot and note the current page |
| Frozen display | Record the time, page, and last action; save any logs first, as a USB connection may cause a reset and lose the scene |
| A faint image briefly remains after shutdown | The reflective LCD image disappears at power-off; a faint trace at the moment of power-off is brief panel image retention, not the image being saved |

The onboard temperature and humidity readings may be affected by charging and nearby heat sources. Keep the device ventilated and do not place it in damp or overheated locations. Do not rely on this device's alarms, weather, or measurements as the sole basis for safety-critical decisions. Time and day/night sampling rules follow the firmware's fixed UTC+8; there is currently no timezone setting. Nighttime slow sampling runs from 22:00 to 05:59 the next day. Lunar dates and holidays use the firmware's built-in calendar data.

Before submitting an issue, hide passwords, API credentials, tokens, location, and private addresses. The repository's original files are authoritative for licensing, third-party notices, contributions, and security policy. The display is a reflective LCD (RLCD) that uses ambient light to form an image; in dim conditions you need an external light source to see it clearly.
