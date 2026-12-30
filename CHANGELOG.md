# Changelog

All notable changes to RE-MOCT are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.7.0-dev.11-x.detach.12] - Experimental, unreleased

Includes all changes from 1.7.0-dev.11, with corrections to the end of the program, reports of incomplete CD
rips and CD reads, and play counts.

### Fixed

- Closing the window or the terminal of an attached interface ends the interface only. The engine continues.
- An attached interface shows which CD tracks could not be read completely. The engine writes them to its log.
- Play counts of the engine and of another instance add up.
- `Space` right after the end of a CD continues what the CD interrupted, also in an attached interface.

### Notes

- An engine started by x.detach.4 to x.detach.11 still works with this version. The corrections to CD playback
  and play counts apply after the engine is stopped and started again.

## [1.7.0-dev.10-x.detach.11] - Experimental, unreleased

Includes all changes from 1.7.0-dev.10. The engine keeps all playlists.

### Added

- **Several playlists in the engine.** The playlists, the playing one and its position stay when the interface
  is detached. Each attached interface shows its own playlist, and a change appears in all of them.

### Changed

- The dialog at `Ctrl+Q` is titled "Exit RE-MOCT-X", and its text uses the main text color of the theme.
  Previously, it was dimmed and hard to read.

### Fixed

- Play counts now reach attached interfaces and the settings file within a few seconds.
- The last folder of the file browser is now kept when the engine ends.

### Notes

- An engine started by x.detach.4 to x.detach.10 still works with this version, with one playlist. After it is
  stopped and started again, several playlists are available.

## [1.7.0-dev.9-x.detach.10] - Experimental, unreleased

Includes all changes from 1.7.0-dev.9, with corrected keys over PuTTY, `screen` and `tmux`.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.8-x.detach.9] - Experimental, unreleased

Includes all changes from 1.7.0-dev.8, with a faster start of HLS and iHeart stations, cleaner sample rate
conversion, and the corrected BPM of CDs.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.7-x.detach.8] - Experimental, unreleased

Includes all changes from 1.7.0-dev.7, with a faster start of radio stations and corrected CD and radio
volume, CD seek distance, CD metadata lookup and bit-perfect mode.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.6-x.detach.7] - Experimental, unreleased

Includes all changes from 1.7.0-dev.6, with corrected CD playback after seeking and after changing tracks.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.5-x.detach.6] - Experimental, unreleased

Includes all changes from 1.7.0-dev.5, with improved support for audio files larger than 2 GB and builds
for Linux on ARM64 and 32-bit ARM.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.4-x.detach.5] - Experimental, unreleased

Includes all changes from 1.7.0-dev.4, including the maintenance fixes introduced in 1.6.7.

Compatible with the x.detach.4 engine. No additional experimental features or protocol changes.

## [1.7.0-dev.3-x.detach.4] - Experimental, unreleased

Includes all changes from 1.7.0-dev.3, with non-destructive CD management integrated into the detachable playback engine.

### Added

- Engine-managed CD playback, disc identity, track lists and interrupted playback state. These remain available across detach and reattach operations.
- Independent CD and playlist views, with interface-specific selection and scroll positions.
- CD command-line controls: `remoct-x cd load [DRIVE]`, `list [--json]`, `play [N]`, `add [N...]`, `resume` and `unload`.
- CD playback information in CLI status output.
- Shared CD metadata across attached interfaces.
- Resumption of the interrupted playback session through the `play` command after CD playback ends.

### Changed

- Media controls remain available during ripping, except for playback from the drive being ripped.
- Next and previous track controls behave consistently across the interface, including queue priority and CD playlist entries.
- Radio stations without track metadata no longer display stale titles in system media controls.
- CD track addresses (`cdda:`) are supported by `queue next` and `play` when the matching disc is available.

### Limitations

- CD ripping, metadata lookup and ejection remain interface-managed operations and are not available through the CLI.

## [1.7.0-dev.1-x.detach.3] - Experimental, unreleased

Introduces the full RE-MOCT interface as a client of the independent playback engine.

### Added

- Full terminal interface attachment through `remoct-x attach`, including playlist management, browsing, library, equalizer, spectrum visualization, album artwork, recording and podcasts.
- Detach or engine shutdown options when exiting with Ctrl+Q.
- Uninterrupted playback when the interface closes or disconnects.
- Engine-managed system media controls, media keys and Discord integration.
- Headless CD playback, qualified using a simulated optical drive.

### Changed

- Replaced the limited attachment interface introduced in x.detach.2 with the full RE-MOCT interface.
- Improved settings persistence when multiple interfaces are attached.
- Headless playback now uses saved radio station settings.

### Fixed

- System media controls display title and artist without requiring scrobbling or Discord.
- Corrected CD track transitions and end-of-disc behavior.
- Prevented automatic CD track advancement when ripping begins.
- Prevented blocked terminal output from interrupting playback.
- Fixed occasional skipped CD tracks caused by duplicate end-of-track events.
- Disabled system media session registration when `os_media_control=0`.
- Improved concurrent IPC connection handling on Windows.

### Limitations

- Ripping, conversion and downloads remain tied to the interface that started them.
- The x.detach.2 engine is incompatible with this interface version.

## [1.7.0-dev.1-x.detach.2] - Experimental, unreleased

Initial detachable playback engine implementation, maintained separately in the `experimental-detachengine` branch.

The experimental executable, `remoct-x`, uses independent configuration and runtime files and can coexist with an installed RE-MOCT instance.

### Added

- Independent playback scheduling, removing dependence on the terminal input loop.
- Engine-managed track transitions, scrobbling, play counts, audiobook resume positions, sleep timer and recording metadata.
- Headless playback through `remoct-x --daemon`.
- CLI playback, volume, seeking, queue management, status and shutdown controls.
- JSON output for status and queue queries, with consistent command exit codes.
- Lightweight terminal attachment through `remoct-x attach`.
- User-restricted local IPC using Windows named pipes and Linux Unix sockets.
- Single engine instance per user, with no network listener.

### Changed

- Centralized playback and playlist operations within the engine.
- Isolated experimental configuration and runtime state from standard RE-MOCT installations.

### Limitations

- Full RE-MOCT interface attachment is not yet supported.
- Exiting the standard player interface still stops playback.
- Headless system media controls, media keys, Discord integration and CD playback are not yet supported.

See `docs/detach-engine.md` for architecture and implementation details.

## [1.7.0-dev.10] - Development, unreleased

Adds several playlists that are kept between sessions.

### Added

- **Several playlists.** `(` and `)` show the previous and the next one in the same pane; with the focus on
  the playlist, `Left` and `Right` do the same. With one playlist, the pane looks as before.
- **`#` opens the list of playlists**: `Enter` shows one, `n` creates, `r` renames, `c` copies, `Shift+K` and
  `Shift+J` move, and `d` deletes one after a question.
- The playlist on screen and the playing one are independent. Showing another playlist does not affect
  playback, and starting a track in it makes it the playing one. The header names the playing playlist if
  it is not the one on screen.
- Each playlist keeps its tracks, its last track, its sort mode and its position on screen while RE-MOCT
  runs. Tracks and the last track are also kept between sessions. The queue, shuffle and repeat are shared.

### Changed

- **Playlists are saved within a second of a change.** Previously, the playlist was saved when RE-MOCT was
  closed, and changes were lost if it ended in another way. Each file is written in full before it
  replaces the previous one.
- When a playlist is emptied, playback stops only if it is the playing one.

### Fixed

- Choosing a position on a CD in the media controls of the desktop goes to that position. Previously, the
  jump was measured from the position in the last file and ended in the wrong place.
- The media controls of the desktop show "stopped" after a file or station that has no title. Previously, they
  continued to show playback.
- While a file without an artist tag plays, the media controls of the desktop no longer show the title of
  the previous track.
- **Changing the playlist or the queue at the moment of a track change is safe.** Previously, the prepared
  track could be released while it was still being read, which could end the program or leave playback
  silent.
- Two changes to the equalizer in quick succession both take effect. Previously, the second could be ignored
  until the next change.
- The BPM of a CD track is no longer calculated from two positions when a seek or a track change occurs at
  the moment of the analysis.
- The playback position and the samples for the spectrum are passed between threads safely.

### Notes

- At the first start, the existing playlist becomes the first one. A copy of the settings is saved beside
  them as `remoct.conf.before-playlists`.
- Playlists are stored in the `playlists` folder beside `remoct.conf`. `remoct.conf` still contains the first
  playlist, so older versions find it. If an older version changes it, the next start adds the changed one
  as another playlist.
- Tags are read again when a playlist is shown for the first time in a session.

### Limitations

- If two instances of RE-MOCT run at the same time and both change the same playlist, the last change saved
  is kept.

## [1.7.0-dev.9] - Development, unreleased

Corrects keys over PuTTY, `screen` and `tmux` that triggered other shortcuts.

### Fixed

- **`Home`, `End` and `Ctrl` with an arrow key work over PuTTY.** Previously, `Home`, `End` and `Ctrl+Left`
  moved the playback position back, and `Ctrl+Right` cleared the playlist and stopped playback.
- **`F2`, `F3` and `F4` work over PuTTY with its default keyboard settings.** Previously, they closed a
  pane, moved the playback position back and reloaded the theme. The PuTTY settings "Linux", "VT400",
  "Xterm R6" and "Xterm 216+" also work.
- **A key that the terminal type does not describe no longer triggers shortcuts.** RE-MOCT read each
  character of such a key as a shortcut. This affected, for example, `Ctrl+Right` in `screen`, where it
  also cleared the playlist. These keys now do nothing.
- `Alt` with a letter acts as `Esc` only. Previously, the letter also triggered its shortcut, and `Alt+C`
  cleared the playlist.

### Limitations

- With the PuTTY setting "SCO" the function keys have no effect, and with "VT100+" only `F1` to `F4` do.
  Their other sequences have a different meaning in other terminals.

## [1.7.0-dev.8] - Development, unreleased

Shortens the start of radio stations further, above all of HLS stations such as those of iHeart, and
converts audio at other sample rates without audible residue.

### Changed

- **HLS and iHeart stations start sooner.** The connection to the server that holds the audio is made
  while the playlists are still being requested, and AAC audio plays while the rest of a segment is
  arriving. Previously, each step waited for the one before it, and a segment had to be complete.
- **Changing between stations of the same provider is faster.** The connections of the last station are
  used for the next one if it is chosen within 30 seconds.
- The audio device is opened while a station is connecting, and stays open when another station follows.
- The interface reacts at once to a key and to a station that has connected. Previously, it looked for
  them at fixed intervals of up to 80 ms.
- **Files and stations that are not at 44.1 kHz sound cleaner.** The previous sample rate conversion
  added audible distortion to high frequencies. Audio at 44.1 kHz is not changed.
