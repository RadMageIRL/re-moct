// ArtFetch.cpp - see ArtFetch.h. Moved from UIManager.cpp unchanged.

#include "ArtFetch.h"

#include "CoverArt.h"
#include "CueResolve.h"
#include "PortUtil.h"
#include "StringUtils.h"

#include <filesystem>
#include <fstream>
#include <iterator>

#include <taglib/fileref.h>
#include <taglib/tbytevector.h>
#include <taglib/tstring.h>
#include <taglib/tvariant.h>

namespace fs = std::filesystem;

namespace artfetch {

// Pull the embedded front-cover (or first picture) bytes from a file's tags via
// TagLib's generic complexProperties("PICTURE"). Empty vector = no art / any
// failure. Local + synchronous (fast); no network.
Bytes embeddedCover(const std::string& path_in) {
    // A cue track has the cover of the audio file it lies in.
    const std::string path = cue::sourceOf(path_in);
    if (path.empty()) return {};
    try {
#ifdef _WIN32
        auto wp = utf8_to_wide(path);
        TagLib::FileRef ref(wp.c_str(), false);
#else
        TagLib::FileRef ref(path.c_str(), false);
#endif
        if (ref.isNull()) return {};
        const auto pics = ref.complexProperties("PICTURE");
        TagLib::ByteVector first, front;
        for (const auto& pic : pics) {
            auto d = pic.find("data");
            if (d == pic.end()) continue;
            TagLib::ByteVector bv = d->second.value<TagLib::ByteVector>();
            if (bv.isEmpty()) continue;
            if (first.isEmpty()) first = bv;
            auto t = pic.find("pictureType");
            if (t != pic.end() && t->second.value<TagLib::String>() == "Front Cover") {
                front = bv; break;
            }
        }
        const TagLib::ByteVector& use = front.isEmpty() ? first : front;
        if (!use.isEmpty())
            return Bytes(use.data(), use.data() + use.size());
    } catch (...) {}
    return {};
}

// Feed art reads the disk cache first (offline-capable), else fetches and writes
// it; episode art is on-demand.
Bytes episodeCover(const std::string& url, bool is_feed, const std::string& disk) {
    if (url.empty()) return {};
    Bytes bytes;
    if (is_feed && !disk.empty()) {                     // offline path: disk cache first
        std::error_code ec;
        if (fs::exists(disk, ec)) {
            std::ifstream f(disk, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
    }
    if (bytes.empty()) {
        bytes = CoverArt::bytesByUrl(url);              // {} if empty / not a real image
        if (is_feed && !bytes.empty() && !disk.empty()) {   // cache the show art for offline reuse
            std::error_code ec; fs::create_directories(fs::path(disk).parent_path(), ec);
            std::ofstream of(disk, std::ios::binary);
            of.write((const char*)bytes.data(), (std::streamsize)bytes.size());
        }
    }
    return bytes;
}

Bytes stationCover(const std::string& artist, const std::string& title, const std::string& station_art) {
    const std::string url = station_art.empty() ? CoverArt::urlBySong(artist, title) : station_art;
    return CoverArt::bytesByUrl(url);                   // {} when url empty or not an image
}

Bytes logo() {
    const fs::path exe = fs::path(port::exeDir());
    for (const fs::path& p : { exe / "remoct_logo.jpg",
                               exe / "icon" / "remoct_logo.jpg",
                               exe / ".." / "icon" / "remoct_logo.jpg",
                               exe / ".." / ".." / "icon" / "remoct_logo.jpg" }) {
        std::error_code ec;
        if (!fs::exists(p, ec)) continue;
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) continue;
        const std::streamoff n = f.tellg();
        if (n <= 0) continue;
        Bytes b((std::size_t)n);
        f.seekg(0);
        if (f.read((char*)b.data(), n)) return b;       // short read -> treat as absent
    }
    return {};
}

} // namespace artfetch
