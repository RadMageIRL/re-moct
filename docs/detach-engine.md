# The detachable playback engine (experimental)

**This branch, `experimental-detachengine`, is an experiment.** It is not a release, it is not
merged anywhere, and its builds are not for distribution. It starts from the cue sheet
candidate 1.7.0-dev.1 and reports itself as `1.7.0-dev.1-x.detach.N`.

## The goal

```text
TUI Client       CLI Client
     |                |
     +-------+--------+
             |
       Local IPC
             |
    Playback Engine
             |
       Audio Output
```

A playback engine that owns the playback state and keeps playing when its terminal goes
away, with the terminal UI and a command line as clients. Standalone use stays one process
and stays the default.

## Why it is done in small steps

Counted in the tree this branch started from: the UI calls 72 functions of the audio
manager from 348 places and 41 functions of the playlist from 196 places, and everything
that must happen while music plays is driven by the UI's key loop (a wait of up to 80 ms
for a key, then the work). There is no place to cut that with one stroke. So the order is:

1. **A clock and a lock of the engine's own** (done, `include/Engine.h`).
2. Engine work moves out of the UI into the engine, one piece at a time (done so far: the
   advance policy, arming, and the first of the services, see "The services" below).
3. Commands and events, in the same process, until the UI needs nothing else for transport
   (done: every start, every transport key, every change to the playlist and the queue; see
   below).
4. Only then a local transport (named pipe, Unix socket), the command line, attach and detach
   (built: see "Other processes" below; the attached view is a small one, and why is said there).

Each step leaves a program that passes the whole test suite and behaves as before when
used standalone.

## Step 1: the clock and the lock

`Engine` owns what needs nothing from a screen: polling the audio manager, arming the next
track, and the policy for what plays when a track ends (moved unchanged from `main.cpp`).
`Engine::tick()` does these. The UI loop calls it where it did that work itself, and a
thread of the engine's own calls it every 10 ms in between.

The audio manager's control side and the playlist were written for one control thread. So
there is one lock: the UI thread holds it for its whole loop except while it waits for a
key, a window callback that runs UI code during that wait takes it too, and the clock takes
it for one tick. The audio callback takes no lock, as before.

`REMOCT_X_CLOCK=off` in the environment leaves the clock thread off: the engine is then
driven by the UI loop alone, as the program was before this step.

Still driven by the UI loop only, because the code still lives in the UI: OS media control
and Discord. Everything else that has to happen with nobody watching is the engine's (below).

## The services

What a player does for its listener with nobody watching was one function of the UI,
`updateScrobbler`, 425 lines that did seven things in one pass. It was read whole before
anything moved, and one seam was found in it: **the record of what is playing**. It was put
together inside the function and then used four times.

| Piece | Where | What it is |
|---|---|---|
| The record | `include/NowPlaying.h` | plain facts in (playing or not, a station's title line, a CD track and what is known of it, a file's tags, the play instance number), one record out: artist, title, album, position, length, radio or not, and whether it may reach a listening history. No audio manager, no clock |
| The rule | `include/ScrobbleRule.h` | the record and the wall clock in, decisions out: "now playing", "scrobble", a line for the log, "say that an assumed disc is not scrobbled". The old lines, moved one for one, with their state |
| The services | `include/PlaybackServices.h`, `src/PlaybackServices.cpp` | owned by the engine. Gathers the facts, steps the rule 20 times a second from `Engine::tick`, does the accounting, keeps notices for a client |
| The accounting | the same | **play counts**: a play is counted when the playlist's current row changes while a file is loaded. That is the old trigger, moved with its quirks (a replay of the same row is not counted, a track from the queue is not), because the listener's statistics were built by it. **The audiobook position**: remembered while a book plays, written when it stops being what plays, sought to once when it plays again |
| The sender | `include/ScrobbleSender.h`, `src/ScrobbleSender.cpp` | Last.fm and ListenBrainz, each request on a thread of its own, as before. Apart from the services, so that they build and are tested without the two clients and without a network |
| The settings, as far as the services may see them | `include/ConfigStore.h` over `services::Store` | the two accounts, the old gate ("an account or Discord is set up"), one play to count, the position of a book and of an episode to read and write, "this episode was heard", and "write the settings now". Nothing else |

