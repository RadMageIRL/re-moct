#pragma once
// PlaylistStore.h - the files the playlists are kept in.
//
// One file for each playlist, <config folder>/playlists/<number>.list, with its name and
// its rows, and one index with their order, the current row of each, and which one was
// shown and which one played. A list's file is all there is to know of its rows: without
// the index they are found by their numbers, and a list the index does not name is added
// at the end.
//
// Every file is written whole under another name, brought to the disk, and then put in the
// place of the old one. Whatever ends the program, the old file or the new one is there.
//
// No format for other programs: that is what saving as M3U, PLS or XSPF is for. These
// leave out CD tracks and radio stations, and this one does not.
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "CdIdentity.h"
#include "PlaylistManager.h"

namespace plstore {

struct Row {
    PlaylistEntry entry;
    cdid::Note    note;             // of a CD track
};
struct List {
    int              id = 0;
    std::string      name;
    std::vector<Row> rows;
};
struct Place {                      // a list in the index: its current row, by number and by path
    int         id  = 0;
    std::size_t row = 0;
    std::string path;
};
struct Index {
    std::vector<Place> order;
    int viewed  = 0;                // 0: none
    int playing = 0;
};

// Damaged: what could be read is in `out`. Newer: written by a later version in a format
// this one does not know; nothing is read, and the file must not be written over.
enum class Read { Ok, Damaged, Newer };

std::string formatList(const List& l);
Read        parseList(const std::string& text, List& out);
std::string formatIndex(const Index& i);
Read        parseIndex(const std::string& text, Index& out);

// A name as it is kept: one line, no blanks around it, at most 100 characters.
std::string cleanName(const std::string& s);

std::string listFile(const std::string& dir, int id);
std::string indexFile(const std::string& dir);

// The whole file or nothing. False: the old one is still there, `error` says why.
bool writeFile(const std::string& path, const std::string& content, std::string* error = nullptr);

struct Loaded {
    bool              fresh = true;     // there is neither an index nor a list
    std::vector<List> lists;            // in their order
    Index             index;            // of the lists that are there
    std::vector<int>  damaged;          // of the lists: to be written anew
    std::map<std::string, std::string> texts;   // each file of a list as it was read, for Writer::known
    int               highest = 0;      // the highest number in use, also by files that were not read
    std::vector<std::string> problems;  // in words, for the log
};
Loaded load(const std::string& dir);

// Writes on a thread of its own: a slow disk holds up neither the screen nor the music.
//
// Two players can have the same lists. Before a list is replaced or removed, its file is
// compared with what this player last read or wrote there. If somebody else has changed its
// name or its rows since, that version is kept as one more list, "<name> (2)".
class Writer {
public:
    ~Writer();
    void known(std::map<std::string, std::string> texts);        // before the first put
    std::vector<std::string> kept();                             // the names of such lists since the last call
    void put(const std::string& path, std::string content);      // what waits for the same file is replaced
    void drop(const std::string& path);                          // remove the file
    void flush();                                                // until nothing waits
    // The files that could not be written since the last call, each with the reason.
    std::map<std::string, std::string> failed();
private:
    struct Op { std::string path, content; bool drop = false; };
    void run();
    void add(Op op);
    bool keepOther(const Op& op);                                // false: the file could not be kept, leave it alone
    std::mutex              m_;
    std::condition_variable wake_, idle_;
    std::deque<Op>          ops_;
    std::map<std::string, std::string> failed_;
    std::map<std::string, std::string> known_;                   // file: its text as this player knows it
    std::map<std::string, std::string> other_;                   // file: where the other version of it went
    std::vector<std::string>           kept_;
    bool                    busy_ = false, end_ = false;
    std::thread             thread_;
};

} // namespace plstore
