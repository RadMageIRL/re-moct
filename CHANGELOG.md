# Changelog

All notable changes to RE-MOCT are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.7.0-dev.4-x.detach.5] - experimental, not released

**An experiment on a branch of its own (`experimental-detachengine`), like the entries below it.**
It has everything of 1.7.0-dev.4: the corrections of the maintenance release 1.6.7. Nothing else is
new, and an engine of x.detach.4 and an interface of this version work together.

## [1.7.0-dev.3-x.detach.4] - experimental, not released

**An experiment on a branch of its own (`experimental-detachengine`), like the entries below it.**
It has everything of 1.7.0-dev.3, the CD beside the playlist, and there the engine is the one
that knows about it.

### Added (experimental)

- **The CD beside the playlist belongs to the engine.** Which disc is loaded, its own list,
  whether that list or the playlist plays, and what the CD interrupted: all of it goes on with
  no interface there, is the same for every interface that is attached, and is found again by
  the one that comes back. Whether an interface shows the CD or the playlist, its cursors, its
  scroll positions and the marked tracks are its own.
- **`remoct-x cd`** on the command line: `load [DRIVE]`, `list [--json]`, `play [N]`,
  `add [N...]`, `resume` and `unload`. `status` says when a CD is loaded and names the track
  that plays. After a CD has ended, `play` without a source goes on with what it interrupted.
- The titles of a disc are the engine's too: looked up in one interface, they are in all.

### Changed (experimental)

- The media keys work during a rip. Only the drive that is ripped is refused.
- `n` and `p` in the track info pane and in the visualizer do what they do elsewhere: the queue comes
  first, and a CD track of the playlist is played.
- A station that sends no titles no longer has the title of the track before it on the media card.
- A `cdda:` address, as `queue list` shows it for a track of a CD, can be given to `queue next`
  and `play` while its disc is loaded.

### Not in it

- Ripping, looking a disc up and ejecting it belong to the interface. There is no command for them.

## [1.7.0-dev.1-x.detach.3] - experimental, not released

**An experiment on a branch of its own (`experimental-detachengine`), like the entry below it.**

### Added (experimental)

- **The RE-MOCT interface runs on an engine in another process:** `remoct-x attach`. All of it:
  playlist, browser, library, equaliser, spectrum, covers, recording, podcasts. `Ctrl+Q` asks
  whether to detach or to stop the engine. Detach, close the window or lose the terminal, and
  the music goes on; attach again and it is there where it is by then.
- **The media card, the media keys and Discord work with no interface there.** They are the
  engine's, once, however many interfaces are attached. On Windows too.
- **A CD plays on with no interface there** (tested with an imitation of a drive only).

### Changed (experimental)

- There is one interface and one description of a player that it works with; the small attached
  view of x.detach.2 is gone.
- The settings file may have several writers: each keeps what the others wrote.
- The media card shows title and artist also when neither a scrobbler nor Discord is set up.
- After the last track of a CD the player stops. On Linux the next track of a CD starts by
  itself. A rip that is started while the disc plays no longer has the next track start.
- The engine with no UI uses the saved station settings.
- A terminal that takes no output for minutes no longer stops the playlist. x.detach.2 said so
  too, but it held only for a test hook: the interface kept the engine waiting while it wrote.
- A CD track that has just begun is no longer skipped. The end of the track before could be
  signalled a second time.
- With `os_media_control=0` the engine is not in the system's list of players at all. It was
  there with an empty card, and a media key could go to it and do nothing.
- On Windows, when many interfaces and commands arrive at the same moment, each gets in. One
  that came second three times in a row was told that no engine is running.

### Not in it

- A rip, a conversion and a download belong to the interface they were started in and end with it.
- An engine of x.detach.2 and an interface of this version do not work together, and say so.

## [1.7.0-dev.1-x.detach.2] - experimental, not released

**An experiment on a branch of its own (`experimental-detachengine`). It is not part of the
1.7.0 development line, it is not a release candidate, and nothing of it is in `dev` or `main`.**
The program is called `remoct-x` and keeps everything under names of its own, so that it can
stand beside an installed RE-MOCT. What it is and how far it goes is in `docs/detach-engine.md`.

### Added (experimental)

- **The playback engine has a clock of its own.** What has to happen while music plays (the next
  track, counting a listen, remembering where a book was left) no longer waits for the terminal's
  key loop. A terminal that stands still does not lose a scrobble any more.
- **The engine with no UI:** `remoct-x --daemon`. It plays with no window and no terminal, and
  survives the terminal it was started from.
- **A command line:** `remoct-x status`, `play`, `pause`, `next`, `seek`, `volume`, `queue ...`,
  `shutdown` and others talk to the engine that is running for this user. Predictable exit codes,
  `--json` for `status` and `queue list`.
- **An attached view:** `remoct-x attach` shows what plays and the playlist in a terminal and has
  the transport keys. Leaving it does not stop the music. It is a small view, not the RE-MOCT
  interface.
- A local endpoint for all of this: a named pipe on Windows, a Unix socket on Linux, for the
  current user only, with nothing on a network. One engine per user.

### Changed (experimental)

- Inside the player nothing is meant to behave differently. The engine was separated from the
  interface step by step: every start, every transport key and every change to the playlist goes
  through the engine now, and scrobbling, play counts, resume positions, the sleep timer and the
  recorder's title feed are done by the engine.
- A second `remoct-x` for the same user is told that one is running and ends. (An installed
  RE-MOCT is not affected: it is another program under another name.)

### Not in it

- The full interface can not attach to an engine in another process. Quitting the player stops
  the music, as always.
- With no UI there is no OS media card, no media keys, no Discord and no CD.
## [1.7.0-dev.4] - not released

A development candidate: 1.7.0-dev.3, and what the maintenance release 1.6.7 has.

### Fixed

- **Rip mode `[B]` says so when it can not tell.** Audio that neither read could get from the disc
  is silence in both, and dev.3 took that for two equal reads. Such a track is "NOT VERIFIED" now,
  with the number of sectors that were replaced by silence, and so is a track whose reading did not
  come to its end. The end of the log counts the tracks that were the same, different and not
  verified. Files of such a track are not offered for the CD tracks in the playlist.
- **Audio that could not be read is silence, in every rip mode.** When a drive delivered less than it
  was asked for and reported success, or could not read the sector after a track that some drives
  need for their read offset, a remainder of other data could get into the file in that place.
- **A finished recording of a station is over when RE-MOCT says so.** For a few milliseconds it
  could be ended and playing at once.
- **The files in the Linux archive have ordinary rights**, as since 1.6.6.

## [1.7.0-dev.3] - not released

A development candidate. A CD no longer takes the playlist's place for good.

### Added

- **Loading a CD leaves the playlist, the queue and the music alone.** Until now it emptied the
  playlist and stopped what was playing, and a disc that was loaded at the end left an empty
  playlist in the saved session. Now the CD is shown in the place of the playlist, the header
  says which of the two it is, and `F4` switches. Each has its own cursor and scroll position.
- **The CD plays beside the playlist.** `n`, `p`, shuffle and repeat stay on the CD while it
  plays; the queue waits. At its end there is silence, and `Space` goes back to what the CD
  interrupted, at the place where it was. After an eject nothing starts by itself.
- **CD tracks in the playlist.** `a` in the CD view adds this track, the selected ones or the
  whole CD, or replaces the playlist with the CD after a second question. `a` on a drive in
  `[Drives]` adds the whole CD. They can be moved, sorted and shuffled among files and stations
  and are kept with the session. Each is tied to its disc: without that disc it is marked
  `[no disc]` and passed over, another CD is never played in its place, and it plays again as
  soon as the disc is found, in any drive.
- **After a rip, the files can take the place of the CD tracks in the playlist.** RE-MOCT asks,
  and only for tracks that were read completely and whose files are there and can be read.
- **`cd_preserve_playlist`**, on by default, also after an update. `0`, or `F9`, brings back the
  old way, in which loading a CD replaces the playlist. Changing it changes nothing at that
  moment, only what the next CD does.

### Changed

- **The music goes on during a rip and a disc lookup.** Only a CD that plays from the same drive
  stops.
- **Linux: the row of a hidden first track** is shown there too.

### Fixed

- **Linux: a CD goes on to its next track.** It stopped after each one.
- **A track that waits in the queue is played from the disc it was taken from.** After a change of
  the disc the same number was played from the new one.
- **The rip mode [B] really compares its two reads.** It read every track twice and then compared
  two checksums that are not computed in this mode, zero with zero, so the log said "passes
  identical" whatever the drive had delivered. Every version so far does that. Now the audio
  itself is compared, and the closing message names the number of tracks that differ. The files
  were never affected, only the verdict: a rip made with [B] has to be regarded as read once.
- **After a refused rip, the next one can start.** RE-MOCT believed the refused one still ran.
- **Linux: `notify-send` no longer writes its errors across the screen** when the system has no
  notification service.

## [1.7.0-dev.2] - not released

A development candidate, like 1.7.0-dev.1 below it. Five faults that 1.6.5 has as well.

### Fixed

- **A CD track is heard to its end.** The last 1.3 seconds or so of every track were cut off:
  the end was announced when the drive had read the last sector, not when it had been heard.
  Many tracks end in silence, which hid it; a live album does not.
- **A CD track is no longer skipped at the change.** Now and then the track that had just begun
  was taken for finished as well, and the one after it came.
- **The system's media controls show title and artist without an account.** Without Last.fm,
  ListenBrainz or Discord they said that something plays, and not what.
- **`os_media_control=0` leaves no empty entry.** With the media controls switched off, a player
  without a title still stood in the system's list, with keys that did nothing.
- **On Linux, a terminal that takes no output no longer stops the music.** In a remote session
  that hangs, or a multiplexer that nobody reads, the next track did not start after a while,
  and plays were counted late or not at all. Now the music goes on, what plays is counted when
  it plays, and the media keys work. The screen catches up when the terminal is back.

## [1.7.0-dev.1] - not released

A development candidate. It is not a release: there is no tag, no package and no download for
it. The current release is the one with the highest number and a date below.

Cue sheets: an album kept as one audio file plays track by track.

### Added

- **Cue sheets open as albums.** A `.cue` file is listed in the folder browser. `Enter` on it
  shows its tracks, with their lengths, like a folder: `Enter` plays a track, `a` adds it to the
  playlist, `q` queues it, `*` makes it a favourite, and `..` or `Left` goes back to the folder.
  `a` on the `.cue` row itself adds the whole album. A FLAC or WavPack file that carries a cue
  sheet inside opens the same way.
- **A track of a cue sheet is an ordinary track.** It has its own title, artist, length and
  position, it can be sought, repeated and shuffled, it is kept in saved playlists, in the
  restored session, in `[Recent]` and in `[FAVs]`, and it is scrobbled and shown by the system's
  media controls under its own name. Its cover is the cover of the album file.
- **Tracks that follow each other in one file play on without a break.** The file is not
  opened again and nothing is sought at the boundary: the samples around it are the ones a
  plain decode of the whole file gives. Every boundary is exact to the sample, also for files
  that are not 44.1 kHz. With a crossfade set, tracks of one file crossfade like any others.
- **Sheets in older encodings are read.** UTF-8 and UTF-16 are recognised, and without a mark
  RE-MOCT tells Shift_JIS, GBK, Big5, EUC-KR, Windows-1251 and Windows-1252 apart by what the
  text looks like. Where the guess is wrong, `cue_encoding` in `remoct.conf` names the encoding.
- **Hidden audio before track 1** is offered as track `00` when it is longer than five seconds,
  or when the sheet keeps it in a file of its own, as RE-MOCT's own CD rips do.
- **Convert writes single tracks out of an album file.** `x` on a cue track, or on marked
  tracks, writes `NN - Title` files beside the sheet, with the sheet's titles as tags and the
  album file's cover. From a CD image to FLAC, WavPack or WAV the samples are the album's own.
- **`[Library]` lists an album kept as one file by its tracks**, when a cue sheet beside it
  divides it. A sheet that only lists files which are tracks already, as beside every CD rip
  of RE-MOCT, changes nothing: those files are in the library as they were.
- **`cue_hide_sources`** in `remoct.conf` (off by default): the browser hides the audio files a
  cue sheet stands for, and adding a folder takes the sheet's tracks in their place.

### Notes

- A cue sheet can only name audio files in its own folder or below it. A path that leads
  elsewhere is cut down to its file name, an internet address is refused, and nothing is ever
  downloaded because a sheet says so. Details and the supported syntax: `docs/cue.md`.
- `PREGAP` and `POSTGAP` name silence that is not in the file. RE-MOCT reads them and plays the
  file as it is; it does not add silence.
- Tags of a cue track can not be edited: the tags of the album file describe the whole album.
  Lyrics files are not looked up for cue tracks.
- With a crossfade set, or when the next track is not the one that follows in the file, the
  next track is opened on a decoder of its own, as every file is.
- CD ripping is unchanged. Ripping a disc to one file with a cue sheet is not part of this.

## [1.6.7] - 2026-12-27

A maintenance release for one fault: the check of rip mode `[B]` checked nothing.

### Fixed

- **Rip mode `[B]`, Local 2-pass, compares its two reads.** The mode read every track twice and
  then compared two checksums that it never computes. Both were always zero, so the log said
  "OK (passes identical)" for every track, whatever the drive had delivered. This is so in every
  version up to 1.6.6. Now the audio of the two reads is compared, and the log gives the CRC32 of
  each.

  **If you ripped discs with `[B]`:** the files are what the first read delivered, the same as with
  `[Y]`. The fault was in the check and not in the audio, so there is no reason to think that they
  are damaged. But that line in the log says nothing about them, and a track that read differently
  the second time was not pointed out. To know, rip the disc again with 1.6.7, or with `[A]` if the
  disc is in the AccurateRip database. `[A]` and `[C]` were not affected.
- **`[B]` says so when it can not tell.** Audio that neither read could get from the disc is silence
  in both, and two equal silences prove nothing. Such a track is "NOT VERIFIED", with the number of
  sectors that were replaced by silence, and so is a track whose reading did not come to its end.
  The end of the log counts the tracks that were the same, different and not verified, and the
  message at the end of the rip names them.
- **Audio that could not be read is silence, in every rip mode.** When a drive delivered less than it
  was asked for and reported success, or could not read the sector after a track that some drives
  need for their read offset, a remainder of other data could get into the file in that place.

## [1.6.6] - 2026-12-26

A maintenance release: five faults repaired, nothing new.

### Fixed

