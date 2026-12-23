#pragma once
// ─── Writing the tag editor's five fields to a file ──────────────────────────
// Only fields that differ from what the file says now are written. Setting a field
// to its own text is not a no-op: a file with two artists reads back as one joined
// string, and writing that string would replace the list with it.

#include "StringUtils.h"
#include <fileref.h>
#include <tag.h>
#include <string>

namespace tagwrite {

// title, artist, album, genre, year; all UTF-8. True only when the file now holds
// them. A locked or read-only file gives false and is left as it was.
inline bool save(const std::string& path, const std::string (&v)[5]) {
    try {
#ifdef _WIN32
        const std::wstring wp = utf8_to_wide(path);
        TagLib::FileRef ref(wp.c_str(), false, TagLib::AudioProperties::Fast);
#else
        TagLib::FileRef ref(path.c_str(), false, TagLib::AudioProperties::Fast);
#endif
        if (ref.isNull() || !ref.tag()) return false;
        TagLib::Tag* tag = ref.tag();
        bool changed = false;
        auto put = [&](const TagLib::String& now, const std::string& want,
                       void (TagLib::Tag::*set)(const TagLib::String&)) {
            if (now.to8Bit(true) == want) return;
            (tag->*set)(TagLib::String(ensure_utf8(want), TagLib::String::UTF8));
            changed = true;
        };
        put(tag->title(),  v[0], &TagLib::Tag::setTitle);
        put(tag->artist(), v[1], &TagLib::Tag::setArtist);
        put(tag->album(),  v[2], &TagLib::Tag::setAlbum);
        put(tag->genre(),  v[3], &TagLib::Tag::setGenre);
        if (!v[4].empty()) {
            try {
                const int y = std::stoi(v[4]);
                if (y >= 0 && (unsigned)y != tag->year()) { tag->setYear((unsigned)y); changed = true; }
            } catch (...) {}                       // not a number: leave the year alone
        }
        return !changed || ref.save();             // false = write refused
    } catch (...) {
        return false;
    }
}

}  // namespace tagwrite
