#pragma once

// AttachView.h - a terminal view of a running engine: `remoct-x attach`.
// Experimental (detachable engine).
//
// WHAT IT IS. A client and nothing but a client: it has no audio device, no
// playlist and no settings of its own. Everything it shows it was told by the
// engine over the local endpoint (EngineWire.h), and everything a key does is a
// command sent there. Several of them can be attached to one engine, together
// with any number of command lines; each is told when the situation changes.
//
// WHAT IT IS NOT. It is not the RE-MOCT interface. The full interface still
// holds the engine in its own process (it calls the audio manager at several
// dozen places for the equaliser, the recorder, the drive, the output device);
// it can not be put at the other end of a pipe yet. This view is the part that
// can: what plays, where, the playlist, and the transport. It is small on
// purpose and says what it is on its first line.
//
// LEAVING. `d` detaches: the view ends, the music goes on. Ctrl+Q asks:
// detach and continue playback, stop playback and end the engine, or cancel.
// A terminal that goes away (a closed window, a dropped SSH session) is the
// same as a detach: the engine does not notice more than one client less.

#include <string>

namespace attachview {

// Runs the view until the user leaves or the engine ends. The exit code is one
// of enginecli's.
int run(const std::string& endpoint, const std::string& version);

} // namespace attachview