- **A CD track is heard to its end.** The last 1.3 seconds or so of every track were cut off:
  the end was announced when the drive had read the last sector, not when it had been heard.
  Many tracks end in silence, which hid it; a live album does not.
- **A CD track is no longer skipped at the change.** Now and then the track that had just begun
  was taken for finished as well, and the one after it came.
- **The system's media controls show title and artist without an account.** Without Last.fm,
  ListenBrainz or Discord they said that something plays, and not what.
- **`os_media_control=0` leaves no empty entry.** With the media controls switched off, a player
  without a title still stood in the system's list, with keys that did nothing.
- **On Linux, a terminal that takes no output no longer stops the music.** In a remote session
  that hangs, or a multiplexer that nobody reads, the next track did not start after a while,
  and plays were counted late or not at all. Now the music goes on, what plays is counted when
  it plays, and the media keys work. The screen catches up when the terminal is back.
- **The files in the Linux archive have ordinary rights.** In the 1.6.5 archive every file could be
  written to by every user of the system if root unpacked it. The packaging script stops now when
  the folder it works in does not keep rights.

## [1.6.5] - 2026-12-24

Internet radio: many more stations play, the display says what is really playing, and a
connection that drops costs less.

### Added

- **Ogg and FLAC stations play.** Vorbis, Opus, FLAC, and FLAC inside Ogg, also when a
  station begins a new stream for every song. Titles from these streams are shown. A codec
  RE-MOCT does not know, such as Speex, is named in the message.
- **More HLS stations play.** MPEG-TS and fragmented MP4 segments, byte ranges, audio in a
  rendition of its own, and AES-128 encryption with a key the station gives to every
  listener. Stations that need a licence are named as protected and not tried.
- **xHE-AAC and Opus in fragmented MP4 play.** xHE-AAC in mono and stereo, Opus with up to
  eight channels, with the decoders RE-MOCT already has. They can be recorded as Opus, MP3 or
  M4A.
- **A finished HLS recording plays from its beginning to its end.** Until now it was joined
  near its end, like a live station. After a break it goes on where it stopped.
- **On Linux, more HTTPS stations open.** Some servers leave out a part of their certificate
  chain. Windows can often fetch the missing certificate, and RE-MOCT on Linux now does the same.
  A completed chain is then checked like any other: it has to lead to a root certificate your
  system trusts, for the right name and within its dates. A certificate that is expired, forged
  or made out to another name is refused as before. Nothing is written to the certificate store
  of your system.
- **The information panel (`i`) shows the station's number** and who gave it: "iHeartRadio
  4366", or the Radio Browser ID for a station started from the search in the same
  session.
- **The radio line shows what is really playing**: protocol, format, sample rate, channels
  and bitrate. Format, sample rate and channels are read from the audio and not from what the
  server says. The bitrate is the server's figure as long as the audio agrees with it, and
  otherwise a measured one, marked with a `~`.

### Changed

- **The format of a station is found by looking at the audio.** Many stations send AAC and
  call it MP3, or the other way round, and were silent. When a station changes its format,
  also after a reconnect, RE-MOCT follows.
- **A station that cannot be played says why** and stops trying, instead of buffering for
  ever. A refused certificate has its reason, too: expired, made out to another name, without
  a trusted issuer, its issuer not found, or revoked.
- **"Copy as broadcast" says when it is not possible.** Ogg and FLAC stations can be recorded
  as Opus, MP3 or M4A. When a station changes its sample rate or goes from AAC to MP3 or back,
  a new file begins.

### Fixed

- **Accented letters in the titles of older stations are right.** Titles in the Windows and
  Latin-1 character sets are converted. A title that cannot be read is not scrobbled.
- **Stations with a `#` in their address play on Windows.** The part behind it is a note for
  the reader. RE-MOCT sent it to the server, and many servers then refused.
- **A change of the sample rate inside an MP3 stream no longer loses about a second of audio.**
- **After a reconnect no old audio comes back.** The network thread and the audio thread could
  both move the reading position of the buffer.
- **A missing piece of an HLS stream is skipped** instead of starting the connection again.
- **The end of a recording no longer replaces an earlier one.** When a recording stopped in the
  middle of a song that had been recorded in part before, the new "(partial)" file took the
  place of the old one.
- **Three ways a radio station could end the program are gone**: a title that is not valid
  UTF-8 on its way to ListenBrainz, an empty field in the data of an iHeartRadio station, and
  an MP3 station that dropped and did not answer the first new connection.
- **The information panel in a narrow window no longer ends the program.** With `i` open, making
  the window narrower than about 60 columns closed RE-MOCT.
- **iHeartRadio stations saved with their plain address** show song titles, not raw lists of
  attributes.
- **The last seconds of a stream that ends are played.**
- **The cover of an iHeartRadio song no longer stays in Discord** when you change to a station
  without one.
- **On Linux, the title of an iHeartRadio song changes when you hear the change.** It was meant
  to wait until its audio leaves the buffer, and did so only on Windows.
- **Changing stations while an iHeartRadio station opens its second connection for a break** no
  longer risks a crash.
- **On Linux, a certificate refused after a redirect is reported as that**, not as an answer that
  broke off.

### Known limits

- Dolby audio (AC-3, E-AC-3), Speex, and xHE-AAC with more than two channels are named and not
  played.
- In a finished HLS recording it is not possible to seek, and a starting point the station asks
  for (`EXT-X-START`) is not used.
- Completing a certificate chain on Linux works only where the certificate names a plain web
  address for its issuer, and not where a proxy is set. A station whose issuer cannot be found is
  refused.
- Only Windows notices that a certificate has been revoked.
- When a station ends its HLS stream and begins it again later, RE-MOCT has stopped and says so.
  Start the station again.

## [1.6.4] - 2026-12-23

A maintenance release. Titles from more radio stations, a tag editor that takes any
letter in any script, a volume that is never cut off, better MP3 seeking, and a help
pane that lists every key.

### Fixed

- **Radio stations that send the song in a second tag now show it.** An HLS station
  puts one or more ID3 tags in front of each piece of audio. The first is normally just
  a timestamp, and RE-MOCT stopped there, so on those stations no title was shown,
  scrobbled or used to name recorded tracks. All leading tags are read now. A complete
  title and artist wins over a partial one, and a stray "LIVE" no longer replaces the
  song that is playing: it takes a second one in a row to end a track.
- **Titles from radio tags are always valid text.** Damaged or unusual encodings in a
  station's tags could put broken characters into the title, and from there into
  scrobbles and file names.
- **The saved list of iHeart stations can no longer be damaged by two programs using it
  at once.** RE-MOCT rewrote the file in place, so a second RE-MOCT or SniffIHeartRadio
  could lose entries, or read half a file and start a new one without the names you had
  typed. RE-MOCT now takes the same lock SniffIHeartRadio does, replaces the file in one
  step, and keeps a copy of a file it cannot read instead of overwriting it.
- **Now-playing works for stations saved by old versions of SniffIHeartRadio.** Those
  entries pointed at an address RE-MOCT cannot read.
- **The volume is no longer cut off at the right edge.** The player bar counted one cell
  too few, so the last character of the volume was missing, and on narrow windows the
  whole number was. When there is no room for everything, BPM, channels, sample rate and
  then bitrate make way, and the volume stays.
- **The tag editor accepts every letter.** Typing `i`, `v`, `j` or `k` in a tag did not
  type it: the first two opened another pane and threw the edit away, the others changed
  the field. Keys now belong to the editor while it is open. Found and first fixed by
  Ron Moore (quizno50) in #95.
- **You can type Japanese, Cyrillic, accented and other text.** The tag editor and the
  go-to and release search boxes took only plain ASCII, or stored broken characters, and
  Backspace removed one byte instead of one character, which could save a damaged tag.
  Left, Right, Home, End and Del now work in the tag editor too.
- **Saving tags changes only the fields you changed.**
- **Combining marks no longer push the line out of place.** Kana and other letters written
  with separate marks were counted as wider than they are drawn, and titles could be cut
  between a letter and its mark. Character widths now follow Unicode 15.1.
- **Seeking in MP3s lands where it should.** In some files a seek was off by a fraction
  of a second, some stopped just short of the end, and a file with two tags at the front
  could decode wrongly. Fixed in miniaudio 0.11.26.
- **Builds find TagLib outside the standard library path.** Thanks to Ron Moore, #95.
- **The Windows build links with current MSYS2 packages.** LAME 4 and TagLib 2.3 need two
  more libraries named when they are linked statically.

### Changed

- **The `?` help lists every key.** `Ctrl+Q`, shuffle, chapters, podcast, CD, rip and
  equalizer keys were missing and several were under the wrong heading. Keys are now
  grouped by what you are doing, and long lines wrap instead of being cut off.
- **New application icon**, the pixel-art disc from re-moct.app, drawn sharp at every
  size Windows uses. The radio artwork logo is unchanged. On Linux, installing now adds
  a menu entry with the same icon.
- **miniaudio updated from 0.11.25 to 0.11.26.** On Linux with PulseAudio, sound is now
  handed over in the player's own format and converted by the sound server.

### Added

- **A ready-made Linux download**, for x86_64, built and tested on Debian 13 (Trixie).
  `INSTALL.txt` inside lists the packages it needs.

### Known issues

None of these is new in 1.6.4.

