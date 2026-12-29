# Testing the experimental engine by hand

For the branch `experimental-detachengine` only. **This is an experiment, not a release.** Its
program is called `remoct-x`; it runs beside an installed RE-MOCT and shares no settings, no
log and no name with it. Automated tests run on a silent device,
so they say nothing about the sound. What is open is at the end of this page.

## Build one that can be heard

Dependencies as in [BUILD.md](../BUILD.md).

| Windows, in the MSYS2 UCRT64 shell | Linux |
|---|---|
| `cmake -S . -B build -G Ninja -DREMOCT_PDCURSES=ON -DREMOCT_STATIC_PROBE=ON -DREMOCT_BUILD_TESTS=OFF` | `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DREMOCT_BUILD_TESTS=OFF` |
| `cmake --build build` | `cmake --build build` |
| `cp /ucrt64/bin/libfdk-aac-2.dll /ucrt64/bin/libebur128.dll build/bin/` | |

The commands below are typed in `build/bin`. In PowerShell write `.\remoct-x`, on Linux
`./remoct-x`. First: `remoct-x --version` must say `x.detach`. If it does not, stop: it is
another program.

## Where things are

| | Windows | Linux |
|---|---|---|
| Settings and playlist | `%APPDATA%\RE-MOCT-X\remoct.conf` | `~/.config/RE-MOCT-X/remoct.conf` |
| Log | `%TEMP%\remoct-x-<date>.log` | `~/.local/state/re-moct-x/remoct-x-<date>.log` |
| Rips, recordings, podcasts | `re-moct-x` in your Music folder | the same |

It starts with empty settings. Accounts (Last.fm, ListenBrainz) have to be set up in it again.
Leave them out unless you test them: what is scrobbled from here is a real scrobble.

## How to stop it

| | |
|---|---|
| The engine, from anywhere | `remoct-x shutdown` (exit code 0; `status` then says that no engine runs, exit code 3) |
| The engine, from the attached interface | `Ctrl+Q`, then `S` |
| Only the interface | `Ctrl+Q`, then `D`: the music goes on |
| If it does not answer | Windows: `taskkill /IM remoct-x.exe /F`. Linux: `pkill -x remoct-x`, and `pkill -9 -x remoct-x` if that does nothing. The session is saved half a minute after a change, so little is lost |

**The engine has no window.** If music plays and you see no program, it is the engine:
`remoct-x shutdown`.

## 1. By itself (5 minutes)

| Do | Expect |
|---|---|
| `remoct-x` and play an album | The player as you know it |
| In a second terminal: `remoct-x status`, `remoct-x pause`, `remoct-x resume` | One line about the track; the player follows |
| `Ctrl+Q` | It ends without the question about detaching, and nothing is left running: `status` ends with exit code 3 |

## 2. The engine and the command line (5 minutes)

| Do | Expect |
|---|---|
| `remoct-x --daemon` | The prompt is back at once |
| `remoct-x play "D:\Music\Some Album"` | It plays, with no window |
| `remoct-x status`, `next`, `seek 1:00`, `volume 60`, `queue list` | Each does one thing and ends |
| Close the terminal, open another one, `remoct-x status` | It still plays |
| `remoct-x --daemon` a second time | It says that an engine is running, exit code 4 |

## 3. The interface on the engine (10 minutes)

| Do | Expect |
|---|---|
| `remoct-x attach` | The whole interface, with the track that plays, at the place where it is |
| Next track, volume, equaliser, `?`, the browser, the library | As in the player |
| `Ctrl+Q`, `D`; then `remoct-x attach` | The music goes on without a break; everything is there again |
| Attach, then close the window with the mouse (Linux: close the terminal) | The music goes on |
| Attach in two terminals, change the volume in one | The other shows it |
| Start a long track, attach, detach, attach again quickly some ten times | The sound does not stutter |
| `Ctrl+Q`, `S` | Engine and interface end |

## 4. A CD beside the playlist (10 minutes, with a disc in a drive)

| Do | Expect |
|---|---|
| A playlist of files, one of them playing; load the CD from `[Drives]` | The CD is shown in the place of the playlist; the file plays on; `F4` shows the playlist, whole |
| `Enter` on a track of the CD; `Ctrl+Q`, `D` | The CD plays; nothing is attached any more and it goes on, also at the change of the track |
| `remoct-x status`, `remoct-x cd list` | The track by name, and `>` before it |
| `remoct-x attach` | The CD is on the screen, on the row that plays; `F4` shows the playlist as it was |
| `remoct-x cd resume` | The file goes on at the place where the CD interrupted it |
| `remoct-x cd add 1 2`, then `remoct-x queue list` | Two more rows at the end, nothing else is changed |
| Take the disc out, put another one in, `Enter` on one of those rows | It says that this CD is not in a drive; what plays goes on; the other disc is not played in its place |

## 5. What only a person can check

Each of these is open: the automated tests use imitations and cannot answer them.

| What | How | Look or listen for |
|---|---|---|
| **The sound** | A continuous album, three tracks, on the engine with nobody attached | No gap, click or stutter, also at the moments of attaching and detaching |
| **Hours** | Leave the engine playing for an evening, use the computer | It still plays; the position is right |
| **Sleep** | Let the computer sleep while it plays, wake it | It goes on or it says why not; `status` answers |
| **A device that goes away** | Unplug the headphones or the USB device, plug it in again; switch the default device | It goes on on the other device, or says so |
| **Exclusive mode** (Windows, bit-perfect on) | Play on the engine, attach and detach | The status line keeps its mark, and no other program can take the device |
| **A CD in a drive** | Play a live album from track 1; detach; let two changes pass; eject | Each track is heard to its end; after eject the engine stops and says so |
| **Media keys and card** | Windows: the volume flyout or the lock screen. Linux: the desktop's player control | One entry, the right title, the keys work with nobody attached |
| **Discord** | Discord running, presence on (`Ctrl+D`) | One activity, also with two interfaces attached |
| **Scrobbling** | A test account, three tracks, nobody attached | Three scrobbles, none twice |
| **A second account on this computer** | Windows: sign in as another user while your engine plays, `remoct-x status` there. Linux: `sudo -u other ./remoct-x status` | "No engine is running", exit code 3. That account can start one of its own. (CI does this with two accounts and the command line; what is left is two people with sound and media keys) |
| **Remote sessions** | Start the engine over SSH, log out, log in, `remoct-x status` | It still plays. If systemd ends your processes at logout, `loginctl enable-linger` is needed |

## When something is wrong

Write down the time and what you did, `remoct-x status --json`, and keep the log of that day.
The log names tracks and stations and their addresses: read it before you post it anywhere.
