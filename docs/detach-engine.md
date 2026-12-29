# The detachable playback engine (experimental)

**This branch, `experimental-detachengine`, is an experiment.** It is not a release, it is not
merged anywhere, and its builds are not for distribution. It began with the cue
sheet candidate 1.7.0-dev.1 and takes over the changes of each later development version. Its
version names both: `1.7.0-dev.9-x.detach.10` is the tenth of the experiment and contains the
changes of 1.7.0-dev.9.

## Status: experimental, and not qualified

The branch is public so that it can be read, built and tried. **Do not use it as your player.**
It builds a program of another name (`remoct-x`) with settings of its own, so it can stand beside
an installed RE-MOCT. There are no packages, no tags and no downloads for it, and none are
planned. `main` holds the released RE-MOCT, `dev` the next conventional one; nothing of this
branch is in either.

What was tested by machine, on Windows 11 and on Debian: the test suite, walks through the player, the
engine, the command line and the attached interface, killed and hanging clients, crowds of
clients, two accounts on one machine, hours of playing. All of it on a silent device and with imitations of a drive and of the services. On ARM64 and
32-bit ARM the test suite ran in emulation.

What has to be done before it can be called qualified:

| Open | Why it is not enough yet |
|---|---|
| **Somebody listens to it** | the automated tests run on a device that makes no sound |
| A real sound device: unplugged, switched, exclusive mode, the computer asleep and awake | the silent device does none of that |
| A real disc in a real drive | an imitation answers at once and never fails like a drive |
| Last.fm, ListenBrainz and Discord with real accounts | the tests send every request to a closed port |
| Media keys and the media card in daily use, on more than one desktop | read and pressed by a test program only |
| Two people signed in to one computer, both on their desktops | CI tries two real accounts with the command line, on Windows and Linux (`tests/accounts`): neither can see, reach or stop the other's engine. Two desktops with media keys and sound were not tried |
| Other systems: Windows 10, other Linux distributions, a terminal over SSH, macOS not at all | only the two named above were tried |
| Weeks, not hours | the longest single run is some hours |

[detach-engine-testing.md](detach-engine-testing.md) says how to try each of them.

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

**Where it stands:** the full RE-MOCT interface runs on an engine in another process
(`remoct-x attach`). There is one interface, `UIManager`, and it knows a player only through
`include/PlayerPort.h`; whether the engine is in its own process or in another one is decided
by what the program puts behind that. See "The interface and its port".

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
   (done: see "Other processes" below).
5. Everything else the UI did to the audio manager, as commands and as one record of state, and
   the interface at the other end of the pipe (done: "The interface and its port").

Each step leaves a program that passes the whole test suite and behaves as before when
used standalone.

## Step 1: the clock and the lock

`Engine` owns what needs nothing from a screen: polling the audio manager, arming the next
track, and the policy for what plays when a track ends (moved unchanged from `main.cpp`).
`Engine::tick()` does these. The UI loop calls it where it did that work itself, and a
thread of the engine's own calls it every 10 ms in between.

The audio manager's control side and the playlist were written for one control thread. So
there is one lock: the UI thread holds it for its whole loop except while it waits for a
key and while it writes to the terminal (`UIManager::show`, the one way there; a terminal
that takes nothing can keep a write waiting for minutes, and the music must not notice), a window callback that runs UI code during that wait takes it too, and the clock takes
it for one tick. The audio callback takes no lock, as before.

`REMOCT_X_CLOCK=off` in the environment leaves the clock thread off: the engine is then
driven by the UI loop alone, as the program was before this step.

Nothing that has to happen while music plays is driven by the UI loop any more.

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

**What stays with a client**: logins (they are dialogues), drawing covers, and every message
to the user. The media card, Discord and the search for covers are the engine's: see "The
media card and Discord".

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
of the log lines. One oddity is NOT kept: with no account and no Discord the old function did
nothing at all, so the media card had no title then. In this build the card depends on its
own switch and on nothing else.

