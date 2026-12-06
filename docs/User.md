# ReflectDesk Quick Guide

[Detailed guide](User_Detailed.md) · [简体中文](User_zh.md)

ReflectDesk runs on an ESP32-S3 with a 4.2-inch reflective LCD (RLCD): an always-on, all-in-one desk terminal built to stay on your desk. The screen forms images by reflecting ambient light and needs no backlight, so it is suited to continuous display; the image is maintained by low-power refresh and disappears at power-off (unlike e-paper, it does not retain an image without power). The current firmware is **v1.9**, fitting a weather clock, Pomodoro timer, games, reading, music, news, and an AI assistant onto a single 400×300 monochrome display.

This branch has no OTA online update. For a version update, flash the firmware from the [Release](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases) page.

## Set up Wi-Fi first

1. After powering on, join the hotspot shown on the display. Its name starts with `WeatherClock-`, and the password is as shown on the screen.
2. Open the portal that pops up automatically; if it does not appear, visit `http://192.168.4.1/`. If your phone reports no internet, choose to stay connected.
3. Enter your primary Wi-Fi network and password. A backup Wi-Fi is optional; the device switches to it automatically when the primary network is unavailable for a sustained period.
4. Choose one of two weather sources: with QWeather, enter the API Key and your account-specific API Host; with Open-Meteo, just turn on the corresponding switch and leave those two fields blank. The city can be set manually; the default is Chengdu.
5. Tap Save and wait for validation. If it fails, make the corrections prompted; on success, the device enters the main menu. The setup portal also provides a ROM upload option.

For offline-only use, leave Wi-Fi blank and just fill in the date and time; the weather will show a placeholder. The API Host is the dedicated domain shown in the QWeather console, not the API Key, and should not include an API path. Open-Meteo uses the public API, shows US AQI rather than China AQI, and is for non-commercial use only.

## The two physical buttons

On startup you get a card-style main menu, two rows by four columns. The selected card has a bold double-line inner border. The two physical buttons distinguish a short press from a long press by duration.

| Scenario | Action | Effect |
|---|---|---|
| Main menu | BOOT short press / double press | Move right one card / open the gamepad binding page |
| Main menu | KEY short press / long press | Move left one card / enter the currently selected module |
| Any page | BOOT + KEY together | Back to the main menu |

> A short press is only settled after the double-press window has passed; a long press is used to enter a module. The Game page and Settings page can only be entered from the main menu; when switching pages left or right on other pages, they are skipped automatically.

The Bluetooth gamepad works on every page except the running-game page. Press LB + RB together to return to the main menu, use the D-pad to move through menus, long-press left or right to switch work pages, A to confirm, and B to go back. The gamepad powers off automatically after 5 minutes offline to save power; double-press BOOT on the main menu to wake it again.

## The eight main-menu cards

| Card | Purpose |
|---|---|
| Weather Clock | Large seven-segment time, calendar, and online weather; always-available fallback page |
| Pomodoro | 25 / 5 / 15 rhythm; today's stats survive power-off |
| Game | Game Boy emulator, Bluetooth gamepad, battery-backed saves |
| Reading | Plain-text TXT / EPUB, table of contents, bookmarks, full screen |
| Music | Play / pause / next track, line-by-line highlighted lyrics |
| News | Today's four trending categories, marquee titles + intro popup |
| File Service | Manage the TF card from a browser |
| Settings | Page toggles, ordering, Wi-Fi setup, sound, system |

The AI Assistant page shows the current Agent state, context usage, and session title from the PC. It syncs every 5 seconds while open. Gamepad A or a short KEY press switches between the PC status view and the LAN detail view; a BOOT press syncs immediately, and a BOOT double press clears the LAN pairing key. The LAN service is only enabled while this page is open.

## Weather Clock

The always-available fallback page has two sub-pages, "Time & Calendar" and "Weather Forecast". Short-press BOOT to switch between them, short-press KEY to return to the main menu; either can also be done with gamepad B or LB + RB. Weather updates on the hour and shows a placeholder when offline. The weather source is either QWeather or Open-Meteo; the two are never mixed automatically.

