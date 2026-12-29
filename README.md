# RE-MOCT - Music On Console Terminal

> [!WARNING]
> **You are on the branch `experimental-detachengine`. It is an experiment, not a release.**
> It splits RE-MOCT into a playback engine that keeps playing and an interface that can come and
> go. It builds a program called `remoct-x` with settings of its own, it is not finished, its
> automated tests run without sound, and there are no downloads for it. For music, take the
> [released RE-MOCT](https://github.com/RadMageIRL/re-moct/releases) from `main`.
> What it is and what is still open: [docs/detach-engine.md](docs/detach-engine.md). How to try it:
> [docs/detach-engine-testing.md](docs/detach-engine-testing.md).
>
> Everything below describes RE-MOCT itself.

**RE-MOCT** is a free terminal music player for **Windows, Linux and Raspberry Pi**. It
plays your files, rips CDs and checks them against AccurateRip or the CUETools Database,
plays and records internet radio, converts between formats, and keeps your podcasts and
audiobooks.

**Website: [re-moct.app](https://re-moct.app)** -
[Download](https://re-moct.app/#install) -
[Getting started](https://re-moct.app/guides/getting-started.html) -
[Documentation](https://re-moct.app/docs/RE-MOCT-doc.html) -
[Guides and articles](https://re-moct.app/guides/)

It is a homage to [MOC](http://moc.daper.net/) (Music On Console) with a twist. In
**Classic mode** it stays faithful and minimal. Hit **Ctrl+T** for **Awesome mode** and
it becomes *RE-MOCT* - the remix: a comet progress bar, a sub-cell block visualizer, and
breathing animations. The mode toggle is the whole point.

![RE-MOCT 1.6.5 on Windows: an album from the library on the left, a playlist with radio stations and local tracks on the right, and the spectrum of the playing track](docs/screenshots/library.png)

![RE-MOCT playing a radio station: the song title on the left of the bottom line, and HLS, HE-AACv2, 48 kHz, stereo and the measured bitrate on the right](docs/screenshots/radio.png)

Written in C++20 on PDCursesMod (Windows) and ncursesw (Linux), with miniaudio, TagLib,
libFLAC, LAME, libebur128, FDK-AAC, libopus, libvorbis and libwavpack.

## Screenshots

More in [`docs/screenshots/`](docs/screenshots/): local playback, the information panel for a
track and for a radio station, and images from earlier versions. The feature guide is the
[documentation on re-moct.app](https://re-moct.app/docs/RE-MOCT-doc.html).

## Features

**Local playback**
- MP3, FLAC, Opus, Ogg Vorbis, WavPack, WAV, AAC/HE-AAC, and `.m4b` audiobooks
  (chapter navigation)
- Gapless playback, configurable crossfade, varispeed
- Cue sheets: a `.cue` file (or a FLAC/WavPack file with a sheet inside) opens as an album
  in the browser; its tracks play, seek, queue and scrobble like files, exact to the sample,
  and tracks that follow each other in one file play on without reopening it
  ([docs/cue.md](docs/cue.md))
- Repeat (track/all), shuffle, seek, volume, 10-band equalizer
- ReplayGain tag support (including Opus R128); per-track play counts
- LRC lyrics, tag editor (any script, via TagLib), queue, bookmarks, favorites (star key), goto bar
- Split-pane UI: directory browser + playlist/views; focus-aware list search (`\`) that
  jumps to a match in whichever pane has focus - the playlist, or any browser view
  (directories, feeds, episodes, radio, books, favorites, recent, drives)
- **Several playlists in the same pane**: `(` and `)` go through them, `#` lists them to create,
  rename, copy, move or delete. Showing one does not change what plays. They are saved
  as you change them, with their last track
- Page navigation (`PgUp`/`PgDn`/`Home`/`End`), cursor position readout in the playlist
  header (`[3/12]`), optional per-row file-type column (`Shift+F`)

**Library**
- A `[Library]` section that lists every artist in your music folder regardless of how the
  folders are arranged. RE-MOCT stays a folder player - the directory browser is unchanged
  and still where everything starts - and this sits beside it for when you know the artist
  and not the folder
- Artist -> album -> track, with track numbers and lengths; the first open reads tags and
  shows its progress, after which it opens instantly and only re-reads files that changed
  (`F12` rescans, `Esc` cancels a running scan)
- Watches more than one folder (`@` adds one), so music on a second drive is one list with
  the rest. A folder that is offline is skipped, not emptied
- Search the whole collection with `|` - artists, albums and tracks narrow as you type
- Browse by genre with `g`; genres written two ways (`Post Punk`, `Post-Punk`) are one genre
- Two views on what you have actually played, with `%`

**Convert & library**
- Convert files to another format (`x`) - a single file, every file in a folder,
  or a marked set (`u` marks, `U` clears); reuses the rip encoders and carries the
  source tags plus embedded cover art to the new file
- Batch ReplayGain over a folder (`Ctrl+O`): compute and write track gain for every
  supported file, using the same loudness math as the CD ripper
- Transcode whole playlists from the convert pop-up (`x`): [4] converts every
  file in the playlist pane and [5] converts every file a focused playlist file
  references, through the same encoder and format picker as single files; output
  lands beside each source, stream/CD entries are skipped
- Save the playlist pane to a container (`Shift+S`): the format follows the
  name's extension (.m3u / .m3u8 / .pls / .xspf); with the browser cursor on a
  playlist file, `Shift+S` opens a pop-up to reformat that file into M3U8/PLS/XSPF
  (never overwriting), with the plain save still reachable; stream/CD entries are skipped

**CD playback & ripping** (Ctrl+Y)
- Red Book CD playback + MusicBrainz disc lookup (Ctrl+R)
- **Loading a CD leaves the playlist alone.** The CD appears in the place of the playlist,
  `F4` switches between the two, and what is playing goes on. `Enter` plays the CD; at its
  end, or after an eject, `Space` goes back to the track or the stream it interrupted (a
  podcast episode keeps its place in `[Podcasts]`)
- **CD tracks can stay in the playlist**, beside files and radio stations: `a` in the CD view
  adds this track, the selected ones or the whole CD, `a` on a drive in `[Drives]` the whole
  CD. They are kept by the identity of their disc. While that disc is in no drive its tracks
  are marked `[no disc]` and passed over, a different CD is never played in their place, and
  they play again when the disc is back, in whichever drive. After a rip RE-MOCT offers to
  put the new files in the place of these entries, and only the tracks you choose
- Eject from the TUI (Shift+E) and drive-list refresh for hot-plugged drives (F12)
- **Rips are byte-exact.** A RE-MOCT rip of a disc is byte-for-byte identical to the same
  disc ripped by dBpoweramp - verified across four albums, fifty-four tracks, zero
  differing samples. The AccurateRip checksum is computed over the audio actually written
  to the file, not over a separate read, so a verification pass and the file it verifies
  cannot disagree
- **Hidden tracks in front of track 1 are found, played and ripped.** Some records put a
  song in the gap before track 1, where no table-of-contents entry describes it and
  software that walks the track list cannot see it. RE-MOCT shows it as a row numbered
  `00` above track 1, counted separately in the header as `+1 HTOA` so the disc's own
  track count stays what the disc says it is. It plays like any other row and scrobbles
  under its own title. Ripping it is a separate action producing its own file - mark it
  with `u` and it is written alongside whatever else you marked. Nothing verifies this
  audio (AccurateRip and CUETools both begin at track 1), so no verification tag is
  written, and the log, `disc.json` and status line report any sector that could not be
  read rather than handing over an incomplete file as though it were whole
- **Rip only the tracks you want**: with a CD open, mark tracks in the CD view with `u`
  (`U` clears). Mark nothing and the whole disc is ripped exactly as before. Artifacts that
  describe the disc as a whole rather than the tracks you took - the cue sheet, album
  volume level, whole-disc CUETools verification - are left out of a partial rip, and the
  log says which and why
- Four rip modes:
  - **[A] AccurateRip** - network CRC verify against accuraterip.com + drive-offset correction
  - **[C] CUETools Database** - offset-immune whole-disc CRC32 (cue.tools/db), an online
    lookup; the verdict and the disc ID it was checked under are written into every
    track's tags, so a rip can be re-checked later without reading the disc again
  - **[Y] Local** - best-effort offline rip
  - **[B] Local 2-pass** - best-effort, and every track is read twice and the two reads are
    compared; the log says for each track whether they were the same, different, or not
    readable. (Up to 1.6.6 this comparison had no effect, see the
    [changelog](CHANGELOG.md#167---2026-12-27))
- Selectable output - **FLAC, MP3, WAV, Opus, WavPack, M4A** (AAC-LC), any
  combination - with per-format quality on a per-row editor (FLAC level; MP3
  V-scale or a CBR bitrate; Opus bitrate; AAC VBR 1-5 ladder or a CBR bitrate;
  CBR/VBR toggle). M4A uses the bundled FDK-AAC encoder, so no extra library
  ships. Every tagged format carries embedded cover art
  (Cover Art Archive - previewed on the rip screen and selectable from the full
  set the archive holds, not just the one flagged front), a disc number for
  multi-disc sets, and EBU R128 ReplayGain tags. C2 error-pointer detection,
  dual-pass on mismatch, per-rip logs (with lossless-master vs lossy-derived notes)

**Internet radio & streaming**
- RadioBrowser (radio-browser.info) station search (Ctrl+U to add by URL)
- ICY/SHOUTcast and plain HTTP stations in MP3, AAC / HE-AAC, Ogg (Vorbis, Opus, FLAC) and
  FLAC, with live titles from the stream
- HLS stations: AAC, MP3, MPEG-TS and fragmented MP4 segments (xHE-AAC and Opus included),
  byte ranges, audio renditions of their own, and AES-128 with a key the station gives to
  every listener. A finished HLS recording plays from its beginning to its end
- The format is found by looking at the audio, not by believing the server, and followed when
  a station changes it. The radio line shows what is really playing: protocol, codec, sample
  rate, channels, bitrate (`~` marks a measured one)
- A station that cannot be played says why: a protected stream, a codec RE-MOCT does not
  know, a refused certificate with its reason
- iHeartRadio via HLS, with now-playing reconciliation and a digital (web-player) path
- The Track Info pane (`i`) shows the station's number and who gave it, iHeartRadio or
  Radio Browser
- On Linux, a certificate chain that a server sent incompletely is completed from the
  authority's public address and then checked like any other. Expired, forged and wrongly
  named certificates stay refused (on Windows the system does this)
- iHeart ad re-pin control (`F6`, iHeart streams only): `off` never re-pins,
  `ad-escape` re-pins only on hard ad evidence (a paid spot id or spot churn),
  `hybrid` (default) re-pins on that evidence or when the stalled window actually
  contains ad segments - so a long talk show is ridden out instead of thrashed -
  `timed` is the legacy duration-only escape, and `live-edge` follows the live edge
  the way the web player does (drift-triggered, always current - including ads; rides
  closer to the edge, so it is twitchier on a laggy connection, while the other modes
  keep more buffer and tolerate drift). Independent of the `Ctrl+K` feed
  toggle (web-player vs raw broadcast); pressing either confirms the new mode
  in yellow on the bottom status row for a few seconds
- Record the playing stream to disk (`Ctrl+E`): re-encode to Opus, MP3, or M4A, or
  an as-broadcast copy mode for MP3 and AAC stations (no re-encode - the better choice for
  an AAC broadcast);
  per-song split from the station's metadata, a pulsing `[REC]` badge, cover-art per
  cut, a split-hold that keeps outros, and ad-aware routing; recording continues
  gaplessly through a playback pause

**Podcasts**
- Find new shows by searching the Podcast Index (`/`, with your own free API
  credentials), or subscribe directly by pasting a feed URL (`a`) when you already
  have one
- Two levels: subscribed feeds, then a feed's episodes, with per-episode state (new,
  part-played with position, played)
- Play an episode, or download it for offline (`Shift+D`) through a queue with a
  progress readout and retry; `d`/`Del` removes a feed, or deletes a download
- Resume where you left off; mark an episode played or unplayed by hand (`y`)
- Chapters from the episode file or published by the feed (`;` to browse, `,` / `.` to
  jump), with show or episode art in the Track Info pane and on the OS media card
- A client, not a platform: no refresh daemon, no gpodder sync, no OPML, no
  auto-download of new episodes, no auto-advance into your music, and podcasts never
  scrobble

**Scrobbling & presence**
- Last.fm (Ctrl+G) and ListenBrainz (Ctrl+B) scrobbling + now-playing
- Discord Rich Presence with album art
- OS media controls (on by default): the now-playing title, artist, and cover appear
  on the operating system's own media surface - Windows SMTC (volume/lock-screen
  overlay, media keys, scrubber) and Linux MPRIS (playerctl, desktop widgets),
  identified as RE-MOCT rather than a generic app name. No account is needed;
  `os_media_control=0` in the settings file switches them off

**Interface & visuals**
- Two modes: **Classic** (a faithful MOC homage) and **Awesome** (**Ctrl+T**) - comet
  progress bar, breathing animations, a full-width spectrum
- Spectrum styles (**F2**): classic solid bars, or an 80s graphic-EQ "LED" look; the
  bars fill the full width at any size
- The spectrum is a real FFT (since 1.2.0): accurate top-to-bottom with no aliasing,
  per-band normalization and a perceptual tilt - it shows each track's real mastering
- Cover art in the Track Info (**i**) pane for local files and radio (half-block render,
  station cover / iTunes-Deezer lookup / logo floor)
- 18 named truecolor Awesome palettes, cycled with **F7** / **F8**; a KITT scanner in
  the radio status bar
- Windows GDI (wingui) build, the one the release zip ships: truecolor window,
  remembered size, **Alt+Enter** borderless fullscreen (see [BUILD.md](BUILD.md))

**Cross-platform & plugin architecture**
- Runs on **Windows** (MSYS2 UCRT64) and **Linux** (Debian Trixie; x86_64, ARM64 and ARMv7); every platform
  call sits behind a seam with a Windows and a Linux implementation
- The streaming source is a **real loadable plugin** (`remoct_stream.{so,dll}`) driven
  through a frozen C ABI - a streaming fix ships as a rebuilt plugin, no host rebuild

## Download

Builds are attached to each [release](https://github.com/RadMageIRL/re-moct/releases),
with their SHA-256 checksums.

- **Windows x64** (zip): unzip anywhere and run `remoct.exe`. There is no installer, and
  settings live in `%APPDATA%\RE-MOCT\`.
- **Linux** (tar.gz): built and tested on **Debian 13 (Trixie)**, for three architectures.
  They use the system's libraries, so other distributions need the same library versions;
  where they differ, build from source as below. `INSTALL.txt` inside lists the packages
  to install first.

  | File name | System | Tested on |
  |---|---|---|
  | `...-linux-x86_64-debian13` | 64-bit PC, Debian `amd64` | PC |
  | `...-linux-aarch64-debian13` | 64-bit ARM, Debian `arm64`, Raspberry Pi OS (64-bit) | Raspberry Pi 4 (1.6.8) and emulation |
  | `...-linux-armhf-debian13` | 32-bit ARM, Debian `armhf` | emulation only |

  The 32-bit ARM build needs an ARMv7 processor with hardware floating point. ARMv6, as in
  the Raspberry Pi 1, Zero and Zero W, is not supported. `dpkg --print-architecture` prints
  the name in the second column. If a Raspberry Pi 3 or later says `armhf`, its system is
  32-bit, and the 64-bit system is the better choice: the 32-bit Raspberry Pi OS is not tested.

## Build

See **[BUILD.md](BUILD.md)** for full per-platform instructions (Windows/MSYS2 and
Debian/Trixie). In short, on an MSYS2 UCRT64 shell with the toolchain installed:

```bash
cmake -S . -B build -G Ninja && cmake --build build
```

On Linux, `./install.sh` builds and installs to a prefix (default `/usr/local`). It builds
the player and its streaming plugin only; `--with-tests` builds the test tools alongside
them, and `--tests-only` builds just the test tools and installs nothing. A plain
`cmake` build still includes the tests.

Binary: `build/bin/remoct.exe` (Windows) / `build/bin/remoct` (Linux), with the streaming
plugin built beside it in `build/bin/plugins/`. Windows has two render backends - the
console `ncursesw` build (default) and a GDI **wingui** build (`-DREMOCT_PDCURSES=ON`,
truecolor + Alt+Enter fullscreen); see [BUILD.md](BUILD.md). The release zip is the
wingui build linked statically, and BUILD.md gives its exact configure line.

## Keybindings (selection)

| Key | Action | Key | Action |
|-----|--------|-----|--------|
| `Tab` | Toggle DirBrowser ↔ Playlist | `Ctrl+T` | Toggle Classic / Awesome mode |
| `Enter` | Play file / enter directory or cue sheet | `Ctrl+U` | Add / play a stream by URL |
| `Space` | Pause / Resume | `Ctrl+R` | CD → MusicBrainz metadata (choose, when a disc matches several releases) |
| `n` / `p` | Next / Previous | `Ctrl+Y` | Open CD rip panel (`P` cover art, `F5` release) |
| `s` / `m` | Stop / mute | `z` / `r` | Shuffle / repeat off, one, all |
| `[` / `]` | Seek back / forward | `F5` | Reopen the release / disc picker |
| `Ctrl+G` / `Ctrl+B` | Last.fm / ListenBrainz login | `Ctrl+F` | Find a release by name (Windows + Linux) |
| `-` / `+` | Volume down / up | `Ctrl+D` | Discord Rich Presence toggle |
| `*` | Star / unstar (FAVs) | `Ctrl+A` | Diagnostics: iHeart analysis log toggle |
| `?` | Help pane: every key, by topic | `Ctrl+P` | Diagnostics: iHeart identity probe (experimental, only while the `Ctrl+A` log is on) |
| `Ctrl+Q` | Quit | `Ctrl+K` | Stream mode: Web Player / Raw broadcast |
| `i` / `e` | Track info / 10-band EQ | `Shift+L` / `Shift+A` / `Shift+X` | Lyrics / About / Output device picker |
| `F2` | Spectrum: classic / 80s LED | `F7` / `F8` | Awesome theme: previous / next |
| `K` / `J` | Move track up / down | `F3` | Follow the playing track (default on) |
| `PgUp` / `PgDn` / `Home` / `End` | Page / top-bottom jump | `\` | Focus-aware list search |
| `Shift+F` | File-type column toggle | `Shift+E` | Eject CD drive (in `[Drives]`) |
| `F12` | Refresh drives (in `[Drives]`) / rescan (in `[Library]`) | `;` / `,` / `.` | Chapter list (books, files, episodes) / previous / next |
| `/` / `a` | Search Podcast Index / add feed by URL (in `[Podcasts]`) | `Shift+D` / `y` | Download episode / mark played-unplayed |
| `x` / `u` / `U` | Convert / mark / clear marks | `Ctrl+E` | Record playing stream |
| `Ctrl+O` | Batch ReplayGain (normalize folder) | `Alt+Enter` | Fullscreen (Windows wingui) |
| `Ctrl+N` | Nerd Font title icons toggle | `F6` | iHeart re-pin mode: off / ad-escape / hybrid / timed / live-edge |
| `\|` / `g` / `%` | Library: collection search / genres / play-stat views | `@` | Add a folder to the library |
| `(` / `)` | Previous / next playlist (or `Left` / `Right` in the playlist) | `#` | All playlists: show, new, rename, copy, move, delete |
| `F4` | Switch between the CD and the playlist | `F9` | Loading a CD: keep / replace the playlist |
| `~` | Reload `theme.conf` colours (live) | `i`, then `e` | Edit tags: `Enter` saves, `Esc` cancels |

## Configuration

Config file:
- **Windows:** `%APPDATA%\RE-MOCT\remoct.conf`
- **Linux:** `~/.config/RE-MOCT/remoct.conf`

> ⚠ **`remoct.conf` protects its sensitive fields at rest.** The Last.fm secret, session
> key, and pending auth token, the ListenBrainz token, and the Podcast Index secret are
> encrypted with DPAPI on Windows (bound to your user account) and scrambled with a
> machine-keyed XOR on Linux - obfuscation rather than encryption, and named that way
> deliberately, because it stops a casual read of the file and nothing stronger. The
> Last.fm API key and all usernames stay plaintext. The file is machine-local; keep it
> private and do not commit it - it is gitignored. RE-MOCT transmits no audio and stores
> no third-party data beyond what a request needs.

The file is written automatically on exit - you do not create it by hand. A trimmed
slice of a real one, with the playback, appearance, and rip keys people actually edit
(internal state like `last_dir` and `playlist_current` is left out here, and the
credential keys are covered above):

```ini
# RE-MOCT configuration - auto-generated
volume=0.25
crossfade=2
repeat_mode=1
shuffle=0
awesome_mode=1
awesome_theme=0
eq_enabled=0
bit_perfect=0
nerd_icons=1
follow_playing=1
cd_preserve_playlist=1
rip_formats=flac,mp3
flac_level=5
mp3=V2
opus_bitrate=128000
aac_vbr=1
aac_vbr_level=4
bookmark=D:\Music
fav=c:\users\you\Music\re-moct\Charli xcx - BRAT (2024)\11 - Apple.opus
```

The values that are not obvious: `volume` is a fraction from 0 to 1, not a percentage
or a step count. `repeat_mode` is `0` off, `1` one track, `2` all. `crossfade` is in
seconds and `0` turns it off. `awesome_theme` is an index into the palette list that
`F7`/`F8` cycles. `rip_formats` is a comma-separated list, and each format's quality
lives in its own key (`flac_level`, `mp3`, `opus_bitrate`, and so on), with the `rec_`
prefixed twins holding the same settings for stream recording.

`cd_preserve_playlist` says what loading a CD does. `1`, the default, also for a
configuration written by an older version, leaves the playlist, the queue and the playing
music as they are and shows the CD in a view of its own. `0` is the behaviour before 1.7.0:
the CD replaces the playlist. `F9` changes it while RE-MOCT runs, from the next CD on;
adding tracks or a whole CD to the playlist with `a` works with both. CD tracks in the
playlist are saved as `track=cdda:<disc ID>#<track number>`, and a `cdtrack=` line keeps
their titles.

`cue_hide_sources=1` makes a cue sheet stand for the audio files it covers: the browser
hides them and a folder add takes the sheet's tracks instead (default `0`: folders are
listed and added as they always were, and the sheet is one more row). `cue_encoding`
names the encoding of cue sheets that carry no mark, when the automatic guess is wrong:
`auto` (default), `utf-8`, `shift_jis`, `gbk`, `big5`, `euc-kr`, `windows-1251`,
`windows-1252`.

`bit_perfect` has no key and no menu on purpose - it is set here or not at all. With it
on, RE-MOCT asks for exclusive control of the output device for lossless files (FLAC,
WavPack and WAV; lossy sources, radio and CDs are excluded). If the device turns out to be
converting anyway, RE-MOCT hands it back and plays normally, which is what happens on most
hardware. `-> 48` in the status line means that the device runs at another rate than the
file. **It shows whether or not this is switched on**, because it is true either way.

`=` means that the device accepted exactly what RE-MOCT asked for, that the file is 44.1 kHz, and
that nothing changes the samples: volume at 100%, no equalizer, ReplayGain or balance. `-> dsp`
means that something does. On Linux a sound server can still convert afterwards, which RE-MOCT
does not see. Files with other rates are converted to 44.1 kHz first. Versions 1.6.2 to 1.6.8 could
stop responding with this setting. More in
[Is it really bit-perfect?](https://re-moct.app/docs/is-it-really-bit-perfect.html)

## Fonts and Nerd Font icons

Font selection works **differently on each platform**, because the two builds render
differently. The one thing to know: **on Windows RE-MOCT picks its own font (the
`wingui_font` config key); on Linux it uses your terminal emulator's font.** They are
not the same mechanism, and a terminal font set on Windows has no effect.

### Windows (wingui build)

RE-MOCT draws into its own GDI window and chooses its **own** font. Your PowerShell,
cmd, or Windows Terminal font setting does **not** affect it - changing the terminal
font does nothing.

- **Out of the box:** the default is a bundled JetBrains Mono Nerd Font, so the title
  icons, rounded panel corners, and visualizer blocks all render with no setup.
- **To use a different font:** set `wingui_font` in `%APPDATA%\RE-MOCT\remoct.conf` to
  the exact GDI face name (the key is written to the config by default, so you can find
  it there). Tested example:

  ```ini
  wingui_font=3270 Nerd Font Mono
  ```

  Use the **Mono** / **NFM** width variant so glyphs stay single-cell. An empty
  `wingui_font=` keeps the bundled JetBrains Mono default.
- **For Chinese, Japanese or Korean text, set this.** RE-MOCT passes those
  characters through to the screen as of 1.6.1, but it can only draw what the
  chosen font contains, and JetBrains Mono covers Latin, Greek and Cyrillic only.
  A CJK library needs a font that covers CJK - and note that such fonts draw those
  characters two cells wide, which RE-MOCT already accounts for.
- **Get the exact face name** (the GDI family name, not the filename) from Settings >
  Fonts, or PowerShell:

  ```powershell
  Add-Type -AssemblyName System.Drawing
  (New-Object System.Drawing.Text.InstalledFontCollection).Families |
    Where-Object { $_.Name -like "*Nerd*" } | Select-Object Name
  ```

- If the font is not installed system-wide, drop its `.ttf`/`.otf` into a `fonts\`
  folder beside `remoct.exe` and RE-MOCT loads it privately (no install needed).
- **Relaunch RE-MOCT to apply** - the font is chosen before the screen opens, so a
  redraw is not enough.

### Linux (ncursesw build)

RE-MOCT renders through your **terminal emulator**, so it uses **the terminal's font**
(Alacritty, kitty, GNOME Terminal, and so on). `wingui_font` does nothing on Linux.

- Install a Nerd Font and set your terminal emulator to use it (the **Mono** variant is
  recommended). Any mainstream Nerd Font works.
- The terminal font must also carry **box-drawing and block glyphs**, or the panel
  borders and the visualizer render as empty boxes. This is a separate requirement from
  the optional Nerd icons - mainstream Nerd Fonts include all of it.

### Over SSH (a Raspberry Pi or another Linux computer)

The terminal on your side draws the screen, so the font and the settings that count are the
ones there. The sound comes out of the computer RE-MOCT runs on.

- **Terminal type.** `echo $TERM` should print `xterm-256color`. The color themes need 256
  colors and a palette that programs can change, and among the common terminal types only
  this one reports both. With `xterm`, and inside `tmux` or `screen`, RE-MOCT uses the
  nearest of the basic colors instead.
- **UTF-8 locale.** `locale charmap` should print `UTF-8`.
- **Windows Terminal** with the built-in `ssh` shows borders, icons and themes correctly.
  Choose a Nerd Font in its profile.
- **PuTTY** reports itself as `xterm`. Enter `xterm-256color` under Connection > Data >
  Terminal-type string, and choose a Nerd Font. If borders appear as letters, turn on
  "Enable VT100 line drawing even in UTF-8 mode" in the Translation panel. Leave "The
  Function keys and keypad" in the Keyboard panel at its default; "SCO" and "VT100+" do not
  work with all function keys. Its colors can
  still differ; Windows Terminal is the better choice.

### Both platforms

- Any mainstream Nerd Font works: JetBrains Mono, Hack, FiraCode, Meslo, Cascadia Code.
  Unusual patches (for example 3270) can render icons poorly - that is the font, not
  RE-MOCT.
- `Ctrl+N` toggles the Nerd Font title icons. **Without a Nerd Font, toggle icons off
  with `Ctrl+N` and RE-MOCT displays fine** - the icons are optional and every one
  falls back to plain text when off.

## Documentation

- **[BUILD.md](BUILD.md)** - building on Windows and Linux
- **[CHANGELOG.md](CHANGELOG.md)** - release notes
- **[CONTRIBUTING.md](CONTRIBUTING.md)** - conventions and discipline
- **[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)** - dependency licenses & obligations
- **[docs/cue.md](docs/cue.md)** - cue sheets: what is read, how tracks are bounded, limits
- **[docs/](docs/)** - architecture, AccurateRip pipeline, streaming internals, the
  iHeart case study ([docs/IHeartRadio/](docs/IHeartRadio/)), and reference rip logs
  ([docs/samples/](docs/samples/))
- **[tools/](tools/)** - standalone educational protocol/timing probes

## License

RE-MOCT is released under the **MIT License** - see [LICENSE](LICENSE). It links and
vendors third-party components under their own licenses; redistribution obligations
(notably FDK-AAC, TagLib, and LAME) are documented in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
