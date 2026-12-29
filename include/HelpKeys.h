#pragma once
// ─── The text of the ? pane ──────────────────────────────────────────────────
// One table, grouped by what the user wants to do. `codes` names the keys an entry
// stands for, spelled the way help_keys_test reads them out of UIManager.cpp; that
// test fails when a key has no entry here, or an entry has no key.
//
// Pure: the wrapping is tested at every pane width without curses.

#include <string>
#include <vector>

namespace helpkeys {

struct Entry {
    const char* key;            // as shown; nullptr = a section heading
    const char* text;
    const char* codes = "";     // the global keys covered, separated by spaces
    bool        wingui = false; // only in the Windows build with its own window
};

inline constexpr Entry kEntries[] = {
    { nullptr, "Playback" },
    { "Enter",        "Play the selected row, or open the folder or cue sheet", "Enter" },
    { "Space",        "Pause / resume; after a CD: go on with what it interrupted", "Space" },
    { "s",            "Stop", "s" },
    { "n / p",        "Next / previous track", "n N p P" },
    { "[ / ]",        "Seek 5 seconds back / forward", "[ ]" },
    { "{ / }",        "Speed down / up (2% steps, 50-200%)", "{ }" },
    { "r",            "Repeat: off / one / all", "r R" },
    { "z",            "Shuffle on / off", "z" },
    { "t",            "Elapsed / remaining time", "t T" },
    { "Shift+Z",      "Sleep timer: 15/30/45/60/90 min / off", "Z" },

    { nullptr, "Volume and sound" },
    { "- / +",        "Volume down / up (5%)", "- _ = +" },
    { "m",            "Mute / unmute", "m M" },
    { "< / >",        "Balance left / right", "< >" },
    { "`",            "Balance to the center", "`" },
    { "f",            "ReplayGain on / off", "f" },
    { "e",            "10-band EQ", "e" },
    { "  in the EQ",  "Left/Right band, Up/Down gain, f on/off, 0 flat, 1 Rock, 2 Bass Boost, "
                      "3 Vocal, 4 Reference (EQ off), 5 Night Mode" },
    { "Shift+X",      "Output device (Enter use, d system default)", "X" },
    { "Ctrl+O",       "Normalize a folder: ReplayGain scan of all files", "^O" },

    { nullptr, "Moving around" },
    { "Tab",          "Switch between browser and playlist", "Tab" },
    { "Up/Down, j/k", "Move one row", "Up Down j k" },
    { "PgUp / PgDn",  "Move one page", "PgUp PgDn" },
    { "Home / End",   "First / last row", "Home End" },
    { "Left",         "Up to the parent folder, or out of a section", "Left" },
    { "\\",           "Search the list you are in and jump to a row", "\\" },
    { "F3",           "Follow the playing track with the cursor", "F3" },

    { nullptr, "Browser" },
    { "g",            "Go to a folder or playlist file by path (Tab completes)", "g G" },
    { "a",            "Add the file, folder or cue sheet album to the playlist", "a A" },
    { "Shift+O",      "Sort by name / date / size", "O" },
    { "Shift+H",      "Show / hide hidden files", "H" },
    { "b",            "Bookmark this folder; on an audiobook, add it to [Books] or remove it", "b" },
    { "Shift+B",      "Bookmarks (Enter go there, x delete)", "B" },
    { "*",            "Star / unstar the track, for [FAVs]", "*" },
    { "Del",          "Remove the row from [FAVs], [Radio], [Podcasts] or [Books]", "Del" },
    { "F12",          "In [Drives]: look for new drives", "F12" },
    { "a",            "In [Drives], on a CD drive: add the whole CD to the playlist", "a A" },
    { "Shift+E",      "In [Drives]: eject the CD drive", "E" },

    { nullptr, "Playlist" },
    { "( and )",      "Previous / next playlist", "( )" },
    { "Left / Right", "The same, with the focus on the playlist", "Left Right" },
    { "#",            "All playlists: Enter show, n new, r rename, c copy, Shift+K / J move, d delete", "#" },
    { "d",            "Remove the track", "d" },
    { "Shift+K / J",  "Move the track up / down", "K J" },
    { "c",            "Clear the playlist", "c C" },
    { "o",            "Sort: none / title / artist / duration / file", "o" },
    { "Shift+S",      "Save the playlist (.m3u .m3u8 .pls .xspf); on a playlist file in the "
                      "browser, save it in another format", "S" },
    { "l",            "Load a playlist file and append it", "l" },
    { "q",            "Add the track to the play queue", "q" },
    { "Shift+Q",      "Play queue (d remove, c clear)", "Q" },
    { "Shift+F",      "File type column on / off", "F" },

    { nullptr, "[Library]" },
    { "(about)",      "Browse by artist, album and track, however the folders are arranged" },
    { "(setup)",      "Indexes your music folder; library_root=<folder> in remoct.conf changes "
                      "that, library=0 turns the section off" },
    { "@",            "On a folder in the browser: add it to the library or remove it", "@" },
    { "Enter",        "Open the artist, then the album; add and play a track", "Enter" },
    { "a",            "Add without playing; on an album, the whole album", "a A" },
    { "|",            "Search the whole collection", "|" },
    { "g",            "Genres, and back", "g G" },
    { "%",            "Most played / never played / back", "%" },
    { "F12",          "Rescan", "F12" },
    { "Esc",          "Cancel a running scan", "Esc" },

    { nullptr, "Radio" },
    { "/",            "In [Radio]: find stations online", "/" },
    { "Ctrl+U",       "Play a stream address", "^U" },
    { "d / Del",      "In [Radio]: remove the station", "d Del" },
    { "Ctrl+E",       "Record the playing stream", "^E" },
    { "Ctrl+K",       "iHeart: web player stream (fewer ads) / raw broadcast", "^K" },
    { "F6",           "iHeart: when to return to the live edge", "F6" },

    { nullptr, "Podcasts, audiobooks, chapters" },
    { "/",            "In [Podcasts]: find a podcast online", "/" },
    { "a",            "In [Podcasts]: add a feed by address", "a A" },
    { "Shift+D",      "Download the episode", "D" },
    { "y",            "Mark the episode played / unplayed", "y Y" },
    { "d",            "Remove the feed, or the episode's download", "d" },
    { ";",            "Chapter list (Enter jumps)", ";" },
    { ", / .",        "Previous / next chapter", ", ." },

    { nullptr, "Audio CD" },
    { "(about)",      "Enter on a CD drive in [Drives] shows the CD in the place of the playlist. "
                      "The playlist stays as it is, and the music goes on" },
    { "F4",           "Switch between the CD and the playlist", "F4" },
    { "Enter",        "In the CD view: play the CD from this track. Space goes back afterwards to "
                      "what it interrupted", "Enter" },
    { "a",            "In the CD view: add this track, the selected ones or the whole CD to the "
                      "playlist, or replace the playlist with the CD", "a A" },
    { "F9",           "Loading a CD leaves the playlist alone / replaces it, as before 1.7.0 "
                      "(cd_preserve_playlist in remoct.conf)", "F9" },
    { "[no disc]",    "In the playlist: the CD of this track is in no drive. It is passed over "
                      "until the disc is back" },
    { "Ctrl+R",       "Get titles from MusicBrainz", "^R" },
    { "Ctrl+F",       "Find the release by artist and album name", "^F" },
    { "F5",           "Choose the release or disc again", "F5" },
    { "u",            "In the CD view: select the track, for the rip or for a", "u" },
    { "Shift+U",      "Clear the selection", "U" },
    { "Ctrl+Y",       "Rip the CD", "^Y" },
    { "  in the rip", "1-6 formats, Up/Down row, Left/Right quality, m CBR/VBR, p cover art, "
                      "F5 release" },
    { "  start with", "a AccurateRip, c CUETools, y no check, b read twice and compare" },
    { "  after it",   "If tracks of this CD are in the playlist: put the ripped files in their "
                      "place (Space choose, a all, Enter replace, Esc leave as it is)" },

    { nullptr, "Tags and lyrics" },
    { "i",            "Track info for the selected row", "i I" },
    { "e",            "In track info: edit the tags. Enter saves, Esc cancels, Up/Down changes "
                      "the field", "e" },
    { "Shift+L",      "Lyrics (from an .lrc file)", "L" },

    { nullptr, "Convert" },
    { "x",            "Convert a file, folder or the marked files; again to cancel", "x" },
    { "u",            "In the browser: mark / unmark the file", "u" },
    { "Shift+U",      "Clear all marks", "U" },
    { "  in convert", "Up/Down row, Left/Right quality, m CBR/VBR, Enter start" },

    { nullptr, "Display" },
    { "Ctrl+T",       "Classic / Awesome look", "^T" },
    { "F7 / F8",      "Awesome theme: previous / next", "F7 F8" },
    { "v",            "Visualizer on / off", "v V" },
    { "F2",           "Spectrum: classic / 80s LED", "F2" },
    { "w",            "Clock in the title bar", "w W" },
    { "Ctrl+N",       "Icons (needs a Nerd Font)", "^N" },
    { "~",            "Reload the colors from theme.conf", "~" },
    { "Alt+Enter",    "Fullscreen", "Alt+Enter", true },
    { "Ctrl+L",       "Redraw the screen", "^L" },

    { nullptr, "Online services" },
    { "Ctrl+G",       "Last.fm login", "^G" },
    { "Ctrl+B",       "ListenBrainz login", "^B" },
    { "Ctrl+D",       "Discord Rich Presence on / off", "^D" },
    { "!",            "Desktop notifications on / off", "!" },

    { nullptr, "Diagnostics" },
    { "Ctrl+A",       "iHeart analysis log on / off", "^A" },
    { "Ctrl+P",       "iHeart identity probe (experimental, only while that log is on)", "^P" },

    { nullptr, "RE-MOCT" },
    { "?",            "This help (Up/Down, PgUp/PgDn, Home/End scroll)", "?" },
    { "Shift+A",      "About", "A" },
    { "Ctrl+Q",       "Quit", "^Q" },
};

struct Line {
    bool        section = false;
    std::string key;             // empty on the wrapped rest of an entry
    std::string text;
};

// Word wrap; a word longer than the line is cut across lines, never dropped.
inline std::vector<std::string> wrap(const std::string& s, int width) {
    const size_t w = width < 1 ? 1 : (size_t)width;
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t n = s.size() - i;
        if (n > w) {
            const size_t sp = s.rfind(' ', i + w);
            n = (sp == std::string::npos || sp <= i) ? w : sp - i;
        }
        out.push_back(s.substr(i, n));
        i += n;
        while (i < s.size() && s[i] == ' ') ++i;
    }
    if (out.empty()) out.push_back("");
    return out;
}

inline int keyWidth(int cols) { return cols >= 60 ? 16 : 13; }
inline int textColumn(int cols) { return 4 + keyWidth(cols); }

// The pane's lines at a given width. Keeps clear of the border and of the scroll
// arrows next to it.
inline std::vector<Line> lines(int cols, bool wingui) {
    std::vector<Line> out;
    for (const Entry& e : kEntries) {
        if (e.wingui && !wingui) continue;
        if (!e.key) { out.push_back({true, e.text, ""}); continue; }
        bool first = true;
        for (const std::string& t : wrap(e.text, cols - textColumn(cols) - 3)) {
            out.push_back({false, first ? e.key : "", t});
            first = false;
        }
    }
    return out;
}

}  // namespace helpkeys
