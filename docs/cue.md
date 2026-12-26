# Cue sheets

New in 1.7.0-dev.1, a development candidate that is not released.

RE-MOCT reads cue sheets and plays the tracks they describe. A track of a cue sheet is a
region of an audio file: it starts at one sample and ends before another. Everywhere else in
the program it is an ordinary track.

## Using them

- A `.cue` file is listed in the folder browser. `Enter` opens it like a folder:

  ```text
  CUE: The Album
    ..
    01 First Song                 3:58
    02 Second Song                4:12
  ```

  `Enter` plays the track under the cursor, `a` adds it to the playlist without playing,
  `q` queues it, `*` makes it a favourite, `x` and `u` convert and mark it, `..` or `Left`
  goes back to the folder with the cursor on the sheet.
- `a` on the `.cue` row adds the whole album. `remoct album.cue` on the command line does the
  same, and a playlist file may name a `.cue` to stand for its album.
- A FLAC or WavPack file that carries a cue sheet of two or more tracks opens the same way on
  `Enter`, and `a` adds its tracks. To add such a file as one long track, turn the sheet into
  an external `.cue` or remove the tag.
- A track whose audio file is missing is listed in grey and says why when you try to play it.

## Where a sheet can come from

| Source | What it gives |
|---|---|
| A `.cue` file | Everything: titles, performers, boundaries, one file or many |
| A `CUESHEET` tag in a FLAC (Vorbis comment) or WavPack (APEv2) file | The same, as text inside the file. Its `FILE` line is ignored: the audio is the file that carries the tag |
| FLAC's own `CUESHEET` metadata block | Boundaries and ISRCs only. It has no titles, so tracks are named `Track 01`, `Track 02`. Used only when the file has no text sheet |

When a FLAC file has both, the text sheet is used, because it has the names.

## What is read

| Command | Use |
|---|---|
| `FILE "name" TYPE` | The audio file of the tracks that follow. The type word (`WAVE`, `MP3`, ...) is ignored; the file's real format decides |
| `TRACK nn AUDIO` | A track. Tracks of another kind (`MODE1/2352` and the like) are skipped |
| `INDEX 01 mm:ss:ff` | Where the track starts |
| `INDEX 00 mm:ss:ff` | Where its pregap starts. See below |
| `TITLE`, `PERFORMER` | For the album before the first `TRACK`, for a track after it. A track without a performer takes the album's |
| `REM DATE`, `REM GENRE` | Year and genre of every track |
| `REM DISCNUMBER`, `REM TOTALDISCS`, `REM DISCID`, `REM COMMENT`, `CATALOG`, `ISRC`, `FLAGS`, `SONGWRITER` | Read. `ISRC` and the disc number go into the tags of an exported track |
| `REM REPLAYGAIN_TRACK_GAIN` inside a track | That track's ReplayGain |
| `PREGAP`, `POSTGAP` | Read and not acted on: they name silence that is not in the file, and RE-MOCT plays the file as it is |
| `INDEX 02` and higher | Ignored: they divide a track, they do not bound one |
| `CDTEXTFILE` | Ignored. The file it names is never opened |

Commands are recognised in any letter case. Lines may end in LF, CRLF or CR. A title may
contain quotation marks; the text runs from the first to the last one on the line.

### Times and boundaries

A cue time is minutes, seconds and frames, 75 frames to the second. Minutes may have more
than two digits, for an image longer than 99 minutes. RE-MOCT plays at 44100 Hz, so one cue
frame is exactly 588 samples and every boundary is a whole sample: nothing is rounded.

- A track runs from its `INDEX 01` to the `INDEX 01` of the next track in the same file, or
  to the end of the file.
- A pregap (`INDEX 00` to `INDEX 01`) therefore plays as the end of the track before it, as
  it does on the disc.