- After an interruption, a radio station collects 0.75 seconds more audio than before it, instead of
  1.5. The maximum is still 5.5 seconds.
- The Windows program is compiled with optimization. Internal checks remain active.

### Fixed

- The BPM of a CD track is determined once. Previously, the analysis was repeated continuously, and the
  value of the previous track or position could remain for up to 20 seconds.
- A file played directly after a CD shows its own BPM. Previously, it could show that of the CD.
- On Windows, a radio segment that was cut off during the transfer is requested again. Previously, the
  part that had arrived was taken for the whole segment.

### Notes

- The daily log contains the time that opening and starting the audio device took.

## [1.7.0-dev.7] - Development, unreleased

Shortens the time until a radio station is heard, and corrects the volume of CD and radio playback, CD
metadata lookup, and bit-perfect mode. The corrections other than those for radio start and CD position
are the same as in 1.6.9.

### Changed

- **Radio stations start sooner.** How much depends on the station. MP3 stations gain most: decoding
  starts with the first data instead of after 16 KB, which was one second at 128 kbit/s and four at
  32 kbit/s.
- Choosing another station, a file or a CD while a station is still connecting takes effect within about
  a second. Previously, it waited for the connection attempt to end, up to 8 seconds.
- iHeart stations start before their title is requested. Previously, a slow title service delayed the start.
- After an interruption, a radio station collects up to 5.5 seconds of audio before it continues, instead
  of always 3. This avoids repeated interruptions on unreliable connections.
- **CDs and radio are louder at the same volume setting below 100%.** They now play at the level shown,
  as files always have. At 50% the difference is 6 dB, at 25% it is 12 dB. At 100% nothing changes, and
  above 100% they are quieter than before.
- **CD metadata lookup repeats a failed request by itself.** If MusicBrainz is busy, does not answer or
  sends an incomplete answer, `Ctrl+R` tries up to three times within about 20 seconds. The header shows
  the attempt, for example `[MB 2/3...]`. A disc that MusicBrainz does not know is asked for only once.

### Fixed

- A CD seek moves by the distance shown. Previously, it went up to 1.6 seconds too far forward, and the
  position display was ahead of the audio by the same amount.
- A station that connects late no longer replaces a file that was started in the meantime.
- The volume setting is applied once during CD and radio playback. Previously, it was applied twice: 50%
  resulted in 25%, and 200% in 400%.
- `bit_perfect=1` no longer stops the program from responding when the output device accepts exactly the
  requested format. This affected versions 1.6.2 to 1.6.8. The setting is off by default.
- In bit-perfect mode, the status line shows `=` only for 44.1 kHz files played at 100% volume without
  equalizer, ReplayGain or balance. In all other cases it shows what changes the audio, such as `-> dsp`.
- A busy MusicBrainz server is no longer reported as `Disc not found`. The messages now distinguish an
  unknown disc from a temporary failure.
- Metadata is only applied to the disc it was requested for, also when the disc changes during the lookup.
- Metadata that arrives after playback was stopped is kept. Previously, it was discarded when the CD was
  played again.
- A CD that is loaded again from `[Drives]` keeps its titles. Previously, `Ctrl+R` reported `same release
  as before` and the tracks stayed untitled.
- Discs with a track titled `error` are found.
- Ejecting or changing a disc no longer waits for a lookup in progress.

### Notes

- The daily log contains one line for each radio start, with the time of each step from the name lookup to
  the first audio.
- To keep the previous loudness of CDs and radio, multiply the old setting by itself: 50% becomes 25%,
  70% becomes 49%. The volume of files is unchanged.
- The spectrum display no longer depends on the volume during CD and radio playback, as with files.
- Recordings and rips are not affected. They never contained the volume setting.
- The daily log contains one `[mb]` line for each metadata request, with its result and duration.

### Limitations

- A station that sends its audio only at playback speed still needs about 3 seconds, the length of the buffer.
- On Windows, the connection attempt of an HLS station cannot be ended early.
- On Linux, `=` can also appear when the output is a sound server that converts the audio later.
- Files with other sample rates are converted to 44.1 kHz before playback, as before.

## [1.7.0-dev.6] - Development, unreleased

Corrects CD playback after seeking and after changing tracks.

### Fixed

- Seeking on a CD, or starting another CD track, silences the previous position immediately. Previously,
  it could be heard until the drive had finished its current read.
- A CD seek or track change could occasionally be followed by up to 2.7 seconds of audio from the previous
  position.
- When a drive returns less audio than requested during CD playback, the missing part is played as silence.
  Previously, audio from an earlier read could be repeated.

## [1.7.0-dev.5] - Development, unreleased

Improves support for audio files larger than 2 GB and adds packages for Linux on ARM. These changes were
released with 1.6.8.

### Added

- Linux packages for ARM64 (`linux-aarch64`) and 32-bit ARM (`linux-armhf`, ARMv7), beside x86_64. The
  ARM64 package is tested on a Raspberry Pi 4, the 32-bit package in emulation only.

### Changed

- AAC, M4A, Opus, Ogg Vorbis and WavPack files larger than 256 MB are read from disk during playback
  instead of being loaded into memory.
- The title bar, `--version` and the About screen show the platform and architecture of the build, for
  example `v1.7.0-dev.5-linux-arm64`. Previously, they showed only the platform.

### Fixed

- 32-bit Linux: the duration of WAV files larger than 2 GB is reported correctly, and tags in files of
  that size are read and written at the correct position.
- RF64 and BW64 files, the WAV formats for more than 4 GB, report the correct duration.
- Converting to WAV writes an RF64 file when the audio exceeds 4 GB. Previously, the file stated an
  incorrect size.
- M4A files longer than 27 hours state the correct duration.
- The duration of raw AAC files is shown during playback.
- Damaged or unsupported Ogg, MP4 and WavPack files are rejected immediately. Previously, they could be
  searched for MP3 audio and played as noise.
- Windows: opening an Ogg Vorbis file larger than 2 GB no longer stops the program from responding.

### Limitations

- Ogg Vorbis files larger than 2 GB cannot be played on Windows or 32-bit Linux.
- Tags cannot be written to RF64 or BW64 files.
- M4A output is limited to 4 GB.

## [1.7.0-dev.4] - Development, unreleased

Includes all changes from 1.7.0-dev.3 and the maintenance fixes introduced in 1.6.7.

### Fixed

- Rip mode `[B]` no longer reports a match when neither read could recover the audio. Such a track is
  logged as "NOT VERIFIED", with the number of sectors replaced by silence, as is a track that was not
  read to its end. The log summary counts matching, differing and unverified tracks. The files of an
  unverified track are not offered as replacements for CD tracks in the playlist.
- Unreadable audio is written as silence in every rip mode. Previously, unrelated data could reach the
  file when a drive returned less than requested but reported success, or could not read the sector
  after a track that some drives need for their read offset.
- The end of a finished station recording is reported consistently during playback. For a few
  milliseconds, the stream could be reported as both ended and playing.
- Files in the Linux archive have standard permissions, as in 1.6.6 and later.

## [1.7.0-dev.3] - Development, unreleased

Introduces non-destructive CD management: loading a CD no longer replaces the playlist.

### Added

- Separate CD and playlist views. Loading a CD leaves the playlist, queue and current playback intact.
  The header identifies the active view, and `F4` switches between them. Each view has its own cursor
  and scroll position. Previously, loading a CD cleared the playlist and stopped playback, and could
  leave an empty playlist in the saved session.
- Independent CD playback. `n`, `p`, shuffle and repeat stay within the CD while it plays, and the queue
  waits. When the CD ends, playback stops, and `Space` resumes what the CD interrupted at its previous
  position. Nothing starts automatically after an eject.
- CD tracks in the playlist. In the CD view, `a` adds the current track, the selected tracks or the
  whole CD, or replaces the playlist with the CD after a second confirmation. On a drive in `[Drives]`,
  `a` adds the whole CD. CD tracks can be moved, sorted and shuffled with files and stations, and are
  saved with the session. Each entry is tied to its disc: when that disc is unavailable, the entry is
  marked `[no disc]` and skipped, and another CD is never played in its place. It becomes playable again
  when the disc is found in any drive.
- After a rip, RE-MOCT can replace the CD tracks in the playlist with the ripped files. It asks first,
  and includes only tracks that were read completely and whose files exist and are readable.
- `cd_preserve_playlist` setting, enabled by default, including after an update. Set it to `0` or press
  `F9` to restore the previous behavior, in which loading a CD replaces the playlist. A change takes
  effect the next time a CD is loaded.

### Changed

- Playback continues during ripping and disc lookup. Only a CD playing from the same drive stops.
- Linux: the row for a hidden first track is now shown.

### Fixed

- Linux: CD playback advances to the next track instead of stopping after each one.
- A queued CD track plays from the disc it was queued from. Previously, after a disc change, the same
  track number was played from the new disc.
- Rip mode `[B]` now compares the audio of its two reads. In all earlier versions it compared two
  checksums that this mode does not calculate, so the log always reported "passes identical". The
  closing message now gives the number of tracks that differ. The ripped files were not affected, only
  the verdict: treat an earlier `[B]` rip as having been read once.
- A new rip can start after a previous one was refused.
- Linux: `notify-send` no longer writes errors to the screen when no notification service is available.

## [1.7.0-dev.2] - Development, unreleased

Fixes five defects that are also present in 1.6.5.

### Fixed

- CD tracks play to the end. Approximately the last 1.3 seconds of each track were cut off because the
  end was signaled when the drive had read the last sector, not when it had been heard. The defect was
  most noticeable on live albums, since many other tracks end in silence.
- CD tracks are no longer occasionally skipped at a track change. A track that had just started could
  also be treated as finished.
- System media controls show title and artist without a Last.fm, ListenBrainz or Discord account.
- `os_media_control=0` no longer leaves an empty, non-functional entry in the system's list of players.
- Linux: a terminal that stops accepting output, such as a stalled remote session or an unread
  multiplexer, no longer interrupts playback. Track changes, play counts and media keys continue to
  work, and the display catches up when the terminal responds again.

## [1.7.0-dev.1] - Development, unreleased

Introduces cue sheet support: an album stored as a single audio file plays track by track. This is a
development candidate, with no release tag, package or download.

### Added

- Cue sheets open as albums. `.cue` files are listed in the folder browser, and `Enter` shows their
  tracks and lengths. Within a sheet, `Enter` plays a track, `a` adds it to the playlist, `q` queues it,
  `*` marks it as a favorite, and `..` or `Left` returns to the folder. `a` on the `.cue` row adds the
  whole album. FLAC and WavPack files with an embedded cue sheet open the same way.