## Step 3, as far as it goes: commands, status and events in one process

`include/EngineProtocol.h` is plain data and one validator: twenty commands (play, pause,
resume, toggle, stop, next, previous, seek to, seek by, volume, shuffle, repeat, queue add,
queue remove, queue clear, status; then volume by a step, play a row, play a file by itself
and play a station, which were added later and took the next free numbers), a reply, and a
status record. `validate()` is the one
gate; every command passes it before the engine acts, also when the sender is in the same
process. The protocol number is 2 (1 was the experiment before the attached interface). A field or a command may be added; nothing is renamed.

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

## The interface and its port

`UIManager` holds a `PlayerPort&` and nothing else of the player: it includes neither the
audio manager nor the engine, so a direct access does not compile. The port has the names the
interface always used, so its code reads as it did. Four kinds of things go through it:

| | |
|---|---|
| **State** | some sixty readers. In the same process they read the audio manager at that moment; at the other end of a pipe they read a copy of `PlayerState`, one plain record the engine fills (`Engine::playerState`) |
| **Commands** | the numbered ones of `EngineProtocol.h`, 48 now: beside transport the balance, speed, ReplayGain, equaliser, output device, station settings, the drive, the marks for episodes and books. Four carry more than a command can and are calls of their own: a recording's options, the disc titles, a change to the playlist, the list of devices |
| **Notices** | things that happened once: a station that was reached or not or died, a recording that stopped, a play that was counted, a disc that was opened again, is busy or is gone. Each has a number and every client has its own place in the list, so each client sees each notice once and none takes it from another |
| **The playlist** | read-only, and a gate for changes (`include/PlaylistGate.h`) |

| Implementation | What is behind it |
|---|---|
| `include/LocalPlayer.h` | the engine in this process: the player as it always was |
| `include/RemotePlayer.h`, `src/RemotePlayer.cpp` | an engine in another process of the same user |

**How a remote interface is kept up to date.** It asks for one `frame` per pass of its loop,
and only when the last one has come. A frame has the values that move, the rest of the record
only when it changed since that client's last frame, the notices it has not seen, and the last
2048 samples (16 bit) when a spectrum is on the screen. So an interface that stands still
costs the engine nothing, a slow one gets fewer frames, and the audio thread is never
involved. Between two frames the position goes on by the clock.

**The playlist** is a copy. The engine's list has a revision, and the revision of its last
change that was not "rows were added at the end": a copy that is not older than that fetches
only the rows it lacks. A change is one request; the copy is right again when the call
returns, so the interface's next line reads the new list, as it does in one process.

**The settings file** has more than one writer now, so a save is a merge under a lock
(`include/SettingsMerge.h`): what this process changed since it last agreed with the file goes
in, by key and for lists by entry; what others wrote stays. With one writer the file is
written byte for byte as before. An attached interface never writes what the engine owns
(rows, volume, equaliser, play counts). **No secret goes over the pipe**: a login made in an
interface reaches the engine through the file, in the protected form it has there.

## The media card and Discord

`include/Integrations.h`: one object per engine, none in an interface. So the card and the
media keys work with no interface there, and one that comes or goes can neither double them
nor take them away. It has a thread of its own: the engine's tick hands it a small record of
facts and never waits for a session bus, for Discord's pipe or for a cover service. What the
keys ask for comes back as commands. Both follow their own switches in the settings, as before.

Finding a cover (`include/ArtFetch.h`: a file's own picture, a podcast's address, a station's
song) is the engine's, once, for the card, for a recording and for an interface that shows it;
drawing it is the interface's. On Windows the card belongs to a window: the player's own, or
one the engine makes and never shows.

## A CD

The engine owns the drive for playback. Opening the loaded disc again after a stop (three
tries, and the rule that tells a busy drive from an empty tray), taking away the rows of a
disc that is gone, and noticing one that is pulled out are `Engine::openAgain` and
`Engine::dropDisc`; the interface is told by notices. So a disc plays on with no interface
there. Reading MusicBrainz, choosing a release and **ripping stay with the interface**: the
ripper opens the drive itself, as it always did, and the interface tells the engine that a rip
owns the drive, and which. While it does, that drive is refused to everybody else; the
playlist, a station and the media keys go on. If the interface dies in a rip, the engine is
told by the end of the connection.