- **Hidden audio before track 1** is offered as track `00`, "Hidden Track", in two cases: the
  sheet keeps it in a file of its own (`INDEX 00` under one `FILE`, `INDEX 01` under the
  next, which is how RE-MOCT's own rips write it), or track 1 starts more than five seconds
  into the file.
- Tracks that follow each other in one file play on with no break: the file is not opened
  again and the decoder is not repositioned at the boundary. For a 44.1 kHz lossless file
  the samples are the file's own; for any other file they are exactly what playing the whole
  file gives.
- When a crossfade is set, and when the next track to play is not the one that follows in
  the file (shuffle, a jump, another album), the next track gets a decoder of its own and is
  positioned at its first sample. For AAC files that position can be off by a few
  milliseconds, because that decoder seeks to the start of a block.

### Text encodings

UTF-8 (with or without a mark) and UTF-16 (with a mark, or recognised by its zero bytes) are
read as they are. A sheet in none of these is taken for one of Shift_JIS, GBK, Big5, EUC-KR,
Windows-1251 or Windows-1252, by decoding it each way and judging which result looks like
text: kana for Japanese, hangul for Korean, the most frequent characters for the two forms
of Chinese, runs of Cyrillic letters, and otherwise Western.

This is a guess. A sheet with two or three short titles can be read wrong. Then either save
the sheet as UTF-8, or name the encoding in `remoct.conf`:

```ini
cue_encoding=shift_jis
```

Values: `auto`, `utf-8`, `shift_jis`, `gbk`, `big5`, `euc-kr`, `windows-1251`,
`windows-1252`. A named encoding that does not fit a sheet falls back to the guess.

## What a sheet can make RE-MOCT open

A cue sheet is text from anywhere, so it is given little:

- A `FILE` line can only name an **audio file of a supported type, in the folder of the sheet
  or below it**. An absolute path, a drive letter, a network name or a path with `..` is cut
  down to its file name, which is then looked for beside the sheet.
- Anything with `://` in it is refused. Nothing is downloaded because a sheet names it.
- When the named file is not there, RE-MOCT looks for the same name in another letter case,
  then for the same name with another audio extension, lossless first. This is how a sheet
  that says `album.wav` finds `album.flac`. The substitution is shown on the status line.
- A sheet larger than 1 MB, a line longer than 4096 bytes, a field longer than 1024 bytes and
  tracks beyond the 999th are refused or cut. A sheet that can not be read at all leaves the
  browser where it was, with a message.

## Settings

| Key | Default | Meaning |
|---|---|---|
| `cue_hide_sources` | `0` | `1`: the browser hides the audio files a cue sheet of the same folder covers, and adding a folder takes the sheet's tracks instead of those files. Only a sheet that can be read hides anything |
| `cue_encoding` | `auto` | The encoding of sheets without a mark |

With the default, a folder add (`a` on a folder, or a folder on the command line) takes
audio files and ignores cue sheets, as before.

## The library

`[Library]` lists an album that is one audio file by its tracks when a cue sheet beside it
divides that file. A sheet that only lists files which are tracks already changes nothing
in the library: the files are indexed as they always were. RE-MOCT's own CD rips are of that
kind, so nothing about them moves. Sheets inside audio files are not read by the library.

## Exporting tracks

Convert (`x`) takes cue tracks as sources: the track under the cursor, or the marked ones.
Each is written beside the sheet as `NN - Title.ext`, tagged from the sheet, with the cover
of the album file. A file that exists is never written over. Output is 44.1 kHz and 16 bit
like every conversion, so from a CD image to FLAC, WavPack or WAV the samples are unchanged;
from a high resolution image they are converted, and the panel says so.

## Limits

- Tags of a cue track can not be edited from RE-MOCT. Edit the sheet.
- `.lrc` lyrics files are not looked up for cue tracks.
- Sheets inside audio files are looked for in FLAC and WavPack files only, and only when
  you open or add such a file: `cue_hide_sources` and a folder add do not look inside files.
- A saved playlist stores a cue track as `<sheet path>#cue=NN`. Other players will not
  understand that line.
- Ripping a CD to one file with a cue sheet is not offered. RE-MOCT's rips are one file per
  track, with a cue sheet that lists them.