## Pomodoro

The classic 25 / 5 / 15-minute rhythm. The countdown uses partial refresh by the second and only updates the screen when the number changes. When time is up, it automatically moves to the next phase and starts counting. Today's pomodoro count, total focus time, and interruption count survive power-off; the daily counts reset when the day changes.

| Action | Effect |
|---|---|
| BOOT short press / gamepad A | Start / pause |
| KEY double press / gamepad A double press | Reset back to focus session 1 |
| BOOT double press / gamepad D-pad | Switch MODE |
| KEY short press / gamepad B / LB + RB | Back to the main menu |

## Game

Game Boy emulator. Place ROMs in the `rom/gb` folder at the root of the TF card (on the device, `/sdcard/rom/gb`; the folder is created automatically the first time you enter the Game page). The card must be FAT32, with a maximum of 64 ROMs, each up to 4MB, and file names may contain Chinese characters. Without a card inserted, you are prompted to insert a TF card. If you prefer not to remove the card, you can upload ROMs from a browser via the setup portal.

| Scenario | Action | Effect |
|---|---|---|
| ROM list | BOOT short press / gamepad up or down | Move focus between the ROM list and the volume bar |
| ROM list | KEY short press / gamepad A or B | Start game / adjust volume |
| In game | Gamepad buttons | A/B/D-pad/START/SELECT map directly |
| In game | BOOT + KEY held together for 600ms / 1.5s | Pause / exit |
| In game | LB + RB | Back to the main menu |

The 160×144 picture is scaled 2× and centered, with Game Boy body-style side bars on the left and right showing battery level, time, date, gamepad status, and volume. Four levels of gray are produced with 4×4 Bayer spatial dithering; by default it is a dither pattern, not frame-by-frame flicker. Saves go to `<rom_name>.sav` and are written only on pause and exit; powering off without pausing loses progress since the last save. Volume can only be adjusted outside the game and takes effect the next time you launch it.

## Reading

Supports plain-text TXT and EPUB. TXT is auto-detected as UTF-8 / UTF-16 (BOM) / GB2312-GBK; for EPUB, text is extracted following the OPF spine, stripping tags, scripts, styles, and images to keep only text. The library shows 6 books per screen, sorted by most recently read. Body text is about 26 full-width characters per line; on the right are the bookmark, table-of-contents, and progress buttons plus a vertical progress bar.

- The table of contents and bookmarks share one overlay; switch tabs left/right, select entries up/down, A to jump, B to close; in the overlay, long-press BOOT to add or remove a bookmark.
- Toggle full screen by pressing A twice within 350ms in the body text, or by holding BOOT for 800ms; exiting resumes where you left off.
- Usable throughout without a gamepad; a BOOT short press only executes after the 350ms double-press window has passed, so page turns are slightly slower than with a gamepad.

Data and fonts live on the TF card; the firmware does not bundle any library content.

```
/sdcard/book/*.txt                   Body text, encoding auto-detected
/sdcard/book/*.epub                  zip container, plain text extracted via OPF spine
/sdcard/font/fusion_pixel_12.bin     12px Chinese dot-matrix font
```

Reading progress and total reading time are stored in NVS keyed by a hash of the file name; progress stores both the page number and the byte offset of the page's first line, so you can resume after changing fonts or switching full screen. The plain-text limit per book is 4MB; opening a large book causes 3 to 4 seconds of unresponsiveness.

## Music

Entered from the main menu; plays audio from the `/music` folder on the TF card. Leaving the page does not stop playback—the track keeps playing in the background and the main-menu Music card shows NOW PLAYING; the player releases audio resources on its own after more than 5 minutes paused or when the playlist finishes.

Lyrics come from a `.lrc` file with the same name, showing **current line + next line**: the current line is highlighted in white on black, changing with playback, and the reflective display uses partial refresh so there is no flicker; when there is no lyrics file, the lyrics area is left blank.