**Several playlists** (`include/Playlists.h`, the same class as in the player) are a member of
the engine: their names, order, rows and files, which one plays, and which one was on screen
last. One object is always the playing list, and lists change places with it. The state has a
line for each list (number, name, rows, current row, revisions, length, sort), so an interface
can draw the list of playlists without the rows. It fetches the rows of two: the one that plays
and the one it shows. A command, a change or a request for rows may carry `list`, the number of
a playlist; without it, it is for the one that plays. Numbers are not used twice, and a change
for a list that was deleted is refused. The changes to the lists themselves are `list_new`,
`list_copy`, `list_name`, `list_up`, `list_down`, `list_remove` and `list_show`.

An older engine sends no lists: the interface then shows its one playlist, and says so when
another one is wanted. An older interface sends no numbers and works on the playing list.

**The CD beside the playlist** (`include/CdDeck.h`, the same class as in the player) is a member
of the engine. It keeps the loaded disc, the disc's own list, whose turn it is, what the disc
interrupted, and the tracks of CDs in the playlist, each tied to the disc ID that is computed
from its table of contents. `Engine::onTrackEnd`, `Next`, `Previous`, `PlayRow` and the queue
go through it. An interface has no deck: `include/CdClient.h` reads it through `PlayerPort` and
changes it with commands, and is the same code in the player and attached.

| | whose |
|---|---|
| the playlists, the queue, the CD tracks in them and their words | the engine's; the playlists are saved within a second of a change |
| the loaded disc, its rows and titles, the row that plays | the engine's |
| whether the disc's list plays; what it interrupted (path, place) | the engine's |
| which discs are in which drive, as far as it was looked | the engine's |
| whether the CD or the playlist is on screen, and which playlist; two cursors, two scroll positions; marked tracks | each interface's |
| the MusicBrainz release, the picker, the rip and the question after it | the interface's that began it |
| `cd_preserve_playlist` | a setting; the interface asks it when a disc is loaded there, and says `flag` with `cd_load` for the old way |

The disc and its rows change seldom, so they are not in every frame: the state carries a number
(`cdrev`), and a client that has an older one asks for them (`cd_sheet`). They arrive in one
message and are whole or not there. A second number, `load`, moves only when a disc came or
went, so that new titles are not taken for a new disc.

Of what is on the command line for a CD: loading, listing, playing, adding, going on and
letting go are there, because each is one command of the engine. An eject is not: it is a
command to the drive and was never the engine's. Replacing the playlist by a CD is not either,
because it takes a second question; `queue clear` and `cd add` do it in two steps that say what
they are. `cd load` always gives the disc a list of its own, whatever the setting says: a script
that loads a disc must not empty somebody's playlist.

Three things about a CD behaved otherwise in the program this branch started from, and are
changed here: after the last track the player stayed "playing"; on Linux the next track of a
disc did not start by itself; and a rip that was started while the disc played could have the
next track start beside it.

**None of this was tried with a real drive.** The tests use an imitation of one.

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
| the endpoint | none | `remoct-x` |

It reads no settings of a normal installation and writes none.

## Other processes: the endpoint, the wire, the command line, the attached interface