**One rule per engine, none in a client.** The rule's state left the UI object. A client
that comes or goes can neither run it a second time nor reset it.

**What stays with a client**, and reads the engine's record: logins (they are dialogues),
cover art, the OS media card, Discord, and every message to the user. The card and Discord
are presentations of the record with art lookups of their own; with no client there is
neither. That is a limit of this step and it is named here, not hidden: on Linux the card
could live in the engine, on Windows it needs the program's window.

**What a podcast episode is, the engine knows itself.** It used to ask the UI through two
hooks ("is an episode playing", "did an episode just end"); both are gone. An episode is a
file started by itself (`PlayPath`) and marked with its id (`markEpisode`). From then on the
engine keeps it apart from the music: it is never scrobbled, the next track is not armed
behind it, playback stops at its end and it is marked as heard, and where it was left is
remembered under its id and sought to once when it plays again. The episode's cover and
chapters stay with the UI, which drops them when the engine says the episode is no longer
what plays.

**The rest of what must happen with nobody watching** moved in one step, each piece a few
lines that stood in the UI loop: the sleep timer (set with a command, `sleep`); the stop
after a station died for good, which also closes a recording that was running; the end of
a recording that stopped by itself (a full disk); the recorder's title feed, which is what
cuts a recording at a song change; and the rows a playlist loader read in the background.
The engine does them and tells a client what happened as a notice; the message to the
listener is the client's.

**Whoever moves rows for a reason that is no start says so** (`rowMoved`): a sort, a row
moved up or down, a removal above the playing row. The UI did that by resetting a marker
of its own at seven places; the marker is the engine's now and the seven places tell it.
When playlist changes become commands, the commands will say it themselves.

**Two facts go from a client to the engine**, because only a client has them: the titles of
the CD in the drive after a MusicBrainz lookup (`setDiscTitles`), and which file is a podcast
episode, with its id (`markEpisode`). They are pushed, not asked for through a callback, so that the same
calls work across a process boundary later. Without disc titles a CD is unmatched and never
scrobbles, which is the safe side.

**Kept exactly:** every threshold, the junk filters, the three ways the same track becomes a
new listen (a new play instance, repeat one, a stop in between), the three things that never
scrobble (an episode, an unmatched CD track, a CD whose medium was assumed), and the wording
of the log lines. Also kept, although it is an oddity: with no account and no Discord the
function did nothing at all, so the OS media card gets no title then. That is how 1.6.5
behaves; it is recorded as a finding and not changed here.

## Step 3, as far as it goes: commands, status and events in one process

`include/EngineProtocol.h` is plain data and one validator: twenty commands (play, pause,
resume, toggle, stop, next, previous, seek to, seek by, volume, shuffle, repeat, queue add,
queue remove, queue clear, status; then volume by a step, play a row, play a file by itself
and play a station, which were added later and took the next free numbers), a reply, and a
status record. `validate()` is the one
gate; every command passes it before the engine acts, also when the sender is in the same
process. The protocol number is 1. A field or a command may be added; nothing is renamed.

- `Engine::execute(command)`: for a caller that holds the lock.
- `Engine::post(command)`: from any thread. The command waits in a queue of at most 64 and is
  executed by the next tick; the reply goes to `on_reply`.
- `Engine::status()` and `on_status`: the situation (state, track, row, volume, modes, queue,
  playlist revision, play instance) is announced when it changes, at once after a command and
  otherwise looked at 20 times a second. The position is not announced; it is asked for.