| Scenario | Action | Effect |
|---|---|---|
| Music | BOOT short press / double press | Play-pause / next track |
| Music | KEY short press / gamepad B short press | Back to the main menu (playback continues) |
| Music | Gamepad A | Play / pause |
| Music | Gamepad left/right / up/down | Previous/next track / volume |
| Music | Gamepad START / SELECT | Repeat mode / shuffle |
| Music | Gamepad B held 800ms | Stop playback and release audio resources |

A BOOT short press only takes effect after the 300ms double-press window has passed; the second press of a double press switches tracks immediately, without first triggering play/pause by mistake.

## News

Entered from the main menu; data comes from rebang.today, with the top 10 of the day in each of four categories: All, Tech, News, and Finance. On first entry, the page loads the TF-card cache and automatically syncs once when online; offline it falls back to the cache.

On the left is the news list (selected row inverted, and overlong titles use a marquee with partial refresh to show the full text); on the right is the TOP 10 popularity ranking. Tap a title to open the intro popup, then tap again to close. The top three in TOP 10 have no progress bar. The shopping tab has been temporarily hidden and may be restored later.

| Scenario | Action | Effect |
|---|---|---|
| News | Gamepad ◀ / ▶ | Switch category tabs |
| News | Gamepad ▲ / ▼ | Scroll up/down |
| News | Gamepad A / BOOT short press | Open the intro popup / close it |
| News | Gamepad START / BOOT double press | Refresh data |
| News | KEY short press / double press | Next item / next category |
| News | KEY long press | Back to the main menu |

The cache is written to `/sdcard/news/` on the TF card, with the sync time on the first line. A manual refresh wakes Wi-Fi and turns it off automatically after syncing according to the idle policy. The main-menu News card shows the real sync status.

## File Service

After starting the file service in Settings, use a browser on the same LAN to manage the TF card directly: upload (with progress and speed), download, rename, delete (recursively removing a folder and its contents), and create folders. Wi-Fi stays on while the service is running and returns to power-saving behavior after you exit; on startup, a popup shows the connection address. The service has a built-in font converter that rasterizes TTF/OTF files uploaded from the browser character by character into a device font and delivers it to `/sdcard/font/`, ready to select in the Reading page.

## Updates and troubleshooting

Version updates do not go through OTA. Download the firmware from the [Release](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases) page and flash the four files at their respective offsets (bootloader, partition table, ota_data_initial, and app); to upgrade an existing device, you only need to flash the app at `0x20000`. Never flash the app bin to `0x0`. See the [detailed guide](User_Detailed.md) for step-by-step instructions.

- Weather not updating: first check the Key, Host, network, and service permissions; a stale cache does not mean a successful sync.
- The Wi-Fi icon indicates the radio is on, not that you are online. Battery and charging icons are estimates; a connected USB cable does not necessarily mean it charges all the time.
- In offline mode the weather shows a placeholder; to go back online, complete Wi-Fi setup in Settings.
- The display is a reflective LCD (RLCD): it forms images using ambient light, needs no backlight, and maintains the image through continuous refresh—it disappears at power-off. It is not e-paper or an ink screen; in the dark it needs an external light source to be legible.
- The gamepad powers off after 5 minutes offline; double-press BOOT on the main menu to wake it again.

## Safety and privacy note

Do not share logs, screenshots, or quick-configuration links that contain Wi-Fi passwords, API Keys, API Hosts, or private addresses. For more operations and troubleshooting, see the [detailed guide](User_Detailed.md).

Both the setup portal and the file service support switching between the two weather sources. Once Open-Meteo is enabled, the QWeather Key/Host fields remain visible but are disabled; turn the switch off to edit them again. After switching sources, wait for the first successful sync before About shows that source's most recent successful sync time. Data comes from [Open-Meteo](https://open-meteo.com/), [CAMS](https://atmosphere.copernicus.eu/); city lookup uses [GeoNames](https://www.geonames.org/).