```text
remoct-x (player)        remoct-x attach      remoct-x pause, status, queue ...
  UI + engine in one      the same UI            one command, one answer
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
`shutdown`. The settings of the player and the drive have names of the same kind (`balance`,
`eq_gain`, `cd_open`, ...), and so have those of the CD beside the playlist: `cd_load`
`cd_check` `cd_forget` `cd_look` `cd_play_row` `cd_resume` `cd_append`. The commands of
x.detach.3 are all there and mean what they meant; a reply may say a number more (`code`).

An attached interface says a few more (`include/PlayerWire.h`): `frame`, `edit` (a change to
the playlist), `record`, `devices`, `cover` (in pieces of 256 KB), `disc_titles`,
`settings_changed`, `settings_write`, `cd_sheet`; it is answered with `frame`, `answer` and `cd`. Every field of
the state record is named once in that file, and writing and reading walk the same list.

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

It has the media card, the media keys and Discord, a CD plays on it, and it writes the session
half a minute after a change too, so that an engine that is killed loses little.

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
| `cd load [DRIVE]` | the disc in that drive (`D`, `sr0`), or in the first that has one. The playlist and what plays stay |
| `cd list [--json]`, `cd play [N]`, `cd add [N...]` | its tracks; N as the list shows it |
| `cd resume`, `cd unload` | on with what the disc interrupted; let the disc go |
| `shutdown` | end the engine in order |
| `attach` | the interface on the running engine, see below |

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

### The interface on a running engine: `remoct-x attach`

The RE-MOCT interface, all of it, on the engine that is running for this user. It picks up
what plays: the playlist and its row, the place in the track, the modes, volume and equaliser,
a loaded disc, an episode with its picture and chapters.

- **`Ctrl+Q` asks**: `D` detaches (the interface ends, the music goes on), `S` stops the engine
  and ends, `Esc` stays. In the player `Ctrl+Q` ends the player, as always, and nothing is left
  running.
- A terminal that goes away, a window that is closed, an interface that is killed: the engine
  has one client less and plays on.
- The engine ends or is lost: the interface restores the terminal, says why and ends with exit
  code 3.
- Several interfaces and command lines can be attached at once, to an engine with no UI and to
  a player alike. Each shows what the others do.

What is the interface's own is lost with it: which pane is open, a search, the album that was
looked up for a CD (its titles stay in the rows and with the engine), the name of the
equaliser preset, a download, a conversion and a rip that were running in it.

## Test hooks of this build

| Environment | Effect |
|---|---|
| `REMOCT_X_CLOCK=off` | the engine's clock thread is not started; the UI loop drives the engine alone, as before step 1 |
| `REMOCT_X_NO_ENDPOINT=1` | the player opens no endpoint: no other process can reach it, and a second one is not turned away. A player as it was before the endpoint existed |
| `REMOCT_X_ENDPOINT=<name>` | another name for the endpoint (letters, digits, `-`, `_`): a test's engine beside a real one |
| `REMOCT_X_LEAVE=stop` | an attached interface does not ask at `Ctrl+Q`: it stops the engine and ends, so that a test made for the player runs unchanged on it |
| `REMOCT_X_SCREEN=<file>` | what is on the screen is written there as text twice a second (a window on Windows can not be read from outside) |
| `REMOCT_X_STALL=<after>,<for>` | `<after>` seconds into the run the UI thread stands still for `<for>` seconds with the lock given up. What the log shows in between was done without the UI. It is not what a blocked terminal does: that is tested with a real one |

### A build that can not be heard

Muted is not silent: a test at volume 0 still opens and closes the sound device, and a hundred
of them in a row disturb whatever else is playing. Tests are run from a build that has only
miniaudio's silent device in it. No source changes for it:

    cmake -S . -B build-x-silent -G Ninja -DREMOCT_PDCURSES=ON \
      -DCMAKE_C_FLAGS="-DMA_ENABLE_ONLY_SPECIFIC_BACKENDS -DMA_ENABLE_NULL" \
      -DCMAKE_CXX_FLAGS="-DMA_ENABLE_ONLY_SPECIFIC_BACKENDS -DMA_ENABLE_NULL"

The silent device runs at the speed of the clock, so positions, track changes and scrobbles are
real. What it does not show is anything about a real device: exclusive mode, a device that is
unplugged, the sound itself.

## Not built

Starting an engine by itself when a command finds none. Asking an engine to rip or to convert:
both run in the interface that was asked. A web front end is an idea only; the interface to
the engine is versioned and kept open for one, and nothing of it is built.
