#pragma once

// EngineCli.h - the command line as a client of a running engine.
// Experimental (detachable engine).
//
// `remoct-x pause`, `remoct-x status --json`, `remoct-x queue add album/`: when
// the first word of the command line is one of the words below, the program is
// not a player. It connects to the engine that is running for this user, says
// one thing, prints the answer and ends. It opens no audio device, reads no
// settings and draws nothing.
//
// A file or a folder that happens to be called `play` or `status` is still
// reachable as `./play`.

#include "EngineLink.h"

#include <string>

namespace enginecli {

// What the program's exit code says. Scripts go by these.
enum : int {
    kOk             = 0,    // done
    kRefused        = 1,    // the engine refused it, and says why on standard error
    kUsage          = 2,    // the call itself is wrong: unknown command, missing or bad value
    kNoEngine       = 3,    // no engine is running for this user
    kAlreadyRunning = 4,    // an engine is already running (for the calls that start one)
    kProtocol       = 5,    // the engine speaks another protocol; the message says which side is older
    kTimeout        = 6,    // the engine did not answer in time
    kIsAttach       = -1,   // no exit code: "attach" was asked for, and the caller runs the interface
};

// True when `word` as the first word of the command line makes the call a
// command to a running engine.
bool isClientCommand(const std::string& word);

// Runs the command in argv[1..]. `endpoint` is the engine's name on this system.
int run(int argc, char** argv, const std::string& endpoint, const std::string& version);

// Connects and says hello. kOk, or the exit code, with the sentence on standard error.
int connect(enginelink::Link& link, const std::string& endpoint, const std::string& version);

// The engine's name on this system: the build's own, or the one in
// REMOCT_X_ENDPOINT when that is a plain name (a test's engine beside a real one).
std::string endpointName(const char* built_in);

// The text of the command line help for these commands.
const char* usage();

} // namespace enginecli
