#pragma once
// CdClient.h - the CD beside the playlist, as an interface sees it. The deck itself
// is the engine's (CdDeck.h); this is the way to it through PlayerPort, the same for an
// interface in the engine's process and for one that is attached to it. It keeps
// nothing: what it says is read, what it does is a command.
#include "PlayerPort.h"

#include <string>
#include <vector>

class CdClient {
public:
    using Disc = CdDisc; using Open = CdOpen; using Start = CdStart; using Session = CdSession;
    explicit CdClient(PlayerPort& p) : p_(p) {}

    // ── State ────────────────────────────────────────────────────────────────
    const Disc&    disc() const      { return p_.cdSheet().disc; }
    std::uint64_t  rev() const       { return p_.cdSheet().rev; }          // another disc, or other titles
    bool           hasOwnList() const { return disc().loaded() && !disc().in_playlist; }
    // The rows of the loaded disc: its own list, or the playlist if it was loaded there.
    const PlaylistManager& rows() const { return disc().in_playlist ? p_.playlist() : p_.cdRows(); }
    const std::map<int, nowplaying::DiscTrack>& titles() const { return p_.cdSheet().titles; }
    bool           assumed() const   { return p_.cdSheet().assumed; }
    bool           discPlays() const { return p_.cdPlays(); }
    Session        session() const   { return p_.cdSession(); }
    bool           missing(const std::string& path) const { return p_.cdMissing(path); }
    // The disc's tracks by number, the hidden one first if there is one.
    std::vector<int> allTracks() const {
        std::vector<int> out;
        if (disc().hidden_sec > 0) out.push_back(0);
        for (const auto& t : disc().tracks) out.push_back(t.number);
        return out;
    }
    // Differs between any two things that can be "the current row": what a coalesced
    // seek is stamped with.
    int rowStamp() const { return discPlays() ? 1000000 + static_cast<int>(rows().current()) : static_cast<int>(p_.playlist().current()); }

    // ── Commands. Why something did not work arrives as a notice, except for load ──
    // `list`: which playlist, by its number (0: the one that plays).
    Open  load(const std::string& drive, bool into_playlist, int list = 0) { return static_cast<Open>(send(engineproto::Cmd::CdLoad, drive, -1, into_playlist, static_cast<int>(Open::Busy), list).code); }
    bool  check()                                 { return send(engineproto::Cmd::CdCheck).result == engineproto::Result::Ok; }
    void  forgetDrive(const std::string& drive)   { if (!drive.empty()) send(engineproto::Cmd::CdForget, drive); }
    void  lookInto(const std::vector<std::string>& drives) {
        std::string t;
        for (const auto& d : drives) t += (t.empty() ? "" : ",") + d;
        if (!t.empty()) send(engineproto::Cmd::CdLook, t);
    }
    bool  playDiscRow(std::size_t row)            { return send(engineproto::Cmd::CdPlayRow, {}, static_cast<int>(row)).result == engineproto::Result::Ok; }
    engineproto::Reply resumeSession()            { return send(engineproto::Cmd::CdResume); }
    // How many were added (the others are in the playlist already), or -1: refused.
    int   append(const std::vector<int>& tracks, int list, bool in_place_of_playlist = false) {
        std::string t;
        for (const int n : tracks) t += (t.empty() ? "" : ",") + std::to_string(n);
        const auto r = send(engineproto::Cmd::CdAppend, t, -1, in_place_of_playlist, 0, list);
        return r.result == engineproto::Result::Ok ? r.code : -1;
    }

private:
    // `lost`: what the code says when no engine answered.
    engineproto::Reply send(engineproto::Cmd c, const std::string& text = {}, int index = -1, bool flag = false, int lost = 0, int list = 0) {
        engineproto::Command k;
        k.cmd = c; k.text = text; k.index = index; k.flag = flag; k.list = list;
        auto r = p_.execute(k);
        if (r.result != engineproto::Result::Ok && r.code == 0) r.code = lost;
        return r;
    }
    PlayerPort& p_;
};