**What the UI sends through it today** (`UIManager::transport`, `playRow`, `manualNext`,
`manualPrevious`, the media router's sinks):

| Key or source | Command |
|---|---|
| `Space`, in every pane | toggle |
| `s` | stop |
| `-` and `=` | volume by -5 and +5 |
| `[` and `]`, through the UI's seek coalescer | seek by |
| `,` and `.` in a file with chapters, and a chapter chosen from the list | seek to |
| `r`, `z` | repeat, shuffle |
| `n`, `p` | next, previous |
| `Enter` on a playlist row, a file, a cue track, a recent track, a favourite, a book, a library track; and the start after a playlist or folder was added while stopped | play a row (the UI adds the row, the engine selects and starts it) |
| `Enter` on a station, a station from the search, a station address typed in; `Ctrl+K` and the probe key, which connect again | play a station (its row is selected first when it has one) |
| a downloaded podcast episode | play a file by itself: no row is added, none is selected |
| a chapter chosen in another file than the playing one | play a row, or the file by itself when it can have no row; the reply says whether the file could be opened |
| `n` and `p` in the tag editor and in the visualizer pane | next and previous with a flag: the queue is skipped and the row is handed to the file player as it is. That is what these two panes always did, and it is kept, not approved |
| OS media keys (MPRIS, Windows media transport) | resume, pause, toggle, stop, next, previous |

The logic of each of these moved into `Engine::execute` or was already one call.

**No place in the UI starts playback by itself any more.** `UIManager.cpp` holds no call of
`AudioManager::play`, `beginStream` or `playCDTrack`, and its stops (quit, a deleted file)
and the mute key are commands too.

**The UI can not change the playlist or the queue by itself any more.** It holds the
playlist as `const PlaylistManager&`: it reads every row every frame, as before, and
nothing that changes a row compiles. The 37 places that added, removed, moved, sorted,
renamed or queued go through `include/PlaylistEdit.h` (`Engine::edit()`), which is the
whole list of changes the engine accepts from a client:

| | |
|---|---|
| add | a track, a track whose tags are known already, a station, a CD track, a cue album, a folder (read in the background), a playlist file |
| remove | a row, the rows of a kind (a CD that left its drive), everything |
| move | a row up, a row down, sort |
| rename | the text a row shows |
| the play queue | add, remove one, remove the rows of a kind, clear |

What a change means beyond the row is decided in the gate, once, and no longer at each
place that makes it: a row that moves for a reason that is no start is no play (three places
in the UI used to tell the play-count trigger themselves), and a track that is queued drops
what was armed behind the playing one, so that a crossfade can not pass the queue by (one
place did).

**What the UI still does to the audio manager directly**, counted by making its reference
`const` for one compile and putting it back: 54 places, none of them transport. The
equaliser (14), the stream recorder (9), the CD drive (9), station settings (6), the output
device (3), balance (3), ReplayGain (1), and a few latches it reads by taking them. These are
settings and devices. They are the reason the full interface can not be put at the other
end of a pipe yet.

A CD row is started through a hook the UI sets (`cd_reopen`), because the drive, its picker
and the ripper are still the UI's. Without that hook the engine refuses CD rows.

## Isolation from an installed RE-MOCT

This build must not be mistaken for, attach to, or share anything with a normal
installation. Every name it uses on the machine is defined once, in `include/AppIdentity.h`:

| | normal RE-MOCT | this build |
|---|---|---|
| settings folder | `RE-MOCT` | `RE-MOCT-X` |
| state and log folder, log files | `re-moct`, `remoct-<date>.log` | `re-moct-x`, `remoct-x-<date>.log` |
| folder under Music (rips, recordings, podcasts) | `re-moct` | `re-moct-x` |
| MPRIS name | `org.mpris.MediaPlayer2.remoct` | `org.mpris.MediaPlayer2.remoct_x` |
| Windows AppUserModelID, Start menu shortcut | `RE-MOCT`, `RE-MOCT.lnk` | `RE-MOCT-X`, `RE-MOCT-X.lnk` |
| executable (also the name under which the window settings are kept) | `remoct` | `remoct-x` |
| iHeart station list in the temporary folder | `re-moct-iheart-stations.json` | `re-moct-x-iheart-stations.json` |
| IPC endpoints | none | prefix `remoct-x` (not built yet) |

It reads no settings of a normal installation and writes none.

## Other processes: the endpoint, the wire, the command line, the attached view

```text
remoct-x (player)        remoct-x attach      remoct-x pause, status, queue ...
  UI + engine in one         a view               one command, one answer
  process, as always           |                         |
        |                      +------------+------------+
        |                                   |
        +---- the engine's endpoint: a named pipe (Windows), a Unix socket (Linux)
                                            |
                              remoct-x --daemon: the engine with no UI
```

### The endpoint (`include/core/ILocalEndpoint.h`)

| | Windows | Linux |
|---|---|---|
| Where | `\\.\pipe\remoct-x-<16 hex digits made from the user's SID>` | `$XDG_RUNTIME_DIR/remoct-x/engine.sock`, else `/tmp/remoct-x-<uid>/engine.sock` |
| The current user only | the pipe names this user as owner and gives access to this user alone, nothing inherited; a client looks at the owner of what it connected to before it says anything | the folder is made 0700 and must be a real folder of this user's with no access for others (a link is not followed); the socket is 0600; both sides ask the kernel who the other is |
| Nothing on a network | the pipe rejects remote clients | a Unix socket has no network form |
| One engine | the first instance of the pipe can be created once | a lock file is held for as long as the engine lives |
| A stale endpoint | none: a pipe dies with its process | a socket nobody holds the lock for is removed by the next engine |

There is one engine per user. A second engine, and a second player, is told that one is
running and ends with exit code 4 before it has opened a device, read the settings or drawn
anything. `REMOCT_X_NO_ENDPOINT=1` starts a player without an endpoint, as it was before;
`REMOCT_X_ENDPOINT=<name>` gives a test's engine a name of its own.

### The wire (`include/EngineWire.h`)

Frames of four bytes of length (little endian) and one JSON object, at most 1 MiB, never
empty. Six kinds of message: `hello` (both ways, first, with the protocol number and the
version), `cmd`, `reply`, `status`, `list`, and `bye`. On the wire a command has a name:

`play` `pause` `resume` `toggle` `stop` `next` `previous` `seek_to` `seek_by` `volume`
`volume_by` `shuffle` `repeat` `queue_add` `queue_remove` `queue_clear` `play_row`
`play_path` `play_stream` `sleep` `mute_toggle` `add` `remove` `clear` `status`, and five
that only make sense on a connection: `subscribe` `rows` `queue_list` `queue_save`
`shutdown`.

A field that is not known is ignored, so that a newer side can say more. A known field of
the wrong type is an error, and every command passes the same validator as a command from
inside the process. Two sides with different protocol numbers part with a sentence that says
which is older. Nothing in the reader throws, whatever bytes arrive.

### The server (`include/EngineServer.h`)

It runs in the player's process and in the engine without a UI alike. What a client can not
do to the engine:

- reach it unchecked (above);
- make it wait: commands go into the engine's own queue and are executed by its tick; what
  goes back waits in a queue of that client's, sent by a thread of that client's; a client
  that does not read is dropped when 4 MiB wait for it. The engine's tick never writes to a
  pipe or a socket;
- change anything by coming or going: the scrobble rule, the play counts and the positions
  are the engine's services, and a connection has no part in them.

At most 16 clients. A client says hello within five seconds or is let go. Whoever is let go
is told why in one sentence first.

### The engine with no UI: `remoct-x --daemon`

Starts the engine and returns when it listens (Linux: the process becomes two before
anything is started, and the one that stays has no terminal; Windows: the program starts
itself again with no console and no window). `--foreground` with it stays in the terminal.
It ends when a client says `shutdown`, or on SIGTERM or SIGINT (Ctrl+C in the foreground);
SIGHUP is ignored. At its end it writes the session as the player does: playlist, current
row, volume, modes, and where a book or an episode is.

What it does not have, because these are still the UI's: the OS media card and media keys,
Discord, cover art, and anything about a CD in the drive. A CD row is refused.

### The command line

`remoct-x <command>`: when the first word is one of the commands, the program is no player;
it connects, says one thing, prints the answer and ends. `remoct-x --help` lists them. A
file that happens to be called `play` is still reachable as `./play`.

| | |
|---|---|
| `status [--json]` | one line for a person, or one JSON object |
| `play [SOURCE]` | SOURCE in place of the playlist; without it, go on with what is there |
| `pause` `resume` `toggle` `stop` `next` `prev` `mute` | |
| `volume N`, `+N`, `-N` | 0 to 200 |
| `seek SECONDS`, `M:SS`, `+N`, `-N` | |
| `shuffle on|off`, `repeat off|one|all`, `sleep MINUTES` | |
| `queue add SOURCE...` | to the end of the playlist |
| `queue next SOURCE` | after the current track, then on with the playlist |
| `queue list [--json]`, `queue remove N`, `queue clear`, `queue save FILE` | the playlist; N as the list shows it |
| `shutdown` | end the engine in order |
| `attach` | the view below |

"The queue" on the command line is the playlist: what is lined up, in order. RE-MOCT's own
smaller queue ("play this next") is `queue next`.

A path is made whole in the folder the command was typed in before it is sent; the engine
treats it as one typed into the go-to bar.

A call is read whole, and the engine's rules for values are applied, before anything
connects: a wrong call is exit code 2 whether or not an engine runs.

`play SOURCE` counts as a play each time it starts something. The play count goes by the
number of the playlist row, as in the player, and a playlist that was just replaced has its
first row on the same number as before; the engine is told that this row is new. A source
that is refused counts nothing.

| Exit code | |
|---|---|
| 0 | done |
| 1 | the engine refused it, and says why on standard error |
| 2 | the call itself is wrong |
| 3 | no engine is running |
| 4 | an engine is already running |
| 5 | the engine speaks another protocol |
| 6 | the engine did not answer in time |

### The attached view: `remoct-x attach`

A small terminal client: what plays, the position, the playlist, the transport keys
(`Space` `s` `n` `p` `[` `]` `-` `=` `r` `z`, `Enter` on a row, `Del`). `d` detaches: the
view ends, the music goes on. `Ctrl+Q` asks: detach and continue playback, stop playback
and exit (which ends the engine), or cancel. A terminal that goes away is a detach.
Several views and any number of command lines can be attached at once; each is told when
the situation changes.

**It is not the RE-MOCT interface, and it says so on its first line.** The full interface
holds the engine in its own process and still calls the audio manager at 54 places for
things that are no transport (the equaliser, the recorder, the drive, the output device).
Until those are commands too, it can not be put at the other end of a pipe. So:

- the player (`remoct-x`) is as it always was, with its engine inside. Quitting it stops
  the music; nothing is left running;
- playback that outlives a terminal is `remoct-x --daemon` with the command line and the
  attached view.

## Test hooks of this build

| Environment | Effect |
|---|---|
| `REMOCT_X_CLOCK=off` | the engine's clock thread is not started; the UI loop drives the engine alone, as before step 1 |
| `REMOCT_X_NO_ENDPOINT=1` | the player opens no endpoint: no other process can reach it, and a second one is not turned away. A player as it was before the endpoint existed |
| `REMOCT_X_ENDPOINT=<name>` | another name for the endpoint (letters, digits, `-`, `_`): a test's engine beside a real one |
| `REMOCT_X_STALL=<after>,<for>` | `<after>` seconds into the run the UI thread stands still for `<for>` seconds with the lock given up. What the log shows in between was done without the UI |

## Not built yet

OS media control and Discord are still driven by the UI loop, and so is everything about a
CD in the drive; an engine with no UI has none of them. The full interface as a client of
an engine in another process is not built: what stands in the way is counted above.
A future web front end is an idea only; the command and event interface is to be kept
open for it (versioned, fields added and never renamed), and nothing of it is built.