- **Windows: disconnecting the only active sound output while something plays may end
  the program.** This is a problem in miniaudio
  ([#1194](https://github.com/mackron/miniaudio/issues/1194)), fixed there but not yet
  in a release.
- **Windows: closing the window with its X does not save your settings.** `Ctrl+Q` does.
- Windows: with `wingui_font` set to MS Gothic, a wide character right after a narrow one
  can be cut off, and accents stored as separate characters are drawn beside their letter.
- Seeking in a malformed FLAC file can make miniaudio compute an invalid position
  ([#1193](https://github.com/mackron/miniaudio/issues/1193)). The report describes no
  crash. What it means for RE-MOCT has not been assessed.

## [1.6.3] - 2026-10-17

Two small fixes and a paperwork correction. Radio station search had quietly come to
depend on a single server, the rip status line used a dash that nothing else in RE-MOCT
uses, and the third-party notices described the Windows build as linked in a way it is not.

### Fixed

- **Radio station search no longer depends on one server.** `[Radio]` search asks
  the radio-browser.info directory, and RE-MOCT tried three of its servers in turn.
  Two of those have since been retired, so every search was riding on the last one:
  had it gone too, search would have come back empty even though the directory itself
  was up. RE-MOCT now falls back to the directory's own address for whichever servers
  are currently running, so one server going away no longer takes search with it.
  Saved stations and playback were never affected.

### Changed

- **The rip status line and the rip log use plain hyphens.** A few messages - the C2
  line shown when a rip starts, and the drive and pressing offset notes in the rip
  log - used a long dash where everything else in RE-MOCT uses a hyphen. They now
  match. Searching older rip logs for one of these lines, the dash is the only
  difference.

- **The third-party notices say how each library is actually linked.** The Windows
  release is one static executable, and `THIRD-PARTY-NOTICES.md` still described TagLib,
  LAME and the codecs as separate DLLs. It now gives both platforms, adds PDCursesMod,
  the GCC runtime and winpthreads, says that FDK AAC also encodes (for M4A), and explains
  how the LGPL's relinking terms are met for a static build: the complete source is
  public at every tag, and `BUILD.md` now gives the exact configure line the release is
  built with. The Windows zip's `licenses/` folder carries the LGPL 2.1 text that TagLib
  and LAME are under (it had the version 3 text) and the upstream license files for the
  libraries it includes.

## [1.6.2] - 2026-08-15

Mostly about being told the truth: what your hardware is doing to your music,
which cover you are about to embed, and when a stream has actually died rather
than merely paused. Two things do change how playback behaves - a short network
drop is now usually inaudible, and a stream that dies stops instead of hanging -
and both are described below.

### Added

- **Choosing the cover now works on the discs where it matters most.** The cover
  picker listed images from the Cover Art Archive, and on a disc the archive does
  not cover it had nothing to show - on a disc identified through Discogs it
  refused to open at all. Those are exactly the discs where the cover RE-MOCT
  picks by itself is least likely to be right: obscure pressings, bootlegs,
  anything without an archive entry. The picker now falls back to the same two
  searches the ripper would have run anyway and lists what they found, so there
  is a choice where there used to be one image and no way to change it.
  Each row shows the album, the year and country where the service publishes them,
  and **how many tracks that release has** - which is usually the only thing
  separating a standard album from its expanded edition. The disc's own track
  count is on the line above, so the comparison is right there. Rows are marked
  `[iT]` or `[dz]` for where they came from, and the one RE-MOCT would have picked
  on its own is starred, so the first question answered is "what was I about to
  get". Choosing one previews it before anything is written, exactly as the
  archive rows already do.

- **The playlist shows which track you play the most.** Play counts have been
  kept for a long time and the only place they surfaced was the `[Library]`
  statistics view, which meant leaving the playlist to find out. The most-played
  track in the playlist now shimmers gently in place - no key to press, no mode
  to switch into. If two or three tracks are tied, all of them shimmer; there is
  no tiebreak, because there is no winner.
  It looks like what each theme would do. In Classic the row pulses brighter and
  dimmer, the way a CGA program marked something; in Awesome each character
  twinkles on its own through the palette's colours, so the row glitters rather
  than blinks.
  **Nothing shimmers when the answer would not mean anything.** A playlist where
  nothing has been played yet has no most-played track, so nothing shimmers - and
  an album you have played straight through eight times has every track tied at
  eight, where a shimmer on all forty rows says exactly as much as a shimmer on
  none, so that is left alone too. Radio stations and CD tracks never carry play
  counts and never shimmer. **Audiobooks never shimmer either**, and that one is
  deliberate: reopening a book to carry on where you left off counts as playing
  it, so a book you have picked up forty times would outrank a song you love, and
  the shimmer would be telling you something untrue.

- **The player now tells you when your music is being resampled on the way out.**
  The rate shown while a track plays has always been the rate of the *file*, and it
  never said anything about what reached your speakers. If your sound output runs
  at a different rate from the track, something converts it first - and until now
  nothing said so. The status line shows it as `44.1 kHz -> 48`. Nothing about the
  sound has changed; what changed is that you can see it. It appears whether or not
  you turn anything on, because it is true either way.
  It is worth checking on your own machine, because the answer depends on the
  hardware rather than on the music. The same library was played on two machines
  during development and gave **opposite** answers. On the Windows box every one of
  its eleven outputs runs at 48 kHz and none accepts 44.1, so the CD rips read
  `44.1 kHz -> 48` and had been quietly converted for years, while a 48 kHz Opus
  file showed nothing at all because it already matched. On the Linux box it is the
  exact reverse: the FLACs are untouched and the Opus reads `48.0 kHz -> 44`. Same
  files, same code, opposite results - **because this is a fact about your output
  device, not about your collection.**
  **A blank means the rates match, not that nothing was touched.** Sample format
  and channel count can still be converted underneath without the rate changing,
  and the indicator does not check those. Only the `=` below claims that nothing at
  all was altered.

- **Bit-perfect playback, for people who have the hardware for it** - a
  `bit_perfect=1` line in `remoct.conf`, off by default and deliberately with no
  key and no menu. When on, RE-MOCT tries to take exclusive control of the output
  and hand it your file's samples untouched, for lossless files only (FLAC,
  WavPack, WAV). Lossy files, radio and CDs are excluded on purpose: an MP3 or an
  audiobook has already thrown away what there would be to preserve.
  **It checks rather than assumes.** An audio system will happily grant exclusive
  access and then convert anyway, so RE-MOCT compares what the device is actually
  running against what it asked for, and if they differ it hands the device back
  and plays normally. **On hardware that cannot take the track's rate that is every
  time**, and the status line says so rather than claiming something untrue. It
  shows `=` only when the output really is untouched, and `-> dsp` if the equaliser,
  ReplayGain or the balance control is doing anything, since each of those changes
  the samples by definition.
  Windows and Linux both, by the same code - there is no platform-specific version
  of any of this.

- **The About screen says where the project lives.** Press `A` and it now shows
  `github.com/RadMageIRL/re-moct` and `re-moct.app`, along with the licence.
  Terminals do not make links clickable, so both are written to be read and typed:
  no `https://` prefix, which costs eight columns and tells you nothing you did not
  already know. They sit directly under the feature summary rather than at the very
  bottom, so a short window drops the "press ? for keybindings" hint before it drops
  the address of the project - the hint tells you to press a key you can just press.

### Changed

- **Housekeeping with nothing to see, noted because it affects anyone working from
  a copy of the source.** Line endings are now settled by the repository itself
  rather than by whatever each clone happens to have configured, so checking the
  project out on a different machine can no longer produce a diff that looks like
  every file was rewritten. Alongside that, three counters left behind by features
  that were never finished have been removed - they were tallied and never read -
  which puts the compiler's warning count back where it was before the toolchain
  was last upgraded.

### Fixed

- **A radio stream that dies now stops and says so, instead of looking like it is
  still loading.** When the network dropped for good, RE-MOCT tried to reconnect
  ten times and then quietly gave up - but nothing on screen changed. The bar kept
  saying `[BUFFERING]`, the scanner kept sweeping, and the player still thought it
  was playing, so a dead stream was indistinguishable from a slow one and stayed
  that way until you did something about it. It now stops properly and tells you
  what happened. The reason was always there; it just had no way of reaching you.
  **If you were recording at the time, the recording is now finished off properly
  as well** - previously it was left open and unfinalized, because nothing ever
  told it the stream was gone.

- **Short network drops are now usually silent - as in, you do not hear them.**
  RE-MOCT keeps several seconds of audio buffered ahead of what you are listening
  to, and it was throwing that away the instant it noticed a problem: playback went
  quiet immediately, before the reconnect had even been attempted. It now plays
  what it already has while it reconnects behind the scenes, so a brief drop can
  pass without interrupting the music at all. `[BUFFERING]` is now honest too - it
  appears when the audio really has run out, not the moment something went wrong.

- **Reconnecting no longer replays the last few seconds before jumping back to
  live.** After recovering, the leftover buffered audio was played again first, so
  you heard a few seconds over twice before catching up. That audio is now used
  once, while reconnecting, and discarded when live resumes.

- **The About screen names the right graphics library on Windows.** It said
  "ncurses" on both platforms; the Windows build has not used ncurses since 1.6.1
  and renders through PDCursesMod instead. It now says so - which is also the
  credit PDCursesMod is owed, since RE-MOCT carries its own patches against it and
  one of those has been contributed back upstream.

- **The rip log no longer says your drive cannot do something it was never asked
  to do.** Every rip log carried the line `C2 support : no`, and the screen said
  *"C2 not supported by drive"*. Both were untrue about the drives here: both of
  them support C2 error pointers, and one was measured delivering them. The
  reason RE-MOCT saw nothing is that on Windows it never asked - the request has
  no way through the interface Windows provides for this, so the answer was
  always going to be "no" whatever drive was in the tray. The log now says
  **`C2 support : not queried`**, and names the reason as the platform rather
  than your hardware. Nothing about how a disc is read has changed, and on Linux,
  where the request is genuinely made, the wording is exactly as it was.

- **The radio scanner in Classic mode now uses Classic's colours.** The sweeping
  bar that fills the empty space on the radio status line - the one that runs back
  and forth while a station plays - was drawing itself in four colours borrowed
  from the spectrum analyser, in both modes. In Awesome that is right, and it is
  unchanged: the sweep sits directly above the spectrum strip and matches it. In
  Classic it meant a stripe of white, cyan, yellow and green ran across a line
  where nothing else is anything but cyan, and green and yellow appear nowhere
  else on that row at all. Classic's sweep is now a single colour, shaded light to
  dark by the block characters themselves - which is exactly how Classic's own
  progress bar has always worked. The sweep, its speed and its shape are
  unchanged; only the colour is.

## [1.6.1] - 2026-08-08

### Added

- **Ripped tracks carry their disc number.** Ripping disc 3 of a seven-disc box
  produced nineteen files whose only record of which disc they came from was the
  name of the folder they sat in - move one file out and that was gone, and a
  player asked to put the box in order had nothing to order it by. Every ripped
  track now carries the disc number and the disc total in whichever field its
  format uses for that, so other players and taggers read it as their own:
  FLAC, MP3, Opus, WavPack and M4A. WAV has nowhere to put it and never did.
  A hidden track before track 1 carries the same disc number as the tracks
  beside it, because that is the disc it came from.
  **A single-disc album is written as disc 1 of 1 rather than left blank.** That
  is deliberate: a blank disc number used to mean both "this album is one disc"
  and "nobody wrote one", and those are different facts. Now a blank one means
  only that the file was not ripped by this version.
  Files ripped before this version are not touched and do not change.

### Fixed

- **A rip that could not tell which disc it had now says so instead of guessing
  in silence.** RE-MOCT works out which disc of a set is in the drive by counting
  its tracks and looking for the one disc in the release with that many. When
  exactly one matches, that is the answer. When none matches, or when two discs
  of the same set happen to hold the same number of tracks, it assumed disc 1 -
  and said nothing at all, in the log, in the `disc.json` sidecar or on screen.
  Ripping disc 2 of *Mellon Collie and the Infinite Sadness*, whose two discs
  have the same track count, wrote a full disc of titles taken from disc 1, and
  the only way to find out was to look at the finished files. The assumption is
  unchanged - disc 1 is still what it falls back to - but it is now stated in all
  three places, as it happens, with the reason. Every rip log now carries a
  `Disc :` line whether the set has seven discs or one.
- **The rip screen shows which disc it thinks you have, before it writes
  anything.** Ripping a box set put the files in a `Disc 3` folder, and the only
  place that number ever appeared was the "rip complete" line after the fact -
  by which point there was nothing to do about it. The confirm screen now names
  the release, the year and `Disc 3 of 7`, and says plainly when the disc could
  not be determined; the line shown as the rip starts names the same folder the
  files will actually land in. Nothing about which disc gets chosen has changed -
  only when you find out.
- **The album shown in the header reads the same however you looked it up.**
  Fetching CD metadata with `Ctrl+R` showed the album and year but never the
  artist, while searching by name with `Ctrl+F` showed all three, so the same
  disc was described two different ways depending on which key you had pressed.
  Both now show artist, album, year, and the disc number on a multi-disc set.
- **You choose which release the disc is, when there is more than one answer.**
  A disc ID identifies a piece of plastic, and the same plastic is often sold
  several times over - as a standalone album, as part of a box, as a reissue.
  RE-MOCT asked MusicBrainz, received every one of those, kept the first and
  threw the rest away without ever showing them. Fetching metadata for disc 2 of
  *Mellon Collie* returned four releases and silently used a six-disc box.
  When a disc matches more than one release you now get the list, with the year,
  the edition note that separates two otherwise identical entries, and a column
  showing which disc of that set the row would give you - or `?` when it cannot
  tell. One match still applies straight away with nothing to dismiss.
- **And you choose which disc of the set it is, when the track counts cannot
  say.** If the release you picked has two discs with the same number of tracks,
  RE-MOCT now asks instead of assuming, listing each disc with its first track -
  which is what actually tells *Tonight, Tonight* from *Where Boys Fear to
  Tread*. The disc you choose is recorded in `disc.json` as chosen rather than
  guessed. Escape at either question leaves things exactly as they were rather
  than picking for you.
- **`F5` reopens the release and disc questions without asking the network
  again.** The answers are already in memory, so changing your mind costs
  nothing. It comes back to the same question it asked the first time, with the
  cursor on the release - or the disc - you are currently using, rather than at
  the top of the list. If the metadata came from a `Ctrl+F` search instead, the
  list still shows what the disc itself matched, and says which release is
  actually in force above it. Escape leaves everything exactly as it was.
- **Pressing `Ctrl+R` twice now says that nothing changed.** It reads
  `same release as before (4 candidates). F5 to choose.` Each press had always
  been a fresh identical request that quietly replaced the answer with the same
  one, which made it look like it was cycling through possibilities when it never
  was. It also no longer discards a disc you had chosen, which re-applying the
  same release used to do.
- **Scrobbles, the Windows media card and Discord now name the track you are
  actually hearing.** They worked out which disc of a set was playing on their
  own, separately from everything on screen, and got it wrong in two ways.
  A disc you had chosen yourself was ignored, so playing disc 2 track 5 of
  *Mellon Collie* reported disc 1 track 5 - a different song - while the screen
  correctly showed the right one. And if metadata from a previous disc was still
  loaded, they would match the new disc's track count against the OLD album and
  report whichever of its discs happened to have that many tracks: a real
  scrobble named a track by a composer who appears on no other disc of that set.
  They now use the same answer the playlist and the header use. **Scrobbles are
  permanent, so a wrong one is worse than a missing one.**
- **Metadata from a previous disc is dropped when you change discs, and it says
  so.** Swapping a disc while playback was stopped left the old album's details
  loaded, because that path re-reads the disc but was not clearing anything. The
  details then got matched against the new disc by track count, which is how a
  rip could have been filed under the wrong album entirely. Each lookup is now
  remembered against the disc it was made for, and a disc it was not made for
  discards it with a message rather than quietly carrying on. Re-inserting the
  same disc keeps everything, including a release you picked by name that
  deliberately is not what the disc alone would have matched.
- **Nothing is scrobbled from a disc RE-MOCT only guessed at.** When a set has
  two discs with the same number of tracks, it falls back to the first and says
  so on screen in red - but it was still sending those guessed titles to Last.fm
  and ListenBrainz, where they stay. It now sends nothing until you say which
  disc it is, and tells you that is why. The Windows media card and Discord keep
  showing the same thing the screen shows: they are replaced on the next track,
  so blanking them would be less honest than showing what you can already see.
  Discs that are identified normally - which is nearly all of them, including
  every single-disc album - scrobble exactly as before.
- **A release you choose by hand is trusted, and its track list is not checked
  against the disc.** If you pick a release by name with `Ctrl+F`, RE-MOCT uses
  its titles as given. That is deliberate: it is what makes searching by name a
  usable way to fix a bad automatic match. It also means a release whose track
  order differs from the disc will report the wrong titles, and only you can
  tell.
- **See the cover before you rip it, and change it without changing anything
  else.** The rip screen now shows the artwork it is about to use as a picture
  rather than a filename, and `P` opens the full list of images the archive holds
  for that release - which for a box set is thirty-five, including each disc's
  own artwork, where before only one was ever reachable. Choosing one changes the
  art and nothing else: the release, the titles, the disc number and the folder
  name all stay exactly as they are. The list is only fetched when you ask for
  it, so an ordinary rip does no extra work. On a narrow window the preview is
  left out and the screen says so.
  `F5` on the same screen reopens the release list without leaving it - because
  the picture is usually what tells you the release itself was wrong, and the fix
  belongs where the problem showed up.
  Each row shows what the person who uploaded it wrote, because that is the only
  thing that distinguishes one from another - the archive records no image sizes
  at all, and its own type labels disagree with those descriptions often enough
  to be worth ignoring. Nothing links an image to a particular disc, so RE-MOCT
  offers the list and does not guess.
- **`Ctrl+F` metadata search works on Linux.** It was Windows-only for no reason
  that survived inspection - the screen and its key handling were already
  portable - so Linux had no way to correct a wrong lookup at all.
- **Text that is not English renders as itself.** Japanese, Chinese, Korean, Greek
  and Cyrillic titles, artists, albums and filenames were being replaced with one
  `?` per character before they were drawn, so an album by 水田直志 listed as
  `????` in the browser and the playlist. The line at the top of the browser
  showing the current folder was never put through that step, which is why the
  same name could be readable there and unreadable in the rows directly beneath
  it. Everything now goes through the same rule, and that rule no longer decides
  anything based on how many bytes a character takes up - which is what it had
  been doing, and why European text survived and Asian text did not.
  On Windows RE-MOCT chooses its own font, so text renders only if that font has
  the characters: the bundled JetBrains Mono covers Latin, Greek and Cyrillic but
  not Chinese, Japanese or Korean. Point `wingui_font` at a font that covers them
  and the rows will draw. On Linux your terminal's font decides, as it always has.
- **Accented letters keep their accents.** `Müller` was drawn as `Muller` and
  `café` as `cafe`, from a hand-written list of seventeen letters that never
  included `ö`, `ñ`, `å` or `ř` - so one name on screen could lose its accent
  while the name below it kept two. The list is gone and a letter keeps its
  accent, whichever letter it is. **An existing library changes appearance the
  first time you run this version.** Nothing was rewritten and no file was
  touched: the accented spelling is what your tags have said all along, and it is
  what you were always meant to see.
- **Scrobbles carry the real title.** Last.fm and ListenBrainz, the Windows media
  card and Discord Rich Presence were all being sent the same flattened text that
  was drawn on screen, so a Japanese-tagged track scrobbled as `???? - ????` and
  stayed that way in your listening history. They now receive what the tag says.
  This applies to files on disk and to radio alike, and all three ways a station
  can announce a song agree with each other for the first time - one of them had
  always sent the real title and the other two had not, so the same station could
  scrobble differently depending on how it was streaming.
- **The tag editor no longer writes flattened text back into your files.** Opening
  `Ctrl+E` on the track that was playing and saving would store whatever the
  screen had been showing - so saving an untouched field could quietly turn `café`
  into `cafe` inside the file. The editor now starts from what the file actually
  contains.
- **Windows: dragging the window border no longer closes the program.** With
  Japanese, Chinese or Korean text anywhere on screen, resizing the window by
  dragging its edge could shut RE-MOCT down on the spot - reliably, within
  seconds, and with no message. It needed a window wider than 89 characters and
  a double-width character sitting exactly on the boundary where the screen is
  drawn in sections, which is why it only appeared once this release started
  showing those characters instead of replacing them with `?`.
  The fault was in PDCursesMod, the library RE-MOCT uses to draw on Windows,
  which is bundled with the program. A double-width character occupies two cells,
  and the library repairs a redraw that begins part-way into one - but it was
  doing that repair only for the first section of a line, and separately it
  checked the wrong cell when deciding where a section ends. Either one, met by
  a character straddling the boundary, stopped the program. Both are fixed in
  `lib/pdcursesmod/pdcurses/refresh.c`, recorded in that folder's `VENDOR.md`,
  and reported upstream so the fix can eventually come from the library itself.
  That library fix is the whole of it: how RE-MOCT schedules its own drawing was
  never what caused this, and nothing about resizing behaves differently as a
  result.
- **Windows: the screen no longer freezes while you drag the window to a new
  place.** Holding the mouse button and moving the window stopped the display
  dead - for a second or more at a time, worse while music was playing - and it
  caught up only when you paused or let go. RE-MOCT was waiting on a timer that
  Windows only delivers when nothing else is happening, and a held drag means
  something is always happening, so the timer simply never arrived. It now
  repaints from the message Windows sends as the window actually moves, which is
  the same way it has always kept up with a resize, and keeps the timer for the
  case that message does not cover: holding the button still.
  While the window is being dragged, only the parts that can actually change are
  redrawn - the top line, the progress bar and the spectrum. Long names in the
  file and playlist panes stop scrolling until you let go, and if a track changes
  mid-drag the highlight moves when the drag ends.
  One thing this does not fix: pressing the title bar and holding still without
  moving pauses the display for about half a second before anything happens.
  Windows spends that time deciding whether the click was going to be a
  double-click, and it delivers nothing to the program at all while it does -
  every application behaves this way, it is just easier to notice in one with a
  spectrum running. It ends the moment you move.

### Changed

- Recordings of a live stream are named from the station's real title, so a
  station playing Japanese writes Japanese filenames. Characters that a filename
  cannot legally contain are replaced as they always have been. This matches what
  ripping a CD has always done.
- The rip confirm screen's `Disc N tracks` line now reads `Tracks N`. It was
  always a count of tracks, and with a real disc number beside it the old wording
  read as a statement about discs.
- Curly quotes, the various dashes and hyphens, ellipses, bullets and the
  different widths of space are still folded to their plain ASCII equivalents, and
  will stay that way. That is about typography rather than language: `Don’t` and
  `Don't` are the same word, and a terminal can always draw the second one.

## [1.6.0] - 2026-07-27

### Added

- **Hidden tracks at the front of a CD can now be ripped.** Some records put a
  song in front of track 1, in the stretch of audio the disc's table of contents
  does not describe - They Might Be Giants' Factory Showroom hides a minute of
  "Token Back to Brooklyn" there. RE-MOCT now notices when a disc has one and
  shows it as a row above track 1, numbered `00`, with the playlist header
  reporting it separately as `+1 HTOA` so the disc's own track count stays what
  the disc says it is.
  It plays like any other row on the disc. Enter starts it, the now-playing line
  and the playing badge show it, the row lights up, it counts as a play, it
  appears in `[Recently Played]`, and it scrobbles under its own title once
  MusicBrainz has been asked (`Ctrl+R`) - the same conditions every other CD
  track scrobbles under.
  It is never taken as part of a normal rip. Mark it with `u`, the same key that
  marks tracks, and it is written as its own file alongside whatever else you
  marked - mark it together with tracks and you get both, and marking every track
  as well as the hidden one still rips the disc exactly as a whole-disc rip
  always has, cue sheet and all. The file is named after the track when
  MusicBrainz or Discogs knows what it is called, and after the album otherwise,
  so it is never left unnamed. It sorts first, because it is first.
  Nothing verifies this audio and nothing pretends to. AccurateRip and the
  CUETools database both begin at track 1, so neither has ever had anything to
  say about a hidden track, and no verification tag is written for it - a rip
  that never asked has nothing to report. What the rip does record is how the
  read went: if any part of the hidden track could not be read, the log, the
  `disc.json` sidecar and the status line all say how much was replaced with
  silence, because a hidden track that came off the disc incomplete must never be
  handed over looking whole.
  Discs are detected by their table of contents alone, which costs no read and no
  waiting, using the same five-second threshold CUETools uses. An ordinary disc
  with the usual fraction of a second of lead-in is not offered as having a
  hidden track, and never will be.

### Fixed

- Metadata from Discogs no longer shifts every track by one on releases that list
  a hidden track. Discogs puts such a track in the ordinary track list at
  position `0`, and RE-MOCT was renumbering the list from the top, so a
  thirteen-track disc came back with fourteen entries and every title attached to
  the wrong track.

## [1.5.0] - 2026-07-27

### Added

- **Rip only the tracks you want.** With a CD open, mark tracks in the playlist
  with `u` and RE-MOCT rips just those; `U` clears the marks again. Marking
  nothing rips the whole disc exactly as it always has, so if you never press
  `u` nothing about ripping has changed for you. Unmarking the last track goes
  back to ripping everything rather than to ripping nothing, and the rip window
  shows how many of the disc's tracks it is about to take, appearing only when
  that is fewer than all of them.
  Some of what a rip writes describes the disc as a whole rather than the tracks
  you took, so a partial rip leaves those out and says which and why in its log.
  There is no cue sheet, because a cue sheet over part of a disc describes a
  disc that does not exist and cannot be burned back. There is no album volume
  level either, because it cannot honestly be measured from part of an album -
  rip half now and half later and you would end up with two different album
  levels for one album. Per-track volume levels are still written as usual, and
  the disc's table of contents is still saved, since it stays true and records
  what you did not take as much as what you did. CUETools verification checks
  the whole disc's audio as a single number and has no partial form, so it is
  shown as unavailable while only some tracks are marked, rather than quietly
  ripping the whole disc behind your back. Your marks survive opening and
  closing the rip window, and are cleared when you change discs.
- A `[Library]` section in the browser, listing every artist in your music
  folder regardless of how the folders are arranged. RE-MOCT stays a folder
  player - the directory browser is unchanged and still where everything
  starts - and this sits beside it for the times you know the artist and not
  the folder. Opening it the first time reads the tags of everything under your
  music folder, which takes a little while and shows its progress as it goes;
  after that it opens instantly, and it only re-reads files that have actually
  changed. Choosing an artist opens their albums, and choosing an album opens
  its tracks, numbered and with their lengths. The left arrow and the `[Back]`
  row both step back up one level, and the header always says which artist and
  album you are inside. Tracks are ordered by disc and track number, falling
  back to the filename for rips that were never tagged, and albums that share a
  name between two artists stay separate. Coming back up a level puts the cursor
  back on the row you came through rather than at the top of the list.
  A library track behaves exactly like the same file in the folder browser, so
  everything you already know works on it: Enter adds it to the playlist and plays
  it, `a` adds it without playing so you can walk an album picking tracks, `q`
  queues it, `*` favourites it, `u` marks it and `x` converts it, and `;` opens its
  chapters. `a` on an album row takes the whole album in one press, in the order
  the album is listed - disc then track number, falling back to the filename for
  discs that were never tagged - and says how many tracks it added. Tracks you
  already have in the playlist are not added twice, so the count is what actually
  went in rather than the length of the album, and any track that has been deleted
  since the last scan is reported as missing rather than passed over in silence. The `\` search works at all three levels, artists, albums and tracks.
  If a track has been deleted or moved since the last scan, RE-MOCT now says which
  file is missing instead of doing nothing, because the answer is to rescan and
  there was no way to tell that from silence.
- **Search your whole collection with `|`.** Type, and the list narrows as you type -
  across every track you have, not just the folder you happen to be looking at. It
  matches title, artist, album, album artist, genre and the filename, so a rip that
  was never tagged is still findable by its name, and a query with several words
  matches when every word is found somewhere. Press Enter on a result and it plays,
  exactly as it would from anywhere else in the library; `a`, `q`, `*`, `u`, `x` and
  `;` all work on a result too. Accents are handled the way you would want: typing
  `bjork` finds `BJÖRK`, `motley crue` finds `Mötley Crüe`, and `dvorak` finds
  `Dvořák`. `|` works from inside `[Library]` and from the ordinary folder browser,
  because finding a track you have lost should not require going somewhere first.
  `\` is unchanged and still searches the list in front of you - the two sit on the
  same key, shifted: `\` for what you are looking at, `|` for everything you have.
- `[Library]` can be turned off, and told where to look. Two new settings in
  `remoct.conf`: `library=0` removes the section entirely - not a row that refuses
  to open, actually absent, from the browser and from `[Drives]` alike - and
  `library_root=` points it at a folder other than your system music folder. It
  defaults to on, because until you open it the section costs nothing: no scan, no
  index file, no background work, just one row in the browser. Pointed at a folder
  that does not exist, or one it cannot read, it now says which folder and why
  instead of claiming the scan was cancelled. Change the folder between runs and it
  rescans once, says that is what it is doing, and then settles.
- **F12** rescans the library, the same way F12 already refreshes `[Drives]`. The
  library never rescans behind your back - that is deliberate, so opening the
  section is always instant - so this is how you tell it to look again after adding
  or retagging music. It works from any level, and the list you were looking at is
  still the list you are looking at afterwards.
- **Esc** cancels a library scan while it is running, and the section says how to do
  it while it scans. A cancelled scan changes nothing: whatever index you had before
  is left exactly as it was, down to the byte, because a half-finished walk cannot
  tell the difference between a file you deleted and a file it simply has not reached
  yet. The next time you open `[Library]` it says the scan was cancelled, and the
  time after that it tries again.
- Adding tracks from `[Library]` is now instant. It was re-reading the tags of every
  file as it added it, which it already had in the index from the last scan: adding a
  seventeen-track album took about a tenth of a second of pure disk reading, and now
  takes no measurable time at all. The rows that end up in your playlist are
  identical either way - the index and the playlist read tags exactly the same way -
  and if you have retagged a file since the last scan, the playlist shows what
  `[Library]` is showing you, which F12 is there to bring up to date.

- **Edit tags on any file you can see, not just ones in the playlist.** Put the cursor
  on a track anywhere in the browser - a library album, a collection search result, a
  folder, `[FAVs]`, `[Recent]` or `[Books]` - press `i` for track info and `e` to
  edit. Before, that only worked on playlist rows and everything else told you to add
  the track first. Editing a track in the library updates what the library shows
  straight away, including regrouping an album if you change who it is by, so you do
  not have to rescan to see your own change. Playing files still refuse until you
  stop, read-only files say so rather than failing quietly, and podcast episodes are
  left alone because a re-download would throw the tags away.
- **The library can now watch more than one folder.** Music kept on a second drive,
  or in a folder outside your music folder, was invisible to the library and to the
  `|` collection search no matter how much of it there was. Put the cursor on a
  folder in the browser and press `@` to add it; press `@` on one you have already
  added to remove it. A box asks first, because adding a folder starts a scan.
  Removing one takes its tracks out of the library straight away and never touches
  the files. Folders you add are remembered between runs. Adding a folder that is
  already covered, or one that contains a folder you already added, is refused with a
  message rather than quietly doing the wrong thing.
- **A folder that is not there is skipped, not emptied.** If one of your library
  folders lives on a drive that is unplugged, or you rename it, a rescan leaves its
  tracks in the library exactly as they were and tells you it could not read that
  folder. Before, anything the scan could not reach was treated as deleted.
- **Browse by genre with `g`.** Inside `[Library]`, `g` lists every genre in your
  collection and picking one narrows the artist list to it, then albums and tracks
  as usual. Tracks that carry several genres in one tag count under each of them, so
  a track tagged `Pop / Rock` appears under both. Genres separated by `/` or `;` are
  split apart; commas and hyphens are left alone, which keeps
  `Folk, World, & Country` and `Hip-Hop` intact as the single genres they are. A
  track with no genre tag is not filed under an invented heading - it stays
  reachable by artist, album and search. On this collection 35 different genre
  strings become 27 real genres.
- **Two new views on what you have played, with `%`.** Press it inside `[Library]`
  to see your most played tracks with their counts, press it again for everything
  you have never played, and again to go back. Never-played is most of a large
  collection, so it shows the first 500 with the true total beside it. These are not
  `[Recent]`, which is the short list of what you played last; these are the whole
  collection sorted two ways.

### Changed

- Marking a file with `u`, and clearing marks with `U`, now confirm on the status
  line at the bottom left in yellow for a couple of seconds, rather than raising a
  notification. Marking is something you watch while working down a list, so the
  confirmation belongs where you are already looking instead of in a popup.

### Fixed

- **Every ripped track started two seconds late. It no longer does.** RE-MOCT read
  each track from a position 150 sectors - exactly 2.00 seconds - past where the
  track actually begins. Every rip the program has ever produced is affected: each
  track is missing its first two seconds, carries the first two seconds of the next
  track on the end instead, and the final track of a disc ends in two seconds of
  digital silence where the music should be. CD playback started two seconds into
  each track for the same reason.
  The cause was a disc address used in the wrong units. A drive reports where a
  track starts as a running time from the beginning of the disc, which includes a
  standard two-second lead-in; a read command wants that same position counted
  without the lead-in. RE-MOCT took the first number and handed it straight to the
  second, so every read landed 150 sectors late.
  AccurateRip did not catch it, and could not have. The checksum was being built
  from a separate, correctly positioned read rather than from the audio actually
  written to disk, so a rip could verify at the highest confidence the database
  offers while the file on disk was shifted. Verification now runs over the same
  audio that lands in the file, which is how the reference rippers do it, so the
  two can no longer disagree.
  A rip of the same disc is now byte-for-byte identical to the same disc ripped by
  dBpoweramp, all twelve tracks, with AccurateRip confirming every one at
  confidence 200. Disc identification is untouched: the AccurateRip, CUETools,
  CDDB and MusicBrainz disc IDs are computed exactly as before and are unchanged.
  **If you have ripped CDs with RE-MOCT and want them right, they need re-ripping.**
  The two seconds missing from the start of each track are not lost - they sit at
  the end of the previous track's file - but the first track's opening two seconds
  and the last track's closing two seconds were never written at all. There is no
  tool to correct an existing rip in place, and none is planned: the audio that was
  never read cannot be recovered from the files, so re-ripping from the disc is the
  only way to get a correct copy.
- **Rips that never consult AccurateRip no longer claim it failed.** AccurateRip is
  only queried in `[A]` mode. The other three - `[C]` CUETools, `[Y]` Local and `[B]`
  Local 2-pass - never ask it, but they were recording the answer as though the
  lookup had been attempted and failed with a network error. A CUETools rip went
  further and wrote that into every file it produced, so `ACCURATERIP: AR: network
  error` sat permanently in the tags of music that had simply never been checked
  against AccurateRip, and a Local rip logged `no match` beside a checksum of zero
  that was never calculated in the first place. Now a rip that did not ask says it
  did not ask: the log reads `not queried`, the summary counts those tracks
  separately instead of adding them to the not-found total, and no AccurateRip tag
  is written at all, because a rip that never consulted AccurateRip has nothing to
  say about it. `[A]` AccurateRip rips are entirely unaffected, and the CUETools
  verdict itself is unchanged.
- **The track info pane (`i`) now shows the row you have highlighted.** Highlighting a
  file in the browser and pressing `i` used to show a track from the playlist instead
  of the one under the cursor, so the pane looked stuck on an unrelated song. It now
  follows the cursor through every listing - library artists, albums and tracks,
  collection search results, `[FAVs]`, `[Recent]`, `[Books]` and ordinary folders -
  and where a row is not a file at all, such as an artist or a folder, it says so
  plainly rather than showing something unrelated. Editing tags with `e` still works
  on playlist rows exactly as before; on a browser row it now declines and tells you
  to add the track first, rather than editing a different file than the one on screen.
- **Split play counts are now repaired, once, on the next start.** The reading fix
  below made the right number appear; this fixes the stored data, so a track that had
  two separate tallies now has one and every future play adds to it. On this
  collection 17 tracks were affected and not a single play is lost in the merge - the
  totals before and after are identical. **A backup of your settings file is written
  first**, as `remoct.conf.statbak` beside it, and RE-MOCT says so on the status line
  the one time it happens. If anything looks wrong afterwards, quit RE-MOCT, rename
  `remoct.conf.statbak` over `remoct.conf`, and start it again - you are back exactly
  where you were. The backup is written only once and is never overwritten by a later
  run. Nothing else in the file is touched, and no play history is discarded: stats
  for tracks you have deleted, or that live outside your library folders, are kept.
- **Play counts were being split in two, and the count shown was the wrong one.**
  RE-MOCT recorded plays under the exact path a track was opened by, and the same
  file opened from a folder, a playlist and a favourite could produce differently
  capitalised paths - so one file ended up with two separate tallies. On this
  collection 17 tracks were affected, and a track played 95 times showed as 73 or as
  22 depending on which tally was found first. Worse, a track whose only tally was
  stored under different capitalisation than the way you opened it read as never
  played at all. Counts are now added together, so the number shown is the number of
  times you actually played the file. This is a reading fix and nothing stored has
  been altered.
- The browser pane now always shows the row the cursor is on. Scroll down a long
  listing, go somewhere else and come back, and the pane used to return to the top
  of the list while the cursor stayed where you left it - so the highlighted row was
  off the screen and the arrow keys appeared to do nothing until you had scrolled
  back down to find it. The view now follows the cursor wherever it moves and
  whatever moved it: returning to a section, stepping between artist, album and
  track levels, rescanning with `F12`, searching, deleting a station, feed,
  favourite or bookmark, and resizing the terminal smaller. This was never specific
  to `[Library]` - it applied to any long listing, including a large folder,
  `[FAVs]`, `[Recent]`, `[Books]` and a podcast's episodes - but the library made it
  easy to hit, being the first section that routinely runs to hundreds of rows. The
  view moves as little as it has to, so a row that is already visible never shifts
  the pane. The playlist pane, which has always behaved this way, is unchanged.
- Compilations no longer shatter. A various-artists album used to appear in
  `[Library]` as one album per track, filed under a different artist each time, so a
  40-track eighties compilation became forty one-track albums under forty artists.
  They now group together under `Various Artists`, one row, with each track showing
  who performed it. On this collection that removed about a hundred artist rows that
  should never have been there. An album is treated as a compilation when it has no
  album-artist tag, or one saying something like `Various` or `Soundtrack`, and at
  least three different track artists - so an album with guest features on it, like
  a Gorillaz record with six credited artists, stays where it belongs rather than
  being scattered. Nothing about your files changes; this is how they are read.
- Opening `[Library]` is faster, and noticeably so on a large collection. Building
  the artist list was sorting one entry per track rather than one per artist: with a
  hundred thousand tracks that was about sixty milliseconds every time the section
  was opened or rescanned, and it is now about three.
- The left arrow now does the same thing as the `[Back]` row in every section,
  and leaving a section no longer moves you to a different folder. Previously the
  left arrow only really worked in the folder browser: in `[FAVs]`, `[Radio]`,
  `[Books]` and `[Recently Played]` it dropped you out of the section and, on the
  way out, moved you up to the parent of the folder you had been browsing - so
  you came back somewhere you had not been. In `[Podcasts]` it skipped past the
  show you were inside and left the section entirely, with no way to step back
  from a show's episodes to your list of shows. Now the left arrow steps back one
  level where a section has levels, leaves the section where it does not, and
  always returns you to the folder you were actually browsing. Every section's
  header also says how to leave it; four of them did not say before.
- In `[Radio]`, a saved station could stop playing when selected. After using the
  station search and then leaving `[Radio]` and coming back, the section drew your
  saved stations while still treating them as search results, so pressing Enter
  quietly did nothing at all. Two of these leftover search states were not being
  cleared; both are now.
- The `[FAVs]` header said `f:fav/unfav`. The favourite key is `*`; `f` toggles
  ReplayGain. The one section whose whole purpose is favourites was naming the
  wrong key for managing them.
- In `[Recently Played]`, the row at the top of the list is now labelled `[Back]`
  however you got there. Opening it from `[Drives]` labelled that row `[Drives]`,
  but it has always returned to the folder browser rather than to the drive list,
  so the label named somewhere it did not go.
- `[Drives]` now has a `[Back]` row, and the left arrow leaves it, the way every
  other section already worked. It was the one section with no way out: there is
  no parent directory to rise to from a list of drives, so the left arrow did
  nothing there, and the only exits were opening a drive or jumping sideways
  into another section. Whichever folder you were browsing when you opened it
  was simply unreachable again. Both now return you to it.
- Opening an older playlist no longer closes RE-MOCT. A .m3u or .pls written
  years ago, or by another program, stores its text in the Windows ANSI encoding
  rather than UTF-8, so an accented or punctuated filename inside it is not
  valid UTF-8. Handing one of those lines to the system's path handling raised
  an error that nothing caught, and the player exited on the spot - not a failed
  load, an exit. Any playlist naming a file with an accent in it could do it,
  which is to say a great many playlists that predate this one.
  Those lines are now converted to UTF-8 as they are read, so the track loads
  and plays instead of merely failing quietly, and a line that still cannot be
  made sense of is skipped and counted with the other missing files rather than
  taking the rest of the playlist down with it. Playlists already written in
  UTF-8, including everything RE-MOCT saves itself, are read exactly as before,
  byte for byte.
- A track added from the library no longer turns up twice in the playlist when it
  is already there. RE-MOCT has always refused to add a file the playlist already
  holds, but on Windows it decided that by comparing the two paths letter for
  letter, so the same file reached as `C:\Users\...` and as `c:\users\...` looked
  like two different files and got two rows. It is one file, Windows treats it as
  one file, and RE-MOCT now does too, quietly, exactly as it always did for a file
  you added twice from the same place. This was never only a library problem - the
  folder browser could do it to itself, and a saved playlist could come back with
  the same track in it twice - so the fix is in one place and every route into the
  playlist gets it. Playlists that already carry a track under both spellings lose
  the second copy the next time they load, which is a row that was never a
  different track.
  Two things this deliberately does not do. It does not touch different formats of
  the same song: `song.flac`, `song.opus` and `song.mp3` are three separate files
  and all three still go in, which is the whole point of keeping them. And on Linux,
  where two filenames differing only in capitals really are two different files,
  nothing changes at all - both still add.
- The play queue is unaffected, and that is on purpose: the queue is an order to
  play things in rather than a list of what you own, so asking for the same song
  twice in a row is a reasonable thing to want and still works.
- **`g` now closes the genre list as well as opening it.** It used to be a one-way
  door: once you were looking at genres, nothing inside `[Library]` took you back to
  the plain artist list, and the only way out was to leave the section entirely and
  come back. Pressing `g` a second time now returns you exactly where you pressed it,
  and the left arrow and `[Back]` agree with it. `%` already worked this way, and
  this is `g` catching up. The one cost, said plainly: leaving `[Library]` from the
  genre list now takes two presses instead of one, because each press of the left
  arrow undoes exactly one thing, which is how it behaves everywhere else.
- **The left arrow could stop working entirely.** Pressing `%` for the stat views and
  then `|` to search, then coming back, left the left arrow doing nothing at all -
  permanently, until you went somewhere else. `[Back]` was dead alongside it. It only
  needed two keypresses from opening the section, and it is fixed.
- **Genres written two ways are one genre.** `Post Punk` and `Post-Punk` were two
  rows; they are now one, listed under whichever spelling more of your files use, and
  opening it shows everything from both. Nothing is split to achieve this, so
  `Hip-Hop` is still one genre and not a "Hip" and a "Hop", and
  `Folk, World, & Country` is still itself and not filed under `Folk`. Your files are
  not touched, the tags are not rewritten, and a rescan produces exactly the same
  index it did before - this only changes which row a track is listed under.
- **Sections no longer throw you out when a folder changes on disk.** RE-MOCT
  watches the folder you are browsing and relists it when something appears there,
  which is right in the file browser and wrong everywhere else - it was still
  running while you were inside `[Library]`, `[Radio]`, `[Podcasts]`, `[FAVs]`,
  `[Recent]` or `[Books]`, and the relist tore the section down and dumped you back
  in the folder browser. On Linux, with the music on a shared folder from the host,
  it happened by itself about a second after opening the section, which is where it
  was found. It was never only a Linux problem: on Windows the same thing happened
  as soon as anything actually wrote into the folder you had been browsing - a
  podcast finishing its download into it, or a rip writing a track. Only `[Drives]`
  had been protected. The file browser still notices changes and still refreshes,
  which is the part that was always meant to happen.
- `?` now covers `[Library]`. Sixteen slices of it had gone in without the help pane
  ever mentioning the section existed, so there was no way to find out from inside
  the program that you could browse by artist, search everything you own with `|`,
  add a folder with `@`, or that `e` in the info pane edits tags. It says what exists
  and which key reaches it; the per-list detail stays in the header of the list it
  applies to, where it was already right.

### Internal

- The browser's section rows are now built from one list everywhere. `[Drives]`
  had its own hand-written copy of them, so the `[Library]` switch would have had
  to be applied in two places that must agree - which is the same way `[Library]`
  once ended up rendering at the bottom of the pane. Same rows, same order, one
  list.
- Groundwork for the library view: the metadata index, its on-disk cache format,
  and the artist/album/track queries the browser will read from. Nothing is
  wired to it yet, so there is no user-visible change in this entry - the index
  has no scanner to fill it and no screen to draw it. It is recorded here
  because the version now reads 1.5.0, and a build that says so should say why.
- More library groundwork: the scanner that fills that index. It walks the music
  folder, reads tags, and refreshes what it already knows by re-reading only the
  files that actually changed. Still nothing wired to a screen. The list of
  audio file types the player will open now lives in one place instead of two,
  which is a change with no visible effect today and one fewer way for the
  library and the playlist to disagree about what is playable later.

## [1.4.1] - 2026-07-25

### Changed

- Installing from source no longer builds the test tools, so a first install
  finishes considerably sooner. install.sh now builds the player and its
  streaming plugin and stops there; the forty-odd test programs that ship with
  the source are of no use in running RE-MOCT, and waiting for them to compile
  was pure delay for anyone who just wanted the player. Pass --with-tests to
  build them alongside it, or --tests-only to build only the test tools without
  installing anything. Building by hand with cmake is unchanged and still
  includes the tests, so existing build directories and scripts carry on
  exactly as before.
- CUETools rip mode now records its verdict in the files it produces, and says
  plainly that the verdict covers the whole disc. Ripping with [C] computes a
  CRC32 across the disc and checks it against the CUETools database; that result
  used to appear on screen and then be gone. Every track from the rip now
  carries the verdict and the disc ID it was checked under, so a rip can be
  re-checked later without reading the disc again. The verdict is one result for
  the whole disc, unlike AccurateRip which reports each track separately with a
  confidence count, and the wording on screen and in the rip log now says so.
  The [C] menu entry no longer claims no network is required, because the
  database check is an online lookup; only [Y] and [B] work entirely offline.

### Fixed

- The Discord activity timer no longer jumps back to zero partway through a
  radio song. Stations relabel the song they are already playing, moving a
  featured artist between fields or changing the spacing, and that was read as a
  different song starting: the timer restarted mid-song, sometimes more than
  once. The same song is now recognised through a relabel, the way scrobbling
  already recognised it, so the timer keeps running. A genuine change to a
  different song still updates everything as before, and artwork arriving a
  moment after a song starts now refreshes the cover without disturbing the
  timer.
- The Discord activity timer now restarts when a track does. Playing a track
  again left Discord counting up from the first play, so a repeated three minute
  song would show six, then nine, then longer, with no relation to where the
  track actually was. It resets on every replay now, whether the track looped
  under repeat-one, was started again from its row, or was a CD.
- Replaying a track now scrobbles again, instead of being silently dropped.
  Scrobbling recognised a track by its artist and title, so playing the same one
  a second time looked like the play it had already counted and was skipped.
  Repeat-one never scrobbled past the first pass, and neither did restarting a
  track after stopping it, or pressing enter on the row already playing. All of
  them now count, for files and for CD alike. Each pass still has to earn it by
  playing past the usual threshold, so a looping track scrobbles once per pass
  rather than once per restart, and each scrobble carries its own start time,
  which is what makes repeats legitimate rather than duplicates. Radio is
  unchanged: a station that relabels the same song mid-play is still counted
  once.
- The documentation describing how your credentials are stored was wrong, and is
  corrected. The README, the website, and the privacy policy all still said
  scrobbling credentials sat in the configuration file as plaintext. That stopped
  being true when credential protection landed, and the privacy policy put it
  most strongly, saying anyone with read access to the file could read those
  secrets. All three now describe what actually happens: which fields are
  protected, that Windows uses DPAPI bound to your user account, that the Linux
  side is obfuscation rather than encryption, and which fields genuinely do stay
  plaintext. Nothing about how credentials are stored changed here - only the
  description of it, which had been understating the protection and overstating
  the risk at the same time.
- The example configuration in the README and on the website was invented rather
  than copied from a real file, and several of the keys in it do not exist:
  nothing reads or writes `repeat`, `crossfade_ms`, `theme`, `vol`, or
  `eq_gains`. Anyone who copied those examples was editing keys that could never
  take effect. Both are now a trimmed extract of a real generated configuration,
  with the values that need explaining described underneath rather than invented
  inside. The website also pointed at the wrong configuration directory and did
  not mention the Linux location at all.
- The website still described CUETools mode as requiring no network, and still
  listed the rip output as FLAC and MP3 only. The database check is an online
  lookup, and the tagged formats have included Opus, WavPack, and M4A for some
  time. Both corrected, along with the CUETools verdict and disc ID now being
  listed among the tags a rip writes.

## [1.4.0] - 2026-07-24

### Added

- Podcast episodes now show chapters published by the feed, not only chapters
  embedded in the audio file. Many shows carry a chapter list alongside each
  episode; pressing `;` on such an episode shows it - even before the episode is
  downloaded, fetched on demand over the network with a brief "Loading
  chapters..." while it lands. A downloaded episode keeps its chapters offline:
  they are saved beside the audio when it downloads, so an episode pulled at home
  still has its chapters on a train with no signal. Selecting a chapter needs the
  episode on disk to play from that point ("Download the episode to play from a
  chapter"), but viewing the list never does. Chapters that come with the audio
  file itself still take precedence, and an episode that publishes none says so
  honestly. A cached chapter list is refreshed if the show moves it or after a
  week, so a corrected list is picked up without a manual refresh.
- Queued tracks now crossfade. Jumping to a queued track - and from one queued
  track to the next - used to hard-cut even with crossfade on; only the return
  to the playlist after the queue drained ever faded. Now every queue transition
  fades like a normal track change, using the same crossfade length. The queue
  still behaves as before otherwise: queued tracks play first, then playback
  returns to the playlist. Queueing a track during an already-running fade still
  cuts (that fade is already sounding), and removing a queued track before it
  starts means the fade goes to whatever is actually next.
- `remoct --version` and `remoct --help` (also `-V` and `-h`). Until now every
  argument was treated as a file or folder to play, so asking the program what
  version it was launched it instead. Both flags now print and exit without
  opening an audio device or taking over the terminal, which is what a packaged
  install expects when it checks itself after installing. The help lists the
  usage and points at `?` for the key bindings.
- An `install.sh` for building and installing from source on Linux. It builds a
  release, installs the player and its streaming plugin to a prefix (default
  /usr/local, `--prefix` for anything else), and asks for elevation only when
  the destination actually needs it. `--no-build` installs an existing build,
  `--link` points the installed command at your build tree for development, and
  `--uninstall` removes exactly what was installed.

### Changed

- CUETools rip mode now records its verdict in the files it produces, and says
  plainly that the verdict covers the whole disc. Ripping with [C] computes a
  CRC32 across the disc and checks it against the CUETools database; that result
  used to appear on screen and then be gone. Every track from the rip now
  carries the verdict and the disc ID it was checked under, so a rip can be
  re-checked later without reading the disc again. The verdict is one result for
  the whole disc, unlike AccurateRip which reports each track separately with a
  confidence count, and the wording on screen and in the rip log now says so.
  The [C] menu entry no longer claims no network is required, because the
  database check is an online lookup; only [Y] and [B] work entirely offline.
- Crossfade is now configurable - and off by default. A new `crossfade` key in
  remoct.conf sets the fade length in seconds; 0 (or absent) means no fade, the
  MPD convention. Until now every transition faded over a fixed two seconds with
  no way to change or disable it, which damaged gapless album transitions. Album
  listeners get clean gapless boundaries out of the box; set `crossfade=2` to
  keep the old behaviour. Values are clamped to 0-30 and a malformed value falls
  back to off.
- Next and previous now navigate under repeat-one, and behave the same as each
  other. Pressing n used to replay the repeating track while p skipped backward -
  an inconsistency, not a design. Both now move through the playlist normally
  with repeat-one staying on, and whatever ends up playing becomes the track
  that repeats.

### Fixed

- The chapter list (`;`) now works from the file browser - `[Books]`, plain
  directories, and downloaded podcast episodes - not only from the playlist. It
  used to answer "no chapters" for a book browsed in `[Books]` without ever
  looking at the file; the same book showed its chapters fine from the playlist.
  Selecting a chapter starts playback at that chapter, wherever the list was
  opened from, and an explicit chapter choice wins over a stored resume
  position - picking chapter 1 of a half-finished book starts at chapter 1, not
  at the old bookmark. (Podcast episodes now also show chapters published by the
  feed, described under Added - so an episode you have not downloaded can show
  its chapters too.)
  and starting the app again restored the mode on screen but not in the audio
  engine, so the engine-side repeat safeguards sat inert until the repeat key
  was pressed once. The restored mode now reaches everything it should.
- A queued track no longer stutters its first moment when it starts at a
  tape-speed track end. With playback speed set off normal, the end-of-track
  handoff started the queued track and then immediately restarted it from zero,
  doubling the first fraction of a second - audible on a quiet intro.
- The OS media controls now show the real duration while a CD plays, instead of
  duration 0. The in-app progress bar was always right; only the OS card read
  from the wrong clock.
- The OS media controls now show real track information for a CD that has no
  MusicBrainz match, instead of keeping the previous track's details on screen.
  The card shows the same track title the playlist shows for the disc and the
  CD's own clock. Unmatched CD tracks still never scrobble - a track number is
  not a song identity.
- Reaching the end of the playlist now stops playback cleanly. With repeat off,
  the last track used to finish and then hang - the player stayed stuck showing
  the finished track at full duration with the play indicator still up, and the
  only way out was stopping it by hand. Playback now goes to stopped at the end,
  the same as pressing next past the last track always did.
- Repeat-one no longer bleeds the next track. With crossfade on, a track set to
  repeat could be heard mixing with the following track for the whole crossfade
  before looping back to itself, and it recurred on every loop. Repeat-one now
  loops cleanly and silently, whatever else is queued up behind it.
- Queued tracks now play while repeat-one is on. Queueing a track with repeat-one
  active could leave it stuck in the queue indefinitely, because the repeating
  track never signalled that it had ended. The queue drains normally again.
- Windows: the OS media controls (lock screen and the volume/media flyout) now show
  "RE-MOCT" as the app instead of "Unknown app". On launch RE-MOCT ensures a
  Start-menu shortcut to itself exists carrying its application id (the silent,
  no-installer way Windows resolves an app name); it heals the shortcut if the exe
  moved. Cosmetic only and best-effort - it never blocks or affects startup, and
  Linux is unaffected.
- Podcast episode rows: the new/downloaded/in-progress/played state marker and the
  resume time now stay pinned while a long title scrolls, instead of marqueeing off
  with the text. The state is readable at every scroll position.
- A playing podcast episode now shows the show's cover art on the OS media controls
  (Windows and Linux) and in Discord Rich Presence, instead of the audio file's
  embedded picture or a mistaken album lookup. An `.m4b` episode no longer resumes
  twice (the audiobook and podcast resume no longer both fire on it).

### Changed

- Podcasts: add a feed with `a` (was `/`).
- Durations display as `H:MM:SS` (or `M:SS` under an hour) instead of raw seconds -
  the Track Info pane now shows `3:12`, not `192s`, and reads sensibly for long
  podcast episodes and multi-hour audiobooks. Display only; saved positions and
  playlist/cue files are unchanged.
- Searching a list with `\` and finding nothing now reports it in the status line
  (naming the query and which list was searched, e.g. `No match for "…" in browser:
  Music`) instead of a pop-up toast - so a focus-aware miss reads clearly and a
  wrong-pane search is obvious.
- Entering a podcast feed shows a "Loading …" working state in the status line, in
  the same voice as download progress, instead of a toast; it stays up for the whole
  fetch of a large feed.
- Finished-operation status messages - a completed rip, ReplayGain scan, or convert -
  now linger about 5 seconds, matching a finished podcast download.

### Added

- Mark a podcast episode played or unplayed by hand: `y` on an episode toggles its
  state, and the row marker updates. It is a status change only - your resume
  position and the downloaded file are left exactly as they were.
- Find and subscribe to new podcasts by search, not only by pasting a feed URL.
  Press `/` in the `[Podcasts]` section to search the Podcast Index directory;
  matches appear in the same list as your feeds and Enter subscribes, returning to
  your feed list with the show added. It uses your own free Podcast Index API key:
  the first time you press `/`, RE-MOCT offers to open the signup page or let you
  enter a key and secret (shown on screen so a launcher that cannot open a browser
  is not a dead end), and the secret is protected at rest like the Last.fm one.
  Every failure degrades to a status-line message: no key, a wrong key or a drifted
  system clock, a network drop, or zero results never blocks pasting a URL, and a
  search never freezes the interface. Already-subscribed shows are named, not
  duplicated.
- The `\` search-results list now takes PgUp/PgDn/Home/End for fast movement
  through large result sets.
- `\` now searches the list in the focused pane, not always the playlist. In the
  file browser it searches the current view - and because every browser section
  (`[Podcasts]` feeds and episodes, `[Radio]`, `[Books]`, `[FAVs]`, `[Recent]`,
  `[Drives]`, and plain directories) shares one list, they all gain search at
  once; the file browser had none before. Matching is case-insensitive over the
  text shown on the row; a single hit jumps straight to it, several open the same
  pick-list as playlist search, and Enter lands on the row with the browser still
  focused. Playlist search is unchanged. If the list is rebuilt while a result
  overlay is open, the overlay closes rather than jump to a since-moved row.

### Added (podcasts)

- A new `[Podcasts]` section in the browser sidebar, alongside `[Radio]` and
  `[Books]`. Press `/` inside it to paste a podcast feed URL; RE-MOCT fetches and
  parses the feed and, if it is a valid podcast, subscribes to it and shows the
  show by title. Subscriptions are saved and persist across restarts.
- Open a subscribed feed with Enter to see its episodes - title, date, and length
  per row - newest first, with the usual PgUp/PgDn/Home/End paging. `[Back]`
  returns to the feed list. Remove a feed with `d` or `Del`, like a radio station.
- Feeds are fetched in the background, so subscribing to or opening even a very
  large show never freezes the interface. A feed that cannot be fetched or is not
  a real podcast reports the problem and changes nothing.
- Play an episode by selecting it: RE-MOCT downloads it (with an on-screen
  percentage, like a CD rip) and then plays it, so you get full seeking, the real
  duration, and embedded chapters. The transport controls (pause, seek, volume)
  work as they do for any track.
- Episodes remember where you left off. Come back to a half-finished episode and
  it resumes at your position; two episodes in progress keep their own positions.
  The list marks each episode new, in-progress (with the resume time), or played,
  and an episode that reaches the end is marked played and stops (it does not
  auto-play the next one). Positions and states are saved across restarts.
- Queue episodes for offline listening: Shift+D on an episode downloads it for
  later (without playing). The queue holds up to 5 and downloads them one at a
  time, in order, each row showing its percentage while it works and "queued"
  while it waits; a download that fails is retried up to three times, then skipped
  so one bad episode never stalls the rest. Downloaded episodes are marked so, and
  play instantly and fully offline.
- Delete a downloaded episode with d or Del to free space - your resume position
  and played state are kept, so re-downloading picks up where you left off.
- If you press play on an episode while a different one is still downloading,
  RE-MOCT asks whether to wait (queue it to play next) or play now (interrupt the
  download, which restarts later).
- A playing episode shows its cover in the art pane - the episode's own image if
  it has one, otherwise the show's poster - as truecolor half-blocks, just like
  album art for music. The show art is cached to disk, so a downloaded episode
  still shows its poster offline. A show with no art simply leaves the pane empty.
- In `[Podcasts]`, the info pane follows the highlighted row - playing or not. It
  shows the highlighted show's poster (feed list) or the highlighted episode's
  cover and title (episode list), never whatever music track the playlist last
  pointed at. A playing episode's own cover shows when you browse away from the
  podcast pane, so the pane still follows now-playing elsewhere.

### Security

- The sensitive Last.fm and ListenBrainz credentials in `remoct.conf` (the shared
  secret, the session key, the in-flight auth token, and the ListenBrainz token)
  are no longer stored as plaintext. On Windows they are encrypted with DPAPI, tied
  to your Windows user account; on Linux they are obfuscated with a machine-derived
  key. The API key and usernames stay plaintext, so the file is still easy to read
  and diff. This protects against casual disclosure - synced folders, backups,
  pasted logs, screen shares - not against software running as your own user.
- Because the protection is bound to the machine and user, the four protected
  fields no longer carry over if you copy `remoct.conf` to another machine or user
  account; you re-authenticate there. An existing plaintext config keeps working
  and upgrades to the protected form on the next save.

## [1.3.1] - 2026-07-20

### Changed (iHeart re-pin - F6)

- The F6 re-pin modes are renamed by what makes them fire, and the re-pin now
  requires ad evidence instead of duration alone: `off` never re-pins, `ad-escape`
  fires only on hard ad evidence (a paid spot id or spot churn), `hybrid` (the new
  default) fires on that evidence or when the stalled window actually contains ad
  segments, and `timed` keeps the old duration-only behaviour. The old duration-only
  escape treated a long talk show like a stuck ad pod and silently re-joined the
  stream every ~3 minutes through entire shows - hybrid rides talk out and still
  escapes real ad pods.
- The immediate ad-onset re-pin is gated the same way, so a mid-show discontinuity
  marker no longer triggers a pointless re-join.
- Saved re-pin settings migrate automatically: the old `on` and `smart` modes both
  become `hybrid`. The old 35-second `on` floor is retired; all active modes share
  the ~2.5-minute floor.
- F6 now confirms the new mode in the status line (matching F2's style, drawn
  in yellow) and is listed in the `?` help pane. Ctrl+K confirms its feed
  switch the same way. The transient lower-left mode tag on the now-playing
  row is gone - it repeated what the status line already says.

### Added (iHeart re-pin - F6)

- New F6 mode `live-edge`: follow the live edge the way the web player does.
  Drift itself is the trigger - when playback falls behind the edge during ad-free
  programming (a countdown or long talk block), it re-anchors automatically instead
  of sitting on stale audio until a manual re-pin. No ad logic, always current
  (including ads at the edge); the tradeoff is a smaller effective buffer, so it is
  twitchier on a laggy connection than the escape modes. A healthy stream never
  triggers it.

### Added (convert)

- The convert pop-up (`x`) now transcodes whole playlists, not just single
  files and folders: [4] converts every file in the current playlist pane and
  [5] converts every file a focused playlist file references, both through the
  same audio encoder and format picker as [1]-[3]. Output lands next to each
  source file. Stream and CD entries are skipped (the row shows how many).
- Save the current playlist pane to a container with `Shift+S`: type a `.m3u`,
  `.m3u8`, `.pls`, or `.xspf` name and the format is chosen from the extension.
  When the browser cursor is on a playlist file, `Shift+S` opens a small pop-up
  to reformat that file into M3U8, PLS, or XSPF (written next to the source,
  auto-suffixed so it never overwrites); the plain pane save is still one press
  away with `[S]` inside the pop-up. Stream and CD entries are skipped - they do
  not belong in a portable playlist file.

### Fixed

- On Windows, dragging the window by its title bar no longer freezes the display
  until you let go - the spectrum and marquee keep animating during the move,
  matching how a resize drag already behaved.
- The now-playing marquee and the spectrum keep animating while a pop-up is open
  (convert, playlist save, rip confirm, rec panel, MusicBrainz search) instead of
  freezing until it is dismissed; the pop-up stays crisp on top.
- In the Awesome theme, the spectrum strip lines up with the panes above it - its
  left and right edges now match the browser and playlist borders instead of
  overhanging, and the stray empty bar slot at the right edge is gone (it stays
  gone across terminal resizes).
- The text-entry cursor stays in the input field (save, goto, load, radio search,
  and the rest) instead of blinking in the panes when opened on an idle screen.
- On Linux, the save prompt and the goto bar's tab-completion no longer insert a
  backslash as a path separator (a backslash is a valid filename character there);
  both now use the platform separator, so saving a playlist and drilling into
  directories produce valid paths. Windows is unaffected (still backslashes).
- Closing a pop-up or menu no longer leaves stray cells in the inter-pane gutter;
  the dismissed overlay's footprint is repainted without the full-screen flash the
  Ctrl+L workaround caused.

## [1.3.0] - 2026-07-18

Feature release: Opus and WavPack playback.

### Added (iHeart re-pin control)

- **F6 cycles the iHeart re-pin mode: off, on, smart.** off plays through ads
  continuously like the web player; on re-pins out of every long break (the
  previous always-on behaviour); smart rides out short breaks and re-pins only
  long ad pods. The mode persists across restarts and is independent of the
  Ctrl+K feed toggle (raw vs web-player), so you can pair, e.g., web-player feed
  with smart re-pin.
- **Persistent feed and re-pin indicator.** The lower-left of the now-playing row
  shows the current iHeart modes in yellow, e.g. "digital - smart" or "raw - off",
  replacing the transient Ctrl+K toast. iHeart streams only.
- **Re-pin lands closer to the song start.** On a re-pin out of an ad, if the
  fresh stream shows a clean ad-to-music boundary, playback now primes from the
  song's first segment instead of a couple of segments behind the live edge, so
  less of the incoming song's opening is lost. Falls back to the previous
  live-edge behaviour when no clean boundary is visible.

### Changed (iHeart re-pin default)

- **The default re-pin mode is now smart** (previously the re-pin always fired on
  every long break). On upgrade, iHeart playback rides out short ad breaks and
  re-pins only long pods. Press F6 to choose off or on.

### Documentation

- **Clarified font selection per platform, and made `wingui_font` discoverable.** On
  Windows RE-MOCT sets its own font via the `wingui_font` config key (default a bundled
  JetBrains Mono Nerd Font); on Linux it uses the terminal emulator's font. README and
  BUILD.md now document both mechanisms and the Ctrl+N icon toggle. `wingui_font` is now
  written to the config (empty by default, with the same bundled-default behaviour) so
  it can be found and set. No behaviour change.

### Added (AAC/M4A output)

- **Rip, convert, and record to AAC in an MP4 (.m4a) container.** M4A joins the
  output formats as row 6 (digit key 6) in the rip and convert pickers and as a
  Format choice in the recording panel. AAC-LC only. It uses the FDK-AAC encoder
  already bundled with RE-MOCT, so no new library or DLL ships. Output is a
  standard, seekable, tagged .m4a that plays in RE-MOCT and other players.
- **Per-format AAC quality, VBR or CBR.** The rip and convert format editor and
  the recording panel expose an AAC quality axis: VBR on a 1-5 ladder (5 best,
  default 4), or CBR at 96/128/256/320 kbps via the [M] mode toggle - the same
  editor MP3 and Opus already use. Rip and recording keep independent AAC
  settings, saved to the config.
- **Tags, cover art, and ReplayGain on .m4a.** Title, artist, album, track,
  AccurateRip, and ReplayGain are written as MP4 atoms; cover art is written as a
  covr atom (rip, convert carryover, and recording).

### Changed

- **The recording panel's Copy option moved from key 3 to key 4.** The Format
  rows are now Opus (1), MP3 (2), M4A (3), and Copy (4); Copy stays the last,
  as-broadcast option. For an AAC broadcast, Copy remains the better choice than
  recording to M4A - it captures the original frames with no re-encode.

### Added (rip log)

- **The rip log now states which outputs are the verifiable master.** Each
  selected format is listed as "lossless - verifiable master" or "lossy -
  derived copy", with a Master line in the header and summary. Precisely
  worded: AccurateRip/CTDB verify the disc read; lossless outputs retain
  the verified audio bit-for-bit, lossy outputs are transcoded copies of
  the same verified read. A lossy-only rip says plainly that it has no
  verifiable master.

### Fixed

- **Long station names no longer clip the recording panel.** A station name
  wider than the recording panel used to overrun the modal's right border into
  the pane behind it. The Station and output-directory fields now clamp to the
  panel width, and a long station name scrolls within its field so the whole
  name is readable.
- **Recorded cuts keep their cover art when split-hold is on.** A recorded
  song could ship without its cover even though the art showed correctly in
  the now-playing pane. With the split hold active (the default), a cut stays
  open briefly past the next song's start; the next song's art arriving in
  that window used to overwrite the pending image before the held cut was
  written, so the finished file went out coverless. Each song's art is now
  held separately by title, so a cut always embeds its own cover.
- **Radio cover art now refreshes reliably.** Two staleness sources fixed:
  a track's art could go permanently missing when its lookup finished during
  a metadata dip (an ad break or LIVE stretch) while a recording was active -
  switching stations and back was the only recovery; and a single transient
  network failure on a song's first art lookup used to blank that song for
  the whole session. Art now recovers on the song's return, and failed
  lookups retry after a cooldown instead of never - while genuinely
  art-less songs are still looked up at most once per cooldown window.

- **MP3 ReplayGain and AccurateRip tags are now written in the standard
  form other players read.** Previously the whole "KEY=value" text landed
  in the tag frame's description with an empty value - RE-MOCT could read
  its own files (see the ReplayGain fix below) but foobar2000-class players
  and CUETools saw nothing. New rips and recordings write a proper
  description/value split; the tag names and values are unchanged. Existing
  files are not modified and still read fine in RE-MOCT.
- **MP3 files now honor their ReplayGain tags.** MP3s ripped by RE-MOCT
  carried a correct gain value that the player never applied - MP3 tracks
  played at full level while their FLAC and Opus siblings played
  gain-adjusted. The stored gain is now read and applied on playback.
  Heads up - this is audible: existing ripped MP3s will now play at their
  corrected (usually lower) volume, matching their FLAC siblings.

### Added

- **Convert audio files to another format.** Press x in the file browser to
  convert a single file, every audio file in the current folder (one level, not
  subfolders), or a set you have marked. Press u to mark or unmark the
  highlighted file and U to clear all marks; marked files show a marker and a
  count in the browser, and marks stay put as you move between folders so you can
  gather a set and convert it in one go. The convert picker reuses the same
  format and quality controls as ripping (FLAC, MP3, WAV, Opus, WavPack, with the
  per-format bitrate and CBR/VBR choices). Existing tags and the embedded cover
  art carry over to the new file, so a converted track keeps its artwork even
  when moved away from a folder image. Output is 44.1 kHz; a higher-rate source
  is resampled, and the picker
  warns before converting one. Converting never overwrites the source or an
  existing output (those are skipped), and conversion runs in the background so
  playback continues.
- **Per-format bitrate and a CBR/VBR toggle for MP3 and Opus.** The rip
  confirmation modal and the recording panel now let you tune each lossy
  format's quality on its own row. Move the row cursor with Up/Down, change the
  value with Left/Right, and press M to switch a row between constant and
  variable bitrate. MP3 offers the V0-V9 quality scale in VBR mode and a
  96/128/256/320 kbps choice in CBR mode; Opus offers the same bitrate choice in
  either mode. FLAC, WAV, and WavPack rows have no bitrate and are unaffected.
- **Recording keeps its own quality settings, separate from ripping.** Recorded
  radio can be right-sized (for example Opus 96 kbps) without changing the
  high-quality settings a CD rip uses, and the reverse. The recording panel
  defaults to Opus 96 kbps and MP3 V5.

- **OS media controls.** RE-MOCT now appears in the operating system's own
  media surface and responds to its transport keys. On Windows the now-playing
  title, artist, and cover show in the volume/media overlay and on the lock
  screen, and the keyboard media keys (play/pause, next, previous, stop) and
  the on-screen scrubber drive playback. On Linux it exports the standard MPRIS
  interface, so playerctl and desktop media widgets read the now-playing and
  drive playback the same way. Position and duration are reported so the
  scrubber tracks and can seek. Seeks route through the same smoothing the
  in-app seek keys use. On by default; turn it off with "os_media_control=0" in
  the config. Cover art shows on the card: a local file's embedded picture, or a
  radio track's cover (the station's own art, or the same iTunes/Deezer lookup
  the Info pane uses), falling back to the RE-MOCT logo when a track has none.

- **The help pane scrolls with Home, End, PgUp, and PgDn** (in addition to
  j/k), so the full keybinding list is reachable on a short terminal.
- **Batch ReplayGain scan** (Ctrl+O in the file browser): point it at a
  folder and it computes and writes track gain for every supported audio
  file - FLAC, MP3, Opus, WavPack, and M4A/M4B - using the same loudness
  math as the CD ripper, so batch-tagged and ripped files agree exactly.
  Runs in the background with progress and cancel; already-tagged files
  are skipped (re-runs only touch new files) unless you choose force
  re-tag at the prompt. WAV files are noted and skipped (the format goes
  untagged, matching rip behavior). One-time heads up: MP3s tagged by
  RE-MOCT before the tag-format fix carry their gain in a form other
  players cannot read - the scan detects those as untagged and rewrites
  them in the standard form, so a first run may touch MP3s you thought
  were already tagged. That is the fix reaching your existing library.
  Track gain only; album gain is a possible follow-up. This is a
  decode-bound scan - expect a few seconds per track on a first full run.
- **Recording continues through a playback pause.** Pausing while recording
  now mutes only what you hear - the broadcast keeps being captured, with no
  silence gap and nothing lost; on resume you rejoin the live broadcast.
  (Previously the paused-over airtime was silence in the file and gone for
  good - the recording panel said so.) Requires the updated streaming
  plugin; with an older plugin the old behavior and the old honest note
  remain. The plugin interface grew compatibly - existing plugins keep
  working unchanged.
- **Split hold for recordings** - radio metadata tends to fire a little
  early, guillotining the previous song's outro. The recorder now holds the
  cut boundary by a configurable offset (default 1200 ms, "Split hold" in
  the recording panel, "split_offset_ms" config key) so the closing cut
  keeps its tail. Honest limit: cuts approximate the broadcast - the hold
  trims typical metadata earliness but cannot create clean seams the
  station's own segues and crossfades never had.
- **Ad-aware recording** - the recording panel gains an "Ad segments"
  choice. Save (default) routes segments the station marks or titles as
  non-song (ad breaks, station IDs, live/talk stretches) into an ads/
  subfolder with timestamped names, keeping your song folder clean without
  deleting anything. Discard skips writing them entirely - and shows a
  running "ads skipped" count while recording plus a summary at stop, so
  you can tell it is working (and tell if it is over-firing). Heads up:
  Discard trusts the station's metadata - on a station that mislabels
  songs, a real song can be lost; that is the trade you opt into, and the
  panel says so at the toggle. Titles that do not parse at all are always
  kept in the main folder in both modes.
- **Recorded cuts now embed cover art.** Stream recordings reuse the same
  cover lookup the radio Info pane already does (station art, then the
  iTunes/Deezer song search) and embed the image in each cut's tags - MP3
  and Opus both, and it works whether or not the art pane is open. Strictly
  best-effort: a slow or failed lookup never delays or drops a capture, and
  under the same 1-2 second metadata slop an edge cut may miss its cover -
  it will never carry the wrong one.
- **Stream recording** (Ctrl+E while a radio stream is playing): capture the
  station you are listening to straight to disk. The panel picks the output
  format (Opus at the configured bitrate, default, or MP3 - the broadcast is
  already lossy, so lossless output is deliberately not offered), toggles
  split-on-track-change, and sets the output folder (default:
  Music/re-moct/recordings/, beside your rips - override with the new
  "rec_dir" key; "rec_format" and "rec_split" set the startup defaults).
  Each song is cut and tagged from the station's own now-playing metadata
  (title, artist, per-track ReplayGain, a station credit) and named
  Artist - Title; cuts with missing or unreadable metadata fall back to a
  station-plus-timestamp name. Honest limits, stated up front: song
  boundaries come from the broadcaster's metadata and typically land within
  1-2 seconds of the real change, so edges can carry a moment of the
  neighboring track; the first and last cuts of a session are partial
  (marked in the filename); and pausing playback while recording leaves a
  silence gap - the paused-over airtime is not captured. A [REC] indicator
  shows in the title bar whenever a recording is running, and recording
  stops cleanly (finishing its current file) when you stop the stream,
  switch stations, or quit.
- **Record as broadcast (Copy mode).** A third recording format alongside
  Opus and MP3: capture the station's own encoded audio to disk with no
  re-encoding at all. The cut carries the exact broadcast bytes - MP3
  stations save to `.mp3`, AAC stations to a tagged `.m4a` - so there is no
  second-generation quality loss and the recording plays in RE-MOCT and any
  standard player. Each cut is tagged from the now-playing metadata (title,
  artist, station credit, cover art) just like the re-encode modes, and
  split-on-track-change, the split hold, and ad handling all work the same;
  boundaries snap to whole compressed frames (well under the metadata slop).
  The panel shows the live codec next to the Copy row and greys it out on the
  rare older streaming plugin that cannot supply the encoded feed. Two
  deliberate notes: copy cuts carry no ReplayGain tags (re-encode mode
  remains the one that computes and writes per-track gain), and they keep the
  broadcast's own sample rate rather than resampling - that fidelity is the
  point. Set it as the startup default with `rec_format=copy`.
- **Opus playback** (`.opus`): full decode/seek via libopus + libopusfile.
  Opus files were already browsable but silently failed to play; they now
  play, seek, show correct duration, and read tags. Opus ReplayGain
  (`R128_TRACK_GAIN`, including the -23 to -18 LUFS reference rebase) is
  applied correctly - previously a tagged Opus file would have played muted
  with ReplayGain enabled.
- **WavPack playback** (`.wv`): full decode/seek via libwavpack - 16/24/32-bit
  integer and float files, at any sample rate, with a **WV** file-type column
  label. Hybrid (lossy) `.wv` files play at their encoded quality; `.wvc`
  correction sidecars are not read (planned).
- **BPM detection** now works for `.opus` and `.wv` files too.
- **Choose rip output formats**: the rip dialog now has a format list -
  toggle FLAC and MP3 with the number keys (1, 2) before picking a rip mode.
  The header shows a live "Out:" summary, lossless formats carry a "*"
  master marker, and deselecting everything disables the rip keys until at
  least one format is checked. The selection lasts for the session; set the
  startup default with the new "rip_formats" config key.
- **WavPack rip output**: the fifth and final rip format - lossless
  compressed audio with a "*" master marker (toggle with 5, config token
  "wavpack", new "wavpack_mode" key: fast/normal/high/very_high, default
  normal). Fully tagged in APEv2 including cover art and standard
  ReplayGain. With this the rip dialog reaches its full form: five formats,
  any combination, all written from a single verified disc read.
- **Opus rip output**: the rip dialog gains a fourth format - Opus at a
  configurable VBR bitrate (toggle with 4, config token "opus", new
  "opus_bitrate" key, default 128 kbps). Fully tagged including cover art,
  with ReplayGain written in Opus's native R128 dialect - the exact inverse
  of the player's R128 read, so ripped Opus and FLAC land at the same
  playback loudness.
- **WAV rip output**: the rip dialog gains a third format - untagged
  bit-exact 16-bit PCM (toggle with 3, config token "wav"). WAV carries no
  tags, cover art, or ReplayGain by format; the dialog marks the row
  "(untagged)". Lossless, so it carries the "*" master marker.
- **Rip quality is configurable**: new "flac_level" (FLAC compression 0-8,
  default 5) and "mp3" (LAME VBR quality V0-V9, default V0) config keys.
  Defaults match the previous fixed settings exactly, and the dialog shows
  the active values next to each format.
- **Ogg Vorbis playback** (`.ogg`): full decode/seek via libvorbis +
  libvorbisfile. Like Opus, `.ogg` files were already browsable but silently
  failed to play; they now play, seek, show correct duration, and read tags
  (including standard ReplayGain). BPM detection works for `.ogg` too.

### Changed

- **Opus decode is now native float** (matching the new Vorbis backend): the
  decoder hands float samples straight through instead of quantizing to
  16-bit first. ReplayGain behavior is unchanged.
- New library dependencies: libopus, libopusfile, libopusenc, libwavpack,
  libvorbis (all BSD-3-Clause; see THIRD-PARTY-NOTICES.md) - libopusenc backs
  Opus rip and convert output. On Linux, MPRIS media control uses sd-bus from
  libsystemd (libsystemd-dev); Windows media control (SMTC) needs no extra
  package.

## [1.2.0] - 2026-07-10

Feature release: the MOC-parity milestone - list page navigation, a playlist
cursor-position readout, an optional file-type column, and a rewritten
spectrum visualizer. With this release RE-MOCT matches and goes beyond MOC's
feature set.

### Added

- **List page navigation** (**PgUp** / **PgDn** / **Home** / **End**): move by
  a page or jump to the top/bottom of the browser and playlist. Cursor-only -
  nothing plays or reorders.
- **Cursor position in the playlist header**: **[3/12]** shows which row of
  how many the cursor is on.
- **File-type column** (**Shift+F**): toggles a per-row FLAC/MP3/etc. column
  in the playlist, MOC-style. Off by default, remembered across runs.
  (Shift+F rather than a bare F-key: Linux terminals grab F11 for fullscreen.)

### Changed

- **Rewritten spectrum visualizer**: a real FFT replaces the old approximate
  transform, which aliased everything above ~5.5 kHz - the top bars were
  noise, not signal. The spectrum is now accurate across the full range and
  far cheaper to compute, with per-band normalization and a perceptual tilt
  so quiet ranges stay readable and each track's real mastering character
  shows.

[1.3.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.3.0
[1.2.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.2.0

## [1.1.3] - 2026-07-09

Feature release: playlist search, CD eject from the TUI, drive-list refresh,
and a fix for CD drives that held the tray locked after playback.

### Added

- **Playlist search** (**\\**): type a query and jump to a matching track.
  Matches artist + title as shown, case-insensitive. A single match jumps
  directly; multiple matches open a pick list (**Enter** to jump, **Esc** to
  close). Cursor-jump only - the playlist is never filtered or reordered.
- **CD eject from the TUI** (**Shift+E**): in **[Drives]**, a highlighted CD
  drive with a disc shows a ⏏ hint; **Shift+E** ejects it - stopping playback
  and cleaning up its playlist rows first if that disc is loaded. Ejecting
  during an active rip is refused. Drives whose firmware refuses software
  eject report so honestly (stop playback and use the drive button).
- **F12 refreshes the drive list**: hot-plugged USB/optical drives appear
  without a restart; the cursor stays on the entry it was on.

### Fixed

- CD drives that hold a soft media-removal lock after reads (the
  HL-DT-ST/LG/HLDS family) now release the tray for physical-button eject
  after stop, instead of needing repeated presses - the lock is explicitly
  cleared before every drive-handle close.

[1.1.3]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.3

## [1.1.2] - 2026-07-09

Fix release: two follow-playing / playlist interaction bugs found in real use.

### Fixed

- Moving a playlist track (**K** / **J**) across the playing track's position no
  longer steals the cursor onto the playing track mid-move; deleting a row above
  the playing track no longer snaps the cursor either. Moving the playing track
  itself still carries the cursor along.
- The chapter list (**;**) now opens for a highlighted book in the playlist, not
  only the currently-playing file - browse a book's chapters before playing it.
  **Enter** on a chapter of a browsed book starts playing that book at that
  chapter; the title bar and **,** / **.** chapter jumps stay keyed to the
  playing track's own chapters.

[1.1.2]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.2

## [1.1.1] - 2026-07-08

Fix release: the playlist keymap change (move-track is now **K** / **J**), a
follow-the-playing-track toggle (**F3**), and a batch of fixes - a stopped CD no
longer unloads, the cursor follows the playing track across every source, tag
saves are honest about failure, and cover art keeps its colours across theme
changes.

### Changed

- **Move-track keys are now K / J** (was u / D); **u**, **U**, and **D** are no
  longer bound. **d** still deletes. Frees the lowercase keys and matches the
  j/k movement family.
- The title-bar **[CD]** tag and album name now persist while a disc is loaded
  but stopped - a stopped disc is still a loaded disc.

### Added

- **F3 - follow the playing track** (default on): the playlist cursor tracks the
  now-playing row on every track change - manual, auto-advance, file, CD, or
  radio. Turn it off to browse freely while music plays; announcements and
  scrobbling are unaffected by the toggle.

### Fixed

- **Stopping a CD no longer unloads it.** The track list and MusicBrainz titles
  survive a stop (they used to vanish ~6 seconds later); play, **Ctrl+R** lookup,
  and **Ctrl+Y** rip all work on a stopped disc by reopening the drive on demand.
  The drive is left untouched while stopped, so it never spins up idle; a
  transient drive hiccup on reopen retries instead of unloading the disc, and a
  disc ejected while stopped is detected (and the list cleared) on the next
  action.
- **The playlist cursor and lit-row indicator now follow the playing track across
  every source transition** - song->radio, CD->radio, file<->CD, and both
  auto-advance paths. Previously the indicator could stick to (or the cursor
  snap back to) a stale row after switching source; three related bugs, one
  root cause, all fixed.
- **Cover art keeps its colours.** Art no longer discolours after a theme change
  or reload (Ctrl+T / ~ / F7 / F8), and on covers too busy for the colour-pair
  budget the overflow now picks the nearest existing colour instead of a wrong
  one.
- **Tag saves are honest.** A failed save (e.g. the file is locked by playback)
  now warns and leaves the UI unchanged instead of showing success while the
  disk kept the old tags.
- The **Ctrl+Y** rip and **Ctrl+F** search overlays are themed in Awesome mode
  (they rendered unthemed/plain before).
- The playlist cursor can no longer end up highlighted but scrolled offscreen
  (radio-add, CD-eject, and similar paths); **d**-delete on an unrelated row no
  longer stops a playing stream.

[1.1.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.1

## [1.1.0] - 2026-07-05

Feature release: cover art in the Info pane, a segmented "80s LED" spectrum mode,
an optional PDCursesMod wingui/GDI render backend for Windows (truecolor,
borderless fullscreen), more Awesome themes, and a batch of input-latency and
navigation fixes.

### Added

**Interface**
- Cover art in the Track Info (i) pane, rendered as half-block cells: embedded art
  for local files, and for radio the station-supplied cover (iHeart) or an
  iTunes/Deezer song lookup, falling back to the RE-MOCT logo. Decoded off the UI
  thread and cached, so opening the pane and toggling tag-edit never stall.
- KITT scanner: a Knight-Rider sweep across the idle gap in the radio status bar,
  theme-coloured via the visualizer roles.
- Spectrum styles (**F2**): the classic solid bars, or an 80s graphic-EQ "LED" look
  (stacked half-block segments coloured by height). The spectrum now fills the full
  width with uniform single-column bars at any terminal size.
- Awesome themes: 18 named truecolor palettes (adds **Matrix**, digital-rain green);
  **F7** / **F8** cycle to the previous / next palette.

**Windows (PDCursesMod wingui build)**
- Optional GDI render backend (`-DREMOCT_PDCURSES=ON`) that draws the TUI in its own
  window with guaranteed truecolor for Awesome mode, an OS-matched dark title bar,
  and process-private bundled-font loading. See [BUILD.md](BUILD.md).
- **Alt+Enter** toggles borderless fullscreen (covers the taskbar); the window
  remembers its size across launches.

### Changed

- The radio station label now shows in the top bar on Linux too (was Windows-only).

### Fixed

- Input latency: a keypress now takes effect in the same frame instead of waiting up
  to ~80ms for the next input poll, so pane switches and navigation feel immediate.
- Esc no longer stalls ~1s before closing a pane on Linux (ncurses `ESCDELAY`).
- The Info pane no longer blocks the UI thread while decoding cover art (async + cached).

[1.1.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.1.0

## [1.0.0] - 2026-07-04

Initial public release. RE-MOCT is a terminal music player, CD ripper, and
internet-radio client for **Windows and Linux**, built on a clean core/platform
boundary with a **loadable plugin architecture**.

### Added

**Local playback**
- MP3, FLAC, OGG, WAV, AAC/HE-AAC, and `.m4b` audiobooks (chapters + `[Books]` nav)
- Gapless playback, configurable crossfade, and varispeed
- Repeat (track/all), shuffle, seek, volume, 10-band equalizer
- ReplayGain tag support; per-track play-count and last-played tracking
- LRC lyrics, tag editor (read/write via TagLib), queue, bookmarks, favorites, goto bar

**CD playback & ripping**
- Red Book CD playback with MusicBrainz disc lookup
- Ripping in three modes - AccurateRip (network CRC verify + drive-offset), CUETools
  Database (offset-immune CRC32), and Local - producing FLAC + MP3 with embedded cover
  art, EBU R128 ReplayGain tags, C2 error-pointer detection, and per-rip logs
- AccurateRip CRCv1/v2 computed per the whipper/CUETools reference; the 150-sector
  disc preamble is honored as designed

**Internet radio & streaming**
- RadioBrowser (radio-browser.info) station search and playback
- ICY/SHOUTcast streaming with live StreamTitle metadata
- iHeartRadio via HLS, with now-playing reconciliation and a digital (web-player)
  rendition path

**Scrobbling & presence**
- Last.fm and ListenBrainz scrobbling + now-playing
- Discord Rich Presence (album art via iTunes) over local IPC

**Interface**
- Two modes: **Classic** (a faithful MOC homage) and **Awesome** (Ctrl+T - comet
  progress bar, sub-cell visualizer, breathing animations)
- Column-aware UTF-8 rendering via the ncurses wide API; theming (`theme.conf`)

**Cross-platform & architecture**
- Runs on Windows (MSYS2 UCRT64) and Linux (Debian Trixie); every platform call is
  behind a seam (HTTP, IPC, notifications, CD access, plugin loading) with a
  Windows + Linux implementation
- The streaming source is a real loadable plugin (`remoct_stream.{so,dll}`) driven
  through a frozen C ABI - *"fix iHeart and ship without rebuilding the host"* - with
  a deterministic byte-identity test proving the loaded plugin matches compiled-in

### Diagnostics

- Opt-in NDJSON deep-analysis log for iHeart streaming (**Ctrl+A**)
- Experimental iHeart minted-profileId A/B probe (**Ctrl+P**), off by default; when
  armed it evaluates an anonymous digital-handshake identity in the deep log. The
  shipped anonymous path is unchanged when the probe is not armed.

[1.0.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.0.0

[1.6.3]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.3
[1.6.2]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.2
[1.6.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.1
[1.6.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.6.0
[1.5.0]: https://github.com/RadMageIRL/re-moct/releases/tag/v1.5.0
[1.4.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.4.1
[1.4.0]: https://github.com/RadMageIRL/re-moct/releases/tag/1.4.0
[1.3.1]: https://github.com/RadMageIRL/re-moct/releases/tag/1.3.1