- Cue tracks behave as ordinary tracks. Each has its own title, artist, length and position, and can be
  seeked, repeated and shuffled. Cue tracks are kept in saved playlists, the restored session,
  `[Recent]` and `[FAVs]`, and are scrobbled and shown in system media controls under their own names.
  They use the cover of the album file.
- Consecutive tracks in one file play without a gap. The file is not reopened and no seek takes place at
  the boundary, so the samples match a continuous decode of the whole file. Boundaries are
  sample-accurate, including for files that are not 44.1 kHz. If a crossfade is set, these tracks
  crossfade like any others.
- Legacy cue sheet encodings. UTF-8 and UTF-16 are recognized. Without a byte order mark, RE-MOCT
  distinguishes Shift_JIS, GBK, Big5, EUC-KR, Windows-1251 and Windows-1252 heuristically. Set
  `cue_encoding` in `remoct.conf` if the detection is wrong.
- Hidden audio before track 1 is offered as track `00` when it is longer than five seconds, or when the
  sheet stores it in a separate file, as RE-MOCT CD rips do.
- Track extraction from album files. `x` on a cue track, or on marked tracks, writes `NN - Title` files
  beside the sheet, with the sheet's titles as tags and the album file's cover. Conversion of a CD image
  to FLAC, WavPack or WAV preserves the album's samples.
- `[Library]` lists the individual tracks of a single-file album that has a cue sheet beside it. Sheets
  that refer to files that are already separate tracks, such as those created by RE-MOCT CD rips, do not
  change the library.
- `cue_hide_sources` setting in `remoct.conf`, off by default. When enabled, the browser hides audio
  files represented by a cue sheet, and adding a folder adds the sheet's tracks in their place.

### Notes

- Cue sheets can refer only to audio files in their own folder or below it. A path that leads elsewhere
  is reduced to its file name, internet addresses are refused, and a sheet never causes a download. See
  `docs/cue.md` for details and the supported syntax.
- `PREGAP` and `POSTGAP` describe silence that is not in the file. RE-MOCT reads these commands but does
  not add the silence.
- When a crossfade is set, or the next track does not directly follow in the same file, the next track
  opens on its own decoder, as any other file does.
- CD ripping is unchanged. Ripping a disc to a single file with a cue sheet is not supported.

### Limitations

- The tags of a cue track cannot be edited, because the tags of the album file describe the whole album.
- Lyrics files are not looked up for cue tracks.

## [1.6.10] - 2026-12-30

Maintenance release. Corrects keys over PuTTY, `screen` and `tmux` that triggered other shortcuts, CD
seeking, two radio faults, and faults at the change from one track to the next.

### Fixed

- **A key that the terminal type does not describe no longer triggers shortcuts.** RE-MOCT read each
  character of such a key as a shortcut. This affected, for example, `Ctrl+Right` over PuTTY and in
  `screen`, which cleared the playlist and stopped playback. These keys now do nothing.
- **`Home` and `End` work over PuTTY.** Previously, they moved the playback position back, as did
  `Ctrl+Left`.
- **`F2` and `F3` work over PuTTY with its default keyboard settings.** Previously, the keys `F1` to `F4`
  closed a pane, moved the playback position back or reloaded the theme. The PuTTY settings "Linux",
  "VT400", "Xterm R6" and "Xterm 216+" also work.
- `Alt` with a letter acts as `Esc` only. Previously, the letter also triggered its shortcut, and `Alt+C`
  cleared the playlist.
- A CD seek moves by the distance shown. Previously, it went up to 1.6 seconds too far forward, and the
  position display was ahead of the audio by the same amount.
- Choosing a position on a CD in the media controls of the desktop goes to that position. Previously, the
  jump was measured from the position in the last file and ended in the wrong place.
- The media controls of the desktop show "stopped" after a file or station that has no title. Previously, they
  continued to show playback.
- While a file without an artist tag plays, the media controls of the desktop no longer show the title of
  the previous track.
- Seeking on a CD, or starting another CD track, silences the previous position immediately. Previously,
  it could be heard until the drive had finished its current read, and occasionally up to 2.7 seconds of
  it followed.
- When a drive returns less audio than requested during CD playback, the missing part is played as silence.
  Previously, audio from an earlier read could be repeated.
- A station that connects late no longer replaces a file or CD that was started in the meantime, and no
  longer starts after playback was stopped.
- On Windows, a radio segment that was cut off during the transfer is requested again. Previously, the
  part that had arrived was taken for the whole segment.
- **Changing the playlist or the queue at the moment of a track change is safe.** Previously, the prepared
  track could be released while it was still being read, which could end the program or leave playback
  silent.
- Two changes to the equalizer in quick succession both take effect. Previously, the second could be ignored
  until the next change.
- The BPM of a CD track is no longer calculated from two positions when a seek or a track change occurs at
  the moment of the analysis.
- The playback position and the samples for the spectrum are passed between threads safely.

### Limitations

- With the PuTTY setting "SCO" the function keys have no effect, and with "VT100+" only `F1` to `F4` do.
  Their other sequences have a different meaning in other terminals.
- The ARM packages of this version are tested in emulation only. 1.6.8 was tested on a Raspberry Pi 4.

## [1.6.9] - 2026-12-28

Maintenance release. Corrects the volume of CD and radio playback, CD metadata lookup, the BPM of CDs,
and bit-perfect mode on devices that accept the requested format.

### Changed

- **CDs and radio are louder at the same volume setting below 100%.** They now play at the level shown,
  as files always have. At 50% the difference is 6 dB, at 25% it is 12 dB. At 100% nothing changes, and
  above 100% they are quieter than before.
- **CD metadata lookup repeats a failed request by itself.** If MusicBrainz is busy, does not answer or
  sends an incomplete answer, `Ctrl+R` tries up to three times within about 20 seconds. The header shows
  the attempt, for example `[MB 2/3...]`. A disc that MusicBrainz does not know is asked for only once.

### Fixed

- The volume setting is applied once during CD and radio playback. Previously, it was applied twice: 50%
  resulted in 25%, and 200% in 400%.
- `bit_perfect=1` no longer stops the program from responding when the output device accepts exactly the
  requested format. This affected versions 1.6.2 to 1.6.8. The setting is off by default.
- In bit-perfect mode, the status line shows `=` only for 44.1 kHz files played at 100% volume without
  equalizer, ReplayGain or balance. In all other cases it shows what changes the audio, such as `-> dsp`.
- A busy MusicBrainz server is no longer reported as `Disc not found`. The messages now distinguish an
  unknown disc from a temporary failure.
- Metadata is only applied to the disc it was requested for, also when the disc changes during the lookup.
- Metadata that arrives after playback was stopped is kept. Previously, it was discarded when the CD was
  played again.
- A CD that is loaded again from `[Drives]` keeps its titles. Previously, `Ctrl+R` reported `same release
  as before` and the tracks stayed untitled.
- Discs with a track titled `error` are found.
- Ejecting or changing a disc no longer waits for a lookup in progress.
- The BPM of a CD track is determined once. Previously, the analysis was repeated continuously, and the
  value of the previous track or position could remain for up to 20 seconds.
- A file played directly after a CD shows its own BPM. Previously, it could show that of the CD.

### Notes

- To keep the previous loudness of CDs and radio, multiply the old setting by itself: 50% becomes 25%,
  70% becomes 49%. The volume of files is unchanged.
- The spectrum display no longer depends on the volume during CD and radio playback, as with files.
- Recordings and rips are not affected. They never contained the volume setting.
- The daily log contains one `[mb]` line for each metadata request, with its result and duration.

### Limitations

- On Linux, `=` can also appear when the output is a sound server that converts the audio later.
- Files with other sample rates are converted to 44.1 kHz before playback, as before.
- The ARM packages of this version are tested in emulation only. 1.6.8 was tested on a Raspberry Pi 4.

## [1.6.8] - 2026-12-27

Maintenance release. Adds Linux packages for ARM, including the Raspberry Pi, and corrects the handling
of audio files larger than 2 GB.

### Added

- Linux packages for ARM64 (`linux-aarch64`) and 32-bit ARM (`linux-armhf`, ARMv7), beside x86_64. All
  are built for Debian 13. The ARM64 package is tested on a Raspberry Pi 4, the 32-bit package in
  emulation only.

### Changed

- AAC, M4A, Opus, Ogg Vorbis and WavPack files larger than 256 MB are read from disk during playback
  instead of being loaded into memory.
- The title bar, `--version` and the About screen show the platform and architecture of the build, for
  example `v1.6.8-linux-arm64`. Previously, they showed only the platform.

### Fixed

- 32-bit Linux: the duration of WAV files larger than 2 GB is reported correctly, and tags in files of
  that size are read and written at the correct position.
- RF64 and BW64 files, the WAV formats for more than 4 GB, report the correct duration.
- Converting to WAV writes an RF64 file when the audio exceeds 4 GB. Previously, the file stated an
  incorrect size.
- M4A files longer than 27 hours state the correct duration.
- The duration of raw AAC files is shown during playback.
- Damaged or unsupported Ogg, MP4 and WavPack files are rejected immediately. Previously, they could be
  searched for MP3 audio and played as noise.
- Windows: opening an Ogg Vorbis file larger than 2 GB no longer stops the program from responding.

### Limitations

- Ogg Vorbis files larger than 2 GB cannot be played on Windows or 32-bit Linux.
- Tags cannot be written to RF64 or BW64 files.
- M4A output is limited to 4 GB.

## [1.6.7] - 2026-12-27

Maintenance release. Corrects the verification performed by rip mode `[B]`.

### Fixed

- Rip mode `[B]` (Local 2-pass) now compares the audio of its two reads, and the log records the CRC32
  of each. In all versions up to 1.6.6, this mode compared two checksums that it does not calculate.
  Both were always zero, so the log reported "OK (passes identical)" for every track, regardless of what
  the drive had returned.
- Rip mode `[B]` no longer reports a match when neither read could recover the audio. Such a track is
  logged as "NOT VERIFIED", with the number of sectors replaced by silence, as is a track that was not
  read to its end. The log summary counts matching, differing and unverified tracks, and the closing
  message gives the number of tracks that differed or were not verified.
- Unreadable audio is written as silence in every rip mode. Previously, unrelated data could reach the
  file when a drive returned less than requested but reported success, or could not read the sector
  after a track that some drives need for their read offset.

### Notes

- **Existing `[B]` rips:** the files contain the audio from the first read, as with `[Y]`. The defect
  affected the check and not the audio, so it gives no reason to assume that the files are damaged.
  However, the "passes identical" line in those logs is not evidence of a match, and tracks that
  differed on the second read were not reported. To verify a disc, rip it again with 1.6.7, or use `[A]`
  if the disc is in the AccurateRip database. Modes `[A]` and `[C]` were not affected.

## [1.6.6] - 2026-12-26

Maintenance release with fixes only.

### Fixed

- CD tracks play to the end. Approximately the last 1.3 seconds of each track were cut off because the
  end was signaled when the drive had read the last sector, not when it had been heard. The defect was
  most noticeable on live albums, since many other tracks end in silence.
- CD tracks are no longer occasionally skipped at a track change. A track that had just started could
  also be treated as finished.
- System media controls show title and artist without a Last.fm, ListenBrainz or Discord account.
- `os_media_control=0` no longer leaves an empty, non-functional entry in the system's list of players.
- Linux: a terminal that stops accepting output, such as a stalled remote session or an unread
  multiplexer, no longer interrupts playback. Track changes, play counts and media keys continue to
  work, and the display catches up when the terminal responds again.
- Files in the Linux archive have standard permissions. When root unpacked the 1.6.5 archive, every user
  of the system could write to its files. The packaging script now stops if its working folder does not
  preserve permissions.

## [1.6.5] - 2026-12-24

Expands internet radio support, shows the actual stream format, and improves recovery from dropped
connections.

### Added

- Ogg and FLAC radio streams: Vorbis, Opus, FLAC, and FLAC in Ogg, including stations that begin a new
  logical stream for each song. Titles from these streams are shown. Unsupported codecs, such as Speex,
  are named in the error message.
- Broader HLS support: MPEG-TS and fragmented MP4 segments, byte ranges, separate audio renditions, and
  AES-128 encryption with a key that the station provides to every listener. Stations that require a
  license are reported as protected and are not attempted.
- xHE-AAC (mono and stereo) and Opus (up to eight channels) in fragmented MP4, using the decoders already
  included in RE-MOCT. These streams can be recorded as Opus, MP3 or M4A.
- Finished HLS recordings play from beginning to end and resume at the same position after an
  interruption. Previously, playback started near the end, as for a live station.
- Linux: completion of incomplete HTTPS certificate chains. When a server omits an intermediate
  certificate, RE-MOCT retrieves it, as Windows often does. The completed chain is validated in full: it
  must lead to a root certificate trusted by the system, match the host name and be within its validity
  dates. Expired, forged or mismatched certificates are still refused, and the system certificate store
  is not modified.
- The information panel (`i`) shows the station number and its source, such as "iHeartRadio 4366", or
  the Radio Browser ID for a station started from a search in the same session.
- The radio line shows the protocol, format, sample rate, channels and bitrate. Format, sample rate and
  channels are read from the audio, not from the server's description. The server's bitrate is shown
  while the audio agrees with it. Otherwise, a measured value is shown, marked with `~`.

### Changed

- Station formats are detected from the audio. Stations that label AAC as MP3, or the reverse, were
  previously silent. RE-MOCT also follows format changes during a stream and after a reconnect.
- A station that cannot be played now stops and reports the reason instead of buffering indefinitely.
  Certificate errors distinguish between expired, mismatched, untrusted and revoked certificates, and
  issuers that could not be found.
- "Copy as broadcast" reports when it is unavailable. Ogg and FLAC stations can be recorded as Opus, MP3
  or M4A. A new file begins when a station changes its sample rate or switches between AAC and MP3.

### Fixed

- Accented letters in titles from older stations are converted correctly from the Windows and Latin-1
  character sets. Titles that cannot be decoded are not scrobbled.
- Windows: stations with a `#` in their address now play. RE-MOCT sent the fragment to the server, and
  many servers refused the request.
- A sample rate change within an MP3 stream no longer loses about one second of audio.
- Old audio no longer returns after a reconnect. The network and audio threads could both move the read
  position of the buffer.
- A missing HLS segment is skipped instead of restarting the connection.
- The end of a recording no longer replaces an earlier partial recording of the same song. A new
  "(partial)" file could overwrite the existing one.
- Fixed three radio-related crashes: a title with invalid UTF-8 sent to ListenBrainz, an empty field in
  iHeartRadio station data, and an MP3 station that dropped and did not answer the first reconnect.
- Fixed a crash when the window was narrowed below about 60 columns with the information panel (`i`)
  open.
- iHeartRadio stations saved with a direct address show song titles instead of raw attribute lists.
- The final seconds of a stream that ends are played.
- Discord no longer keeps the cover of an iHeartRadio song after a change to a station without one.
- Linux: iHeartRadio titles change when the new song is heard. The intended delay applied only on
  Windows.
- Fixed a possible crash when changing stations while an iHeartRadio station opened a second connection
  for a break.
- Linux: a certificate refused after a redirect is reported as a certificate error, not as an
  incomplete response.

### Limitations

- Dolby audio (AC-3, E-AC-3), Speex, and xHE-AAC with more than two channels are identified but not
  played.
- Seeking within a finished HLS recording is not supported, and a requested starting point
  (`EXT-X-START`) is ignored.
- Certificate chain completion on Linux requires a plain web address for the issuer in the certificate
  and does not work through a proxy. A station whose issuer cannot be found is refused.
- Certificate revocation is detected on Windows only.
- When a station ends its HLS stream and later restarts it, RE-MOCT stops and reports this. The station
  must be started again manually.

## [1.6.4] - 2026-12-23

Maintenance release with improved radio titles, Unicode tag editing, more accurate MP3 seeking and a
complete help pane.

### Added

- Prebuilt Linux package for x86_64, built and tested on Debian 13 (Trixie). The included `INSTALL.txt`
  lists the required packages.

### Changed

- The `?` help pane lists every key, grouped by task. `Ctrl+Q` and the shuffle, chapter, podcast, CD,
  rip and equalizer keys were missing, and several keys were under the wrong heading. Long lines now wrap.
- New application icon, based on the pixel-art disc from re-moct.app and rendered for every size that
  Windows uses. The radio artwork logo is unchanged. Linux installations now add a menu entry with the
  same icon.
- Updated miniaudio from 0.11.25 to 0.11.26. On Linux with PulseAudio, audio is now passed in the
  player's own format and converted by the sound server.

### Fixed

- Song titles are shown for HLS stations that send them in a second ID3 tag. RE-MOCT read only the first
  tag, which is normally a timestamp, so no title was shown, scrobbled or used for recorded tracks. All
  leading tags are now read. A complete title and artist takes precedence over a partial one, and a
  single stray "LIVE" no longer replaces the current song: two in a row are required to end a track.
- Radio titles are always valid text. Damaged or unusual encodings could put invalid characters into
  titles, scrobbles and file names.
- The saved iHeart station list is protected against simultaneous use by two programs. With a second
  RE-MOCT or SniffIHeartRadio running, entries could be lost, or a partly written file could be read and
  replaced by a new one without the custom names.
  RE-MOCT now uses the same lock as SniffIHeartRadio, replaces the file in one step and keeps a copy of
  any file that it cannot read.
- Now-playing information works for stations saved by old versions of SniffIHeartRadio, whose entries
  pointed to an address that RE-MOCT cannot read.
- The volume is no longer cut off at the right edge of the player bar. When space is limited, BPM,
  channels, sample rate and bitrate are removed first, in that order.
- The tag editor accepts every letter. `i`, `v`, `j` and `k` triggered other actions instead of being
  typed, and `i` and `v` discarded the edit. Found and first fixed by Ron Moore (quizno50) in #95.
- The tag editor, go-to box and release search box accept Japanese, Cyrillic, accented and other
  non-ASCII text. Backspace now removes a whole character instead of one byte, which could save a damaged
  tag. Left, Right, Home, End and Del now work in the tag editor.
- Saving tags changes only the edited fields.
- Combining marks no longer misalign lines. Kana and other letters with separate marks were counted as
  too wide, and titles could be cut between a letter and its mark. Character widths follow Unicode 15.1.
- MP3 seeking is accurate. In some files a seek was off by a fraction of a second or stopped just short
  of the end, and files with two leading tags could decode incorrectly. Fixed in miniaudio 0.11.26.
- Builds find TagLib outside the standard library path. Thanks to Ron Moore, #95.
- The Windows build links with current MSYS2 packages. LAME 4 and TagLib 2.3 require two additional
  libraries when linked statically.

### Limitations

None of these issues was introduced in 1.6.4.

- Windows: disconnecting the only active audio output during playback may end the program. This is a
  miniaudio defect ([#1194](https://github.com/mackron/miniaudio/issues/1194)), fixed there but not yet
  included in a miniaudio release.
- Windows: closing the window with its X button does not save settings. `Ctrl+Q` does.
- Windows: with `wingui_font` set to MS Gothic, a wide character directly after a narrow one can be cut
  off, and accents stored as separate characters are drawn beside their letter.
- Seeking in a malformed FLAC file can make miniaudio calculate an invalid position
  ([#1193](https://github.com/mackron/miniaudio/issues/1193)). The report describes no crash. The effect
  on RE-MOCT has not been assessed.

## [1.6.3] - 2026-10-17

Improves the reliability of radio station search and corrects the rip messages and third-party notices.

### Changed

- The rip status line and rip log use plain hyphens. The C2 line and the drive and pressing offset notes
  previously used a longer dash. This is the only difference to consider when searching older logs for
  these lines.
- `THIRD-PARTY-NOTICES.md` describes how each library is linked on both platforms. The Windows release is
  one static executable, but TagLib, LAME and the codecs were still described as separate DLLs. The
  notices now also cover PDCursesMod, the GCC runtime and winpthreads, state that FDK AAC also encodes
  M4A, and explain how the relinking terms of the LGPL are met: the complete source is public at every
  tag, and `BUILD.md` gives the exact configure line used for the release. The `licenses/` folder in the
  Windows zip now contains the LGPL 2.1 text that applies to TagLib and LAME, instead of version 3, and
  the upstream license files of the included libraries.

### Fixed

- Radio station search no longer depends on a single server. `[Radio]` search tried three
  radio-browser.info servers in turn, two of which have been retired. RE-MOCT now falls back to the
  directory's own address to find the servers that are currently running. Saved stations and playback
  were not affected.

## [1.6.2] - 2026-08-15

Adds output resampling information and optional bit-perfect playback, extends cover selection, and
improves the handling of dropped radio streams.

### Added

- Cover selection for discs without a Cover Art Archive entry. The picker previously had no images to
  show for these discs, and did not open for discs identified through Discogs. It now falls back to the
  two searches that the ripper uses. Each row shows the album, the number of tracks, and the year and
  country where available, with the disc's own track count above the list. Rows are marked `[iT]` or
  `[dz]` by source, and the automatic choice is starred. A selection is previewed before anything is
  written.
- The most-played track in the playlist shimmers. Tied tracks all shimmer. In Classic mode the row pulses
  in brightness, and in Awesome mode individual characters twinkle in the palette's colors. Nothing
  shimmers when no track has been played or when every track is tied. Radio stations and CD tracks have no
  play counts. Audiobooks are excluded because resuming a book counts as a play.
- Resampling indicator. When the output device runs at a different rate from the track, the status line
  shows both, for example `44.1 kHz -> 48`. The conversion itself is not new, and playback is unchanged.
  The result depends on the output device: of two development machines, one resampled 44.1 kHz files and
  the other 48 kHz files. No indicator means that the rates match. It does not rule out a conversion of
  sample format or channel count.
- Optional bit-perfect playback on Windows and Linux: `bit_perfect=1` in `remoct.conf`, off by default,
  with no key or menu entry. RE-MOCT requests exclusive control of the output and passes on the samples
  of lossless files (FLAC, WavPack, WAV) unchanged. Lossy files, radio and CDs are excluded. RE-MOCT
  compares the actual device configuration with the requested one. If they differ, as on hardware that
  does not support the track's rate, it releases the device, plays normally and shows this in the status
  line. `=` appears only when the output is unaltered, and `-> dsp` when the equalizer, ReplayGain or
  balance control changes the samples.
- The About screen (`A`) shows the project addresses, `github.com/RadMageIRL/re-moct` and `re-moct.app`,
  and the license. They are written without `https://`, for reading and typing in a terminal.

### Changed

- Line endings are defined by the repository instead of by the configuration of each clone, which avoids
  misleading whole-file differences between machines.
- Removed three unused counters left by unfinished features, which returns the compiler warning count to
  its level before the last toolchain upgrade.

### Fixed

- A radio stream that cannot reconnect now stops and reports the reason. After ten failed attempts,
  RE-MOCT gave up but kept showing `[BUFFERING]`. A recording in progress is now finalized as well.
- Short network drops are usually inaudible. RE-MOCT now plays the audio that it has already buffered
  while it reconnects, instead of discarding it at the first sign of a problem. `[BUFFERING]` appears
  only when the buffer is empty.
- Reconnecting no longer replays the last few seconds of buffered audio before returning to the live
  stream.
- The About screen names PDCursesMod on Windows, which replaced ncurses there in 1.6.1. RE-MOCT includes
  its own PDCursesMod patches, one of which has been contributed upstream.
- The rip log no longer reports `C2 support : no` on Windows. RE-MOCT cannot make this request through the
  interface that Windows provides, so the answer did not describe the drive. The log now says
  `C2 support : not queried` and names the platform as the reason. Disc reading is unchanged, as is the
  wording on Linux, where the request is made.
- The radio scanner uses a single Classic color in Classic mode instead of four colors from the spectrum
  analyzer. Its speed and shape, and its appearance in Awesome mode, are unchanged.

## [1.6.1] - 2026-08-08

Adds release, disc and cover selection for CDs, and corrects the display and scrobbling of non-ASCII
text.

### Added

- Disc numbers in ripped files. FLAC, MP3, Opus, WavPack and M4A files carry the disc number and disc
  total in the standard fields of their format. WAV has no such field. A hidden track before track 1
  carries the same disc number as the tracks beside it. Single-disc albums are written as disc 1 of 1, so
  that a blank field means only that the file was not ripped by this version. Existing files are not
  changed.
- Release selection. When a disc ID matches more than one MusicBrainz release, RE-MOCT lists the releases
  with their year, edition note and disc number, or `?` if the disc cannot be determined. Previously, the
  first match was used without notice. A single match is still applied immediately.
- Disc selection. If the chosen release contains several discs with the same number of tracks, RE-MOCT
  asks which one is loaded and lists the first track of each. The choice is recorded in `disc.json` as
  chosen instead of guessed. Escape leaves everything unchanged.
- `F5` reopens the release and disc selection without another network request, with the cursor on the
  current choice. After a `Ctrl+F` search, the list still shows the releases matched by the disc and names
  the release in use.
- Cover preview and selection before a rip. The rip screen shows the artwork as a picture, and `P` lists
  the images that the archive holds for the release, including artwork for individual discs. Choosing an
  image changes only the cover. The list is requested only when opened. Rows show the uploader's
  description, because the archive records no image sizes, its type labels are unreliable, and images are
  not linked to a particular disc. The preview is omitted on narrow windows, with a message. `F5` on this
  screen reopens the release list.
- Linux: `Ctrl+F` metadata search, previously limited to Windows.

### Changed

- The rip confirmation screen shows the release, year and disc, such as `Disc 3 of 7`, before anything is
  written, or states that the disc could not be determined. The line shown when a rip starts names the
  actual destination folder. The choice of disc is unchanged.
- The header shows artist, album, year and, for multi-disc sets, the disc number after both `Ctrl+R` and
  `Ctrl+F`. `Ctrl+R` previously omitted the artist.
- Live stream recordings are named from the station's original title, so Japanese titles produce Japanese
  file names. Characters that are not allowed in file names are still replaced, as in CD rips.
- The `Disc N tracks` line on the rip confirmation screen now reads `Tracks N`.

### Fixed

- A rip reports when the disc of a set could not be determined. RE-MOCT identifies the disc by its track
  count and falls back to disc 1 if no disc or more than one matches. This was not stated anywhere, and
  could apply titles from the wrong disc, as with *Mellon Collie and the Infinite Sadness*, whose two
  discs have the same track count. The fallback is unchanged, but the log, `disc.json` and the screen now
  state it and give the reason. Every rip log contains a `Disc :` line.
- A repeated `Ctrl+R` reports `same release as before (4 candidates). F5 to choose.` when nothing changed,
  and no longer discards a disc that was chosen manually.
- Scrobbles, the Windows media card and Discord use the same disc as the playlist and header. They
  previously ignored a manually chosen disc, and could match a new disc against the metadata of the
  previous album.
- Metadata from a previous disc is discarded, with a message, when the disc changes. A disc swapped while
  playback was stopped could previously be matched against the old album and ripped under its name.
  Reinserting the same disc keeps its metadata, including a manually chosen release.
- Tracks are not scrobbled while the disc is only a guess, because scrobbles are permanent. RE-MOCT
  explains this and starts scrobbling once a disc is chosen. The Windows media card and Discord show the
  same titles as the screen. Discs that are identified normally are not affected.
- Japanese, Chinese, Korean, Greek and Cyrillic text is shown as written instead of as `?` characters.
  Handling no longer depends on the number of bytes in a character. On Windows, the font must contain the
  characters: the bundled JetBrains Mono covers Latin, Greek and Cyrillic, and `wingui_font` can select a
  font for Chinese, Japanese or Korean. On Linux, the terminal's font applies.
- Accented letters keep their accents, for example `Müller` and `café`. A fixed list of seventeen letters
  previously removed some accents and left others. Existing libraries may look different the first time
  this version runs, but no files are changed.
- Last.fm, ListenBrainz, the Windows media card and Discord Rich Presence receive the original title
  instead of the simplified screen text, for files and radio. All three ways in which a station can
  announce a song now behave the same.
- The tag editor (`Ctrl+E`) starts from the tags stored in the file. Saving an unchanged field could
  previously store simplified text, such as `cafe` for `café`.
- Windows: resizing the window no longer crashes the program when Japanese, Chinese or Korean text is on
  screen. The crash required a window wider than 89 characters and a double-width character on the boundary
  between two drawing sections. The cause was a defect in the bundled PDCursesMod, fixed in
  `lib/pdcursesmod/pdcurses/refresh.c`, documented in that folder's `VENDOR.md` and reported upstream.
- Windows: the display no longer freezes while the window is moved. RE-MOCT relied on a timer that Windows
  does not deliver during a continuous drag, and now repaints from the window movement messages. During the
  drag, only the top line, progress bar and spectrum are updated. Scrolling names and the track highlight
  update when it ends.

### Notes

- A release chosen by name with `Ctrl+F` is used as given, and its track list is not checked against the
  disc. This allows a wrong automatic match to be corrected, but a release with a different track order
  produces wrong titles.
- Curly quotes, dashes, ellipses, bullets and special spaces are still converted to plain ASCII. For
  example, `Don’t` is shown as `Don't`.

### Limitations

- Windows: pressing the title bar without moving the mouse pauses the display for about half a second,
  while Windows waits for a possible double-click.

## [1.6.0] - 2026-07-27

Adds detection, playback and ripping of hidden tracks before track 1.

### Added

- Hidden tracks at the beginning of a CD (HTOA). A detected track is shown as row `00` above track 1, and
  the playlist header reports it as `+1 HTOA`, separately from the disc's track count. It plays, counts
  and appears in `[Recently Played]` like any other CD track, and is scrobbled under its own title after a
  MusicBrainz lookup (`Ctrl+R`).
- Ripping of hidden tracks. A hidden track is ripped only when marked with `u`, and is written as a
  separate file. Marking it together with every other track still produces a complete disc rip, including
  the cue sheet. The file is named after the track if MusicBrainz or Discogs knows its title, and
  otherwise after the album.

### Fixed

- Discogs metadata no longer shifts titles by one track on releases that list a hidden track at position
  `0`.

### Notes

- Hidden tracks are detected from the table of contents alone, without reading the disc, using the same
  five-second threshold as CUETools. A normal lead-in of a fraction of a second is not offered as a hidden
  track.
- AccurateRip and the CUETools database do not cover hidden tracks, so no verification tag is written for
  them. If parts could not be read, the log, `disc.json` and the status line state how much was replaced
  by silence.

## [1.5.0] - 2026-07-27

Adds a tag-based music library with collection-wide search, ripping of selected tracks, and a correction
to the start position of every ripped track.

### Added

**Library**
- `[Library]` section in the browser, listing the artists, albums and tracks in the music folder
  independently of its folder structure. The first visit reads all tags and shows its progress. Later
  visits open immediately, and only changed files are read again. Tracks are ordered by disc and track
  number, or by file name if untagged. The header shows the current artist and album, the left arrow and
  `[Back]` go up one level, and the cursor returns to the row it came from. Albums with the same name by
  different artists stay separate.
- The usual browser keys work on library tracks: `Enter` adds and plays, `a` adds, `q` queues, `*` marks
  as a favorite, `u` marks, `x` converts and `;` opens chapters. `a` on an album adds the whole album in
  its listed order and reports the number of tracks added. Tracks that are already in the playlist are
  not added again, and files missing since the last scan are reported. `\` searches the current list at
  every level.
- Collection search with `|`, from `[Library]` or the folder browser. Results narrow while typing and match
  title, artist, album, album artist, genre and file name. Every word of a query must match. Accents are
  ignored: `bjork` finds `BJÖRK`, `motley crue` finds `Mötley Crüe` and `dvorak` finds `Dvořák`. `Enter`,
  `a`, `q`, `*`, `u`, `x` and `;` work on results. `\` still searches only the current list.
- Additional library folders. `@` on a folder in the browser adds it to the library after a confirmation,
  or removes it if it was already added. Removing a folder never changes its files. Folders are remembered
  between runs. A folder that is already covered, or that contains an added folder, is refused with a
  message.
- Genre view with `g`, which narrows the artist list to one genre. Tags with several genres separated by
  `/` or `;` count under each of them, so `Pop / Rock` appears under both. Commas and hyphens do not
  separate genres, so `Folk, World, & Country` and `Hip-Hop` stay intact. Different spellings such as
  `Post Punk` and `Post-Punk` are listed as one genre under the more common spelling. Tracks without a
  genre remain available through artist, album and search. A second `g` returns to the previous list.
- Playback statistics with `%`: the most played tracks with their counts, then the tracks never played
  (the first 500, with the total), then back to the library.
- `F12` rescans the library from any level and keeps the current list. The library is never rescanned
  automatically.
- `Esc` cancels a running scan and leaves the existing index unchanged.
- `library` and `library_root` settings in `remoct.conf`. `library=0` removes the section from the browser
  and `[Drives]`. `library_root=` selects a folder other than the system music folder. The library is
  enabled by default and does no work until it is opened. An unreadable or missing folder is reported by
  name, with the reason, and a changed folder triggers one rescan.

**Ripping and tags**
- Ripping of selected tracks. With a CD open, `u` marks tracks in the playlist and `U` clears the marks.
  With no marks, the whole disc is ripped as before. The rip window shows the number of selected tracks,
  and marks are cleared when the disc changes. A partial rip writes per-track ReplayGain and the disc's
  table of contents, but no cue sheet or album gain, which would describe the whole disc. The log states
  what was omitted and why. CUETools verification covers a whole disc and is unavailable for partial rips.
- Tag editing for any file in the browser, including library albums, search results, folders, `[FAVs]`,
  `[Recent]` and `[Books]`: press `i`, then `e`. The library reflects changes immediately, without a
  rescan. A file that is playing must be stopped before it can be edited, read-only files are reported, and podcast episodes are
  excluded because a new download would discard the tags.

### Changed

- Marking with `u` and clearing marks with `U` are confirmed on the status line instead of by a
  notification.
- Tracks are added from `[Library]` without reading their tags again. The playlist shows the values from
  the last scan. `F12` updates them.
- Compilations are grouped under `Various Artists` instead of being split into one album per track artist.
  An album counts as a compilation if it has at least three different track artists and either no album artist or
  one such as `Various` or `Soundtrack`. Files are not changed.
- `[Library]` opens faster for large collections. For 100,000 tracks, building the artist list takes about
  3 ms instead of about 60 ms.
- The left arrow behaves like `[Back]` in every section: it goes up one level, or leaves the section and
  returns to the folder that was open before. Previously, it could return to a different folder, and
  skipped the show list in `[Podcasts]`. Every section header now shows how to leave the section.
- `[Drives]` has a `[Back]` row and can be left with the left arrow. Previously, there was no way back to
  the original folder.
- The `?` help pane covers `[Library]`.
- The browser's section rows, and the list of supported audio file types, are each defined in one place.

### Fixed

- **Ripped tracks and CD playback now start at the correct position.** Every track was read 150 sectors,
  exactly 2.00 seconds, too late. In every rip made by an earlier version, each track lacks its first two
  seconds and ends with the first two seconds of the next track, and the last track ends with two seconds
  of digital silence. RE-MOCT used the start time reported by the drive, which includes the standard
  two-second lead-in, as a read address, which does not.
  - AccurateRip did not detect the error because its checksum came from a separate, correctly positioned
    read. Verification now uses the audio that is written to the file.
  - In a comparison with dBpoweramp, all twelve tracks of a disc were byte-for-byte identical, and
    AccurateRip confirmed each at confidence 200. The AccurateRip, CUETools, CDDB and MusicBrainz disc IDs
    are unchanged.
  - **CDs ripped with an earlier version must be ripped again to obtain correct files.** The first two
    seconds of the first track and the last two seconds of the last track were never written, so existing
    rips cannot be repaired. No repair tool is planned.
- Rips that do not query AccurateRip no longer report that it failed. Modes `[C]` (CUETools), `[Y]` (Local)
  and `[B]` (Local 2-pass) recorded a network error or `no match`, and CUETools rips also wrote
  `ACCURATERIP: AR: network error` into the tags. The log now reads `not queried`, the summary counts these
  tracks separately, and no AccurateRip tag is written. `[A]` rips and the CUETools verdict are not
  affected.
- Split play counts are combined. A file opened through paths with different capitalization could have
  separate counts, so the number shown was too low, or the track appeared as never played. Stored counts
  are merged once, on the next start, without losing plays. Counts for deleted tracks and for tracks
  outside the library folders are kept. A backup is first written to `remoct.conf.statbak`, beside `remoct.conf`,
  and is never overwritten. To revert, quit RE-MOCT and rename the backup to `remoct.conf`.
- The track info pane (`i`) follows the highlighted row in every list instead of showing an unrelated
  playlist track. Rows that are not files, such as artists and folders, are identified as such.
- The browser always shows the highlighted row, including after returning to a section, changing levels,
  rescanning, searching, deleting an entry or making the terminal smaller.
- Saved stations in `[Radio]` play again after a station search. They could still be treated as search
  results, so `Enter` did nothing.
- The `[FAVs]` header names the correct key, `*`. It previously named `f`, which toggles ReplayGain.
- The first row in `[Recently Played]` is always labeled `[Back]`, including when the section is opened
  from `[Drives]`.
- Older playlists no longer close RE-MOCT. A `.m3u` or `.pls` file in the Windows ANSI encoding caused an
  unhandled error. Such lines are now converted to UTF-8, and unreadable lines are skipped and counted as
  missing. UTF-8 playlists are read as before.
- Windows: a file is no longer added twice when its paths differ only in capitalization. Playlists that
  contain such duplicates lose them on the next load. Different formats of a song remain separate entries,
  Linux paths remain case-sensitive, and the play queue still accepts repeated tracks.
- A library folder that is unavailable, such as one on an unplugged drive, is reported and skipped during a
  rescan. Its tracks were previously treated as deleted.
- The left arrow and `[Back]` no longer stop working after `%` followed by a `|` search.
- Changes to a folder on disk no longer close `[Library]`, `[Radio]`, `[Podcasts]`, `[FAVs]`, `[Recent]` or
  `[Books]`. The folder browser still refreshes.

### Notes

- Leaving `[Library]` from the genre list takes two presses of the left arrow, because each press goes back
  one step.

## [1.4.1] - 2026-07-25

Corrects scrobbling and Discord timing for repeated tracks, shortens installation from source, and
corrects the documentation.

### Changed

- `install.sh` builds only the player and its streaming plugin, which shortens the first installation. Use
  `--with-tests` to build the test programs as well, or `--tests-only` to build only them without
  installing anything. Direct CMake builds still include the tests.

### Fixed

- The Discord activity timer no longer restarts when a radio station changes the labeling of the current
  song, such as the position of a featured artist or the spacing. Artwork that arrives later updates the
  cover without affecting the timer.
- The Discord activity timer restarts when a track is replayed, whether by repeat-one, manually or from a
  CD.
- Replayed files and CD tracks are scrobbled again. Repeated plays of the same track were treated as
  already counted. Each pass must still reach the usual scrobbling threshold and has its own start time. A
  radio song that is relabeled during playback is still counted once.
- The README, website and privacy policy describe credential storage correctly. They still stated that
  scrobbling credentials were stored as plaintext. They now list the protected fields, explain that
  Windows uses DPAPI bound to the user account and that Linux uses obfuscation, not encryption, and name
  the fields that remain plaintext. Credential storage itself is unchanged.
- The configuration examples in the README and on the website come from an actual configuration file. The
  previous examples contained keys that do not exist: `repeat`, `crossfade_ms`, `theme`, `vol` and
  `eq_gains`. The website now also gives the correct configuration directories for Windows and Linux.
- The website states that CUETools verification requires network access, lists Opus, WavPack and M4A as rip
  formats, and includes the CUETools verdict and disc ID among the tags written by a rip.

## [1.4.0] - 2026-07-24

Adds podcasts, configurable crossfade, list search, an installer for Linux and protected storage of
credentials.

### Added

**Podcasts**
- `[Podcasts]` section in the browser. `a` subscribes to a feed by URL, and `/` searches the Podcast Index
  directory. `Enter` opens a feed or subscribes to a search result, and `d` or `Del` removes a feed.
  Episodes are listed newest first, with title, date and length. Subscriptions persist across restarts.
  Feeds are fetched in the background, and an invalid or unreachable feed is reported and changes nothing.
- Directory search uses a personal, free Podcast Index API key. On first use, RE-MOCT offers to open the
  signup page or to accept a key and secret, and shows the address on screen. The secret is protected like
  the Last.fm secret. A missing or wrong key, an incorrect system clock, a network failure or an empty
  result is reported on the status line and does not affect subscribing by URL. Shows that are already
  subscribed are identified and not duplicated.
- Episode playback. A selected episode is downloaded, with progress, and then played with full seeking,
  duration and embedded chapters. If another episode is downloading, RE-MOCT asks whether to wait or to
  interrupt that download, which restarts later.
- Resume positions and episode states (new, in progress, played) that persist across restarts. An episode
  that reaches its end is marked as played, and the next one does not start automatically. `y` toggles the
  played state without affecting the resume position or the downloaded file.
- Offline downloads. `Shift+D` queues up to five episodes, which download one at a time with their progress
  shown. A failed download is retried up to three times and then skipped. `d` or `Del` deletes a downloaded
  episode and keeps its resume position and played state.
- Chapters published by the feed, in addition to chapters embedded in the audio. `;` shows them even before
  an episode is downloaded. Starting playback at a chapter requires the downloaded episode. Chapters are
  saved with the download for offline use, and refreshed after a week or when the show moves them. Chapters
  in the audio file take precedence.
- Episode or show artwork in the art pane, cached for offline use. In `[Podcasts]`, the info pane follows
  the highlighted show or episode. Elsewhere, it follows the current track.

**Playback and search**
- Crossfade for queued tracks. Transitions to and between queued tracks now use the configured crossfade.
  Previously, only the return to the playlist did. Queueing a track during a running fade still causes a
  direct change.
- `\` searches the list in the focused pane, including every browser section and plain folders. Previously,
  it searched only the playlist. Matching is case-insensitive. One match is selected directly, and several
  open a list. If the underlying list changes while the results are open, the results close.
- PgUp, PgDn, Home and End in the `\` search results.

**Command line and installation**
- `remoct --version` and `remoct --help` (also `-V` and `-h`). Both exit without opening an audio device or
  taking over the terminal. Previously, every argument was treated as a file or folder.
- `install.sh` for building and installing from source on Linux. The default prefix is `/usr/local`, and
  elevation is requested only when needed. Options: `--prefix`, `--no-build` to install an existing build,
  `--link` to link to the build tree for development, and `--uninstall` to remove the installed files.

### Changed

- Crossfade is configurable and off by default. The `crossfade` key in `remoct.conf` sets its length in
  seconds, from 0 to 30. 0, a missing value or an invalid value disables it. The previous fixed two-second
  fade affected gapless albums. Set `crossfade=2` to restore it.
- CUETools rips record the verdict and the disc ID in every track, so that a rip can be checked again
  without the disc. The screen and the rip log state that the verdict covers the whole disc, unlike
  AccurateRip, which reports each track with a confidence count. The `[C]` menu entry no longer claims that
  no network is required. Only `[Y]` and `[B]` work offline.
- Next and previous both move through the playlist under repeat-one, which stays on for the new track.
  Previously, `n` replayed the current track while `p` moved back.
- Durations are shown as `H:MM:SS`, or `M:SS` below one hour. The Track Info pane now shows `3:12` instead
  of `192s`. Saved positions and playlist and cue files are unchanged.
- A `\` search without a match is reported on the status line, with the query and the list that was
  searched.
- Loading a podcast feed is shown on the status line until it completes.
- Messages about completed rips, ReplayGain scans and conversions stay visible for about five seconds.

### Fixed

- Chapter lists (`;`) work from the file browser, including `[Books]`, folders and downloaded podcast
  episodes. Selecting a chapter takes precedence over a saved resume position.
- Repeat-one works immediately after a restart. The restored mode was shown on screen but did not reach the
  audio engine until the repeat key was pressed.
- Repeat-one no longer mixes in the next track when crossfade is on.
- Queued tracks play while repeat-one is on. They could previously stay in the queue indefinitely.
- A queued track no longer repeats its first moment when it follows a track played at a changed speed.
- Playback stops at the end of the playlist when repeat is off. The player previously remained on the
  finished track as if it were still playing.
- System media controls show the correct duration for CDs, and the correct track titles for CDs without a
  MusicBrainz match. These CD tracks are still not scrobbled.
- Windows: system media controls show "RE-MOCT" instead of "Unknown app". RE-MOCT creates a Start menu
  shortcut with its application ID, and repairs it if the program has moved. A failure does not affect
  startup.
- The state and resume time of a podcast episode stay in place while a long title scrolls.
- System media controls and Discord Rich Presence show the cover of the podcast instead of an embedded
  picture or an unrelated album cover.
- `.m4b` podcast episodes no longer resume twice.

### Security

- The Last.fm shared secret, session key and authentication token, and the ListenBrainz token, are no longer
  stored as plaintext in `remoct.conf`. Windows encrypts them with DPAPI, bound to the user account. Linux
  obfuscates them with a key derived from the machine. The API key and usernames remain plaintext. This
  protects against casual disclosure through synchronized folders, backups, logs or screen sharing, but not
  against software that runs under the same user account.
- The four protected fields cannot be transferred to another machine or user account. Authenticate again
  there. Existing plaintext values continue to work and are protected on the next save.

## [1.3.1] - 2026-07-20

Refines iHeart re-pinning, adds playlist conversion and export, and fixes several interface issues.

### Added

- iHeart re-pin mode `live-edge` (`F6`). It returns to the live edge when playback falls behind during ad-free
  programming, such as a countdown or a long talk segment. It has no ad detection, so ads at the live edge are
  played. The effective buffer is smaller, which makes this mode more sensitive to a slow connection. A
  healthy stream never triggers it.
- Conversion of whole playlists in the convert dialog (`x`). `[4]` converts every file in the playlist pane,
  and `[5]` every file in the highlighted playlist file, with the same formats as `[1]` to `[3]`. Output is
  written beside each source file. Streams and CD tracks are skipped, and their number is shown.
- Playlist export with `Shift+S` to `.m3u`, `.m3u8`, `.pls` or `.xspf`, selected by the file extension. On a
  playlist file in the browser, `Shift+S` offers conversion to M3U8, PLS or XSPF without overwriting
  existing files, and `[S]` saves the playlist pane instead. Streams and CD tracks are skipped.

### Changed

- The `F6` re-pin modes are named after their triggers and require evidence of ads instead of duration alone:
  - `off` never re-pins.
  - `ad-escape` re-pins only on clear evidence, such as a paid spot ID or rapidly changing spots.
  - `hybrid`, the new default, also re-pins when the delayed section contains ad segments.
  - `timed` keeps the previous duration-based behavior, which rejoined the stream about every three minutes
    during long talk shows.
- An immediate re-pin at the start of an ad follows the same rules, so a discontinuity marker during a show no
  longer causes one.
- Saved `on` and `smart` settings become `hybrid`. The previous 35-second minimum of `on` is replaced by a
  minimum of about 2.5 minutes for all active modes.
- `F6` and `Ctrl+K` confirm changes on the status line. The mode indicator on the now-playing row was removed,
  and `F6` is listed in the `?` help pane.

### Fixed

- Windows: the spectrum and scrolling text continue to update while the window is moved by its title bar.
- Scrolling text and the spectrum continue to update while a dialog is open.
- Awesome mode: the spectrum aligns with the panes above it, without an empty slot at the right edge.
- The text cursor stays in the active input field.
- Linux: the save prompt and path completion in the go-to bar use `/` instead of a backslash.
- Closing a dialog or menu no longer leaves stray characters between the panes.

## [1.3.0] - 2026-07-18

Adds Opus, WavPack and Ogg Vorbis playback, additional rip formats, file conversion, stream recording and
system media controls.

### Added

**Playback**
- Opus playback (`.opus`) through libopus and libopusfile, with seeking, duration, tags and ReplayGain
  (`R128_TRACK_GAIN`, including the conversion from the -23 to the -18 LUFS reference). Opus files were
  previously listed but did not play.
- WavPack playback (`.wv`) through libwavpack for 16, 24 and 32-bit integer and float files at any sample
  rate, with a **WV** file type label. Hybrid files play at their lossy quality. `.wvc` correction files are
  not read.
- Ogg Vorbis playback (`.ogg`) through libvorbis and libvorbisfile, with seeking, duration, tags and
  ReplayGain. Ogg files were previously listed but did not play.
- BPM detection for `.opus`, `.wv` and `.ogg` files.
- System media controls. On Windows, title, artist and cover appear in the media overlay and on the lock
  screen, and media keys and the position slider control playback. On Linux, RE-MOCT provides the MPRIS
  interface for `playerctl` and desktop widgets. Covers come from the file, the station or an
  iTunes/Deezer search, with the RE-MOCT logo as a fallback. Enabled by default. Set `os_media_control=0`
  to disable.

**Ripping**
- Selectable rip formats: FLAC (1), MP3 (2), WAV (3), Opus (4), WavPack (5) and M4A (6), in any combination
  and from a single disc read. The dialog marks lossless formats with `*`, shows a summary of the output and
  requires at least one format. The selection lasts for the session. The `rip_formats` key sets the default.
- WAV output: untagged, bit-exact 16-bit PCM without cover art or ReplayGain.
- Opus output with tags, cover art and ReplayGain in Opus's R128 format. The `opus_bitrate` key sets the VBR
  bitrate, 128 kbps by default.
- WavPack output with APEv2 tags, cover art and ReplayGain. The `wavpack_mode` key accepts `fast`, `normal`
  (default), `high` and `very_high`.
- M4A output (AAC-LC in an MP4 container) for ripping, conversion and recording, using the included FDK-AAC
  encoder. VBR levels 1 to 5 (default 4), or CBR at 96, 128, 256 or 320 kbps. Rips and recordings have
  separate settings. Tags, AccurateRip results, ReplayGain and cover art are written as MP4 atoms.
- `flac_level` (0 to 8, default 5) and `mp3` (V0 to V9, default V0) keys. The defaults match the previous fixed
  settings.
- MP3 and Opus quality controls in the rip dialog and recording panel. Up and Down select a format, Left and
  Right change its value, and `M` switches between CBR and VBR. MP3 offers V0 to V9, or 96, 128, 256 and
  320 kbps. Opus offers the same bitrates in both modes.
- The rip log identifies lossless output as "lossless - verifiable master" and lossy output as "lossy -
  derived copy". AccurateRip and CTDB verify the disc read. Lossless files retain that audio exactly, while
  lossy files are encoded from it. A lossy-only rip is reported as having no verifiable master.

**Conversion and ReplayGain**
- Audio file conversion with `x` in the file browser, for one file, all audio files in a folder (without
  subfolders) or a marked selection. `u` marks a file and `U` clears all marks, which persist across folders.
  Formats and quality settings match those for ripping. Tags and embedded covers are preserved. Output is
  44.1 kHz, with a warning before a file with a higher rate is resampled. Existing files are never
  overwritten, and conversion runs in the background.
- Batch ReplayGain scan with `Ctrl+O` in the file browser. It writes track gain to FLAC, MP3, Opus, WavPack and
  M4A/M4B files with the same calculation as the ripper, in the background, with progress and cancellation.
  Tagged files are skipped unless a forced scan is selected, and WAV files are skipped. Album gain is not
  calculated. MP3 files tagged by earlier RE-MOCT versions are treated as untagged and rewritten in the
  standard form.

**Radio recording**
- Stream recording with `Ctrl+E` during radio playback, as Opus (default), MP3 or M4A. Files are split and
  tagged from the station's metadata and named "Artist - Title", or by station and time if the metadata is
  missing or unreadable. The first and last files of a session are marked as partial. Recordings are stored
  in `Music/re-moct/recordings/` by default. The `rec_dir`, `rec_format` and `rec_split` keys set the
  defaults. `[REC]` appears in the title bar. Recording ends cleanly when the stream stops, the station
  changes or RE-MOCT quits.
- Copy mode (`rec_format=copy`) saves the station's encoded audio without re-encoding, as `.mp3` or tagged
  `.m4a`, at the original sample rate and without ReplayGain. It requires a current streaming plugin.
- Separate recording quality settings, with defaults of Opus 96 kbps and MP3 V5.
- Cover art in recorded files, where available. A slow or failed lookup does not delay the recording.
- Split hold, which delays each cut to preserve the end of the previous song when metadata arrives early. The
  default is 1200 ms, set in the recording panel or with the `split_offset_ms` key.
- "Ad segments" option. Save (default) writes ads, station IDs and talk to an `ads/` subfolder. Discard omits
  them and shows how many were skipped. Titles that cannot be interpreted are always kept in the main folder.
- Recording continues while playback is paused, and playback rejoins the live broadcast afterward. This
  requires the updated streaming plugin. With an older plugin, the paused time is recorded as silence. The
  plugin interface remains compatible with existing plugins.

**iHeart and interface**
- `F6` selects the iHeart re-pin mode: `off` plays through ads, `on` re-pins during every long break, and
  `smart` re-pins only during long ad breaks. The mode persists across restarts and is independent of the
  `Ctrl+K` feed setting.
- The now-playing row shows the current iHeart feed and re-pin modes, such as "digital - smart", instead of a
  temporary `Ctrl+K` message.
- Home, End, PgUp and PgDn in the help pane, in addition to `j` and `k`.

### Changed

- The default iHeart re-pin mode is `smart`. Previously, RE-MOCT re-pinned during every long break.
- After an ad, a re-pin starts at the first segment of the song when a clear boundary is available, instead of
  a few segments behind the live edge.
- Copy moved from key 3 to key 4 in the recording panel: Opus (1), MP3 (2), M4A (3), Copy (4). For AAC stations,
  Copy avoids the re-encoding required for M4A.
- Opus files are decoded to floating point instead of 16-bit samples. ReplayGain behavior is unchanged.
- New dependencies: libopus, libopusfile, libopusenc, libwavpack and libvorbis, all BSD-3-Clause (see
  `THIRD-PARTY-NOTICES.md`). On Linux, MPRIS uses sd-bus from libsystemd (`libsystemd-dev`). Windows media
  control (SMTC) requires no additional package.
- The README and BUILD.md describe font selection: `wingui_font` on Windows, with a bundled JetBrains Mono Nerd
  Font as the default, and the terminal's font on Linux. They also cover the `Ctrl+N` icon toggle.
  `wingui_font` is now written to the configuration file, empty by default, with unchanged behavior.

### Fixed

- MP3 ReplayGain tags are applied during playback. MP3 files ripped by RE-MOCT previously played at full level
  and are now usually quieter, matching FLAC and Opus.
- MP3 ReplayGain and AccurateRip tags are written in the standard form that other players and CUETools can read.
  Existing files are not changed and remain readable in RE-MOCT.
- Recorded files keep the correct cover when split hold is on. The next song's cover could previously replace
  it before the file was written.
- Radio covers recover after an ad break or a temporary network failure. A failed lookup is retried after a
  delay instead of leaving the song without a cover for the rest of the session.
- Long station names no longer extend beyond the recording panel. They scroll within the field.

### Limitations

- Song boundaries in recordings depend on the station's metadata and are typically within 1 to 2 seconds of the
  actual change, so files can contain part of a neighboring song. Split hold cannot separate songs that
  overlap in the broadcast.
- Discard relies on the station's metadata and can omit a real song that is labeled incorrectly.

## [1.2.0] - 2026-07-10

Reaches feature parity with MOC, with page navigation, a cursor position readout, a file type column and a
rewritten spectrum visualizer.

### Added

- Page navigation with **PgUp**, **PgDn**, **Home** and **End** in the browser and playlist. Only the cursor
  moves.
- Cursor position in the playlist header, for example **[3/12]**.
- Optional file type column in the playlist (**Shift+F**), off by default and remembered between runs. F11 was
  avoided because Linux terminals use it for fullscreen.

### Changed

- The spectrum visualizer uses an FFT. The previous approximation aliased everything above about 5.5 kHz, so
  the upper bars did not reflect the signal. The new version is accurate across the full range and requires
  less processing. Per-band normalization and a perceptual tilt keep quiet ranges readable.

## [1.1.3] - 2026-07-09

Adds playlist search, CD ejection and drive list refresh, and corrects tray locking on some CD drives.

### Added

- Playlist search (**\\**) by artist and title, case-insensitive. A single match is selected directly, and
  several open a list, in which **Enter** jumps to a track and **Esc** closes the list. The playlist is not
  filtered or reordered.
- CD ejection with **Shift+E** in **[Drives]**. Drives that contain a disc show a ⏏ hint. If the disc is loaded,
  playback stops and its playlist rows are removed first. Ejection is refused during a rip, and drives that do
  not support software ejection are reported.
- **F12** refreshes the drive list, so that newly connected USB and optical drives appear without a restart.

### Fixed

- Drives that lock the tray after a read (the HL-DT-ST/LG/HLDS family) can be opened with their button after
  playback stops. The lock is cleared before the drive is closed.

## [1.1.2] - 2026-07-09

Fixes cursor behavior and chapter access in the playlist.

### Fixed

- Moving a playlist track (**K** / **J**) past the playing track, or deleting a row above it, no longer moves the
  cursor to the playing track. The cursor still follows the playing track when that track itself is moved.
- The chapter list (**;**) opens for a highlighted book in the playlist, not only for the current file. **Enter**
  starts the book at the selected chapter. The title bar and the **,** / **.** chapter keys continue to refer to
  the current track.

## [1.1.1] - 2026-07-08

Changes the keys for moving tracks, adds a setting to follow the playing track, and fixes CD handling, tag
saving and cover colors.

### Added

- **F3** toggles whether the playlist cursor follows the playing track. Enabled by default, for files, CDs and
  radio. Announcements and scrobbling are not affected.

### Changed

- Tracks are moved with **K** / **J** instead of u / D. **u**, **U** and **D** are no longer assigned. **d** still
  deletes.
- The **[CD]** tag and album name remain in the title bar while a loaded disc is stopped.

### Fixed

- Stopping a CD no longer unloads it. The track list and MusicBrainz titles remain, and playback, **Ctrl+R** lookup
  and **Ctrl+Y** ripping reopen the drive when needed. The drive is not accessed while stopped. Temporary drive
  errors are retried, and an ejected disc is detected on the next action.
- The playlist cursor and playing indicator follow every change between files, CDs and radio, including
  automatic track changes.
- Cover art keeps its colors after a theme change or reload (Ctrl+T, ~, F7, F8). Covers that exceed the available
  color pairs use the nearest existing color.
- A failed tag save, for example when playback locks the file, is reported and no longer shown as successful.
- The **Ctrl+Y** rip and **Ctrl+F** search dialogs use the current theme in Awesome mode.
- The playlist cursor can no longer be outside the visible area.
- Deleting an unrelated row with **d** no longer stops a playing stream.

## [1.1.0] - 2026-07-05

Adds cover art, a segmented LED spectrum, an optional Windows GDI interface and additional themes, and
improves input responsiveness.

### Added

**Interface**
- Cover art in the Track Info pane (i), drawn as half-block characters. Local files use embedded covers. Radio
  uses the station's cover (iHeart) or an iTunes/Deezer search, with the RE-MOCT logo as a fallback. Covers are
  decoded in the background and cached.
- KITT scanner animation in the radio status bar, in the colors of the visualizer theme.
- Spectrum styles (**F2**): solid bars or a segmented 1980s LED design. The spectrum fills the full width of the
  terminal with uniform single-column bars.
- 18 truecolor palettes for Awesome mode, including the new **Matrix**. **F7** and **F8** select the previous and
  next palette.

**Windows (PDCursesMod wingui build)**
- Optional GDI interface (`-DREMOCT_PDCURSES=ON`) in its own window, with truecolor, a dark title bar that matches
  the system setting, and private loading of the bundled font. See [BUILD.md](BUILD.md).
- **Alt+Enter** toggles borderless fullscreen, which covers the taskbar. The window size is remembered between
  runs.

### Changed

- Linux: the radio station name appears in the top bar, as on Windows.

### Fixed

- Key presses take effect in the same frame instead of after a delay of up to about 80 ms.
- Linux: Esc closes a pane without a delay of about one second (ncurses `ESCDELAY`).
- The Info pane no longer blocks the interface while it decodes cover art.

## [1.0.0] - 2026-07-04

Initial public release. RE-MOCT is a terminal music player, CD ripper and internet radio client for
**Windows and Linux**, with separate core and platform layers and a **loadable plugin architecture**.

### Added

**Local playback**
- MP3, FLAC, OGG, WAV, AAC/HE-AAC and `.m4b` audiobooks, with chapters and `[Books]` navigation
- Gapless playback, configurable crossfade and variable speed
- Repeat (track/all), shuffle, seeking, volume and a 10-band equalizer
- ReplayGain tags, play counts and last-played tracking
- LRC lyrics, tag editor (TagLib), queue, bookmarks, favorites and go-to bar

**CD playback and ripping**
- Red Book CD playback with MusicBrainz disc lookup
- Three rip modes: AccurateRip (network CRC verification and drive offset), CUETools Database (offset-independent
  CRC32) and Local. Rips produce FLAC and MP3 files with embedded cover art, EBU R128 ReplayGain tags, C2
  error-pointer detection and a log.
- AccurateRip CRCv1/v2 calculation according to the whipper/CUETools reference, including the 150-sector disc
  preamble

**Internet radio and streaming**
- Station search and playback through RadioBrowser (radio-browser.info)
- ICY/SHOUTcast streaming with live StreamTitle metadata
- iHeartRadio through HLS, with now-playing reconciliation and a digital (web player) rendition path

**Scrobbling and presence**
- Last.fm and ListenBrainz scrobbling and now-playing updates
- Discord Rich Presence through local IPC, with album art from iTunes

**Interface**
- Two modes: **Classic**, modeled on MOC, and **Awesome** (Ctrl+T), with a comet progress bar, sub-cell visualizer
  and animations
- Column-aware UTF-8 rendering through the ncurses wide API, and themes (`theme.conf`)

**Cross-platform support and architecture**
- Windows (MSYS2 UCRT64) and Linux (Debian Trixie), with separate implementations for HTTP, IPC, notifications, CD
  access and plugin loading
- Streaming source as a loadable plugin (`remoct_stream.{so,dll}`) with a frozen C ABI, which allows iHeart support
  to be updated without rebuilding the player. A deterministic test verifies that the plugin's output is
  byte-for-byte identical to the built-in version.

**Diagnostics**
- Optional NDJSON analysis log for iHeart streaming (**Ctrl+A**)
- Experimental iHeart probe with a minted profileId (**Ctrl+P**), off by default. When enabled, it evaluates an
  anonymous digital handshake identity in the analysis log. Otherwise, the anonymous path is unchanged.

[1.6.7]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.7
[1.6.6]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.6
[1.6.5]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.5
[1.6.4]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.4
[1.6.3]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.3
[1.6.2]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.2
[1.6.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.1
[1.6.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.0
[1.5.0]: https://github.com/RadMageIRL/re-moct/releases/tag/v1.5.0
[1.4.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.4.1
[1.4.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.4.0
[1.3.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.3.1
[1.3.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.3.0
[1.2.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.2.0
[1.1.3]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.3
[1.1.2]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.2
[1.1.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.1
[1.1.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.0
[1.0.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.0.0
