// TagFile.h - opening a file with TagLib, for reading and for writing tags.
//
//   tagfile::Ref ref(path, true, TagLib::AudioProperties::Fast);   // a TagLib::FileRef
//   tagfile::File<TagLib::FLAC::File> f(path);                     // a file of a known kind
//
// Paths are UTF-8. On Windows and 64-bit Linux this is TagLib's own file access. On 32-bit
// Linux that stops at 2 GB: a larger file has no length there, and a tag written to one
// would reach a wrong place in it. TagLib is given a stream with 64-bit positions instead.
#pragma once

#include "StringUtils.h"
#include "WavLength.h"

#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/tiostream.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <string>
#include <vector>

#ifndef REMOCT_TAG_STREAM                    // a test sets it to 1 to use the stream everywhere
#  if !defined(_WIN32) && LONG_MAX < 0x7FFFFFFFFFFFFFFF
#    define REMOCT_TAG_STREAM 1
#  else
#    define REMOCT_TAG_STREAM 0
#  endif
#endif

#if REMOCT_TAG_STREAM
#  include <sys/types.h>
#  include <unistd.h>
#endif

namespace tagfile {

#if REMOCT_TAG_STREAM
static_assert(sizeof(off_t) >= 8 && sizeof(TagLib::offset_t) >= 8, "large files need -D_FILE_OFFSET_BITS=64");

class Stream final : public TagLib::IOStream {
public:
    explicit Stream(const std::string& path) : name_(path), f_(std::fopen(path.c_str(), "rb+")) {
        if (!f_) { f_ = std::fopen(path.c_str(), "rb"); read_only_ = true; }
    }
    ~Stream() override { if (f_) std::fclose(f_); }

    TagLib::FileName name() const override { return name_.c_str(); }
    bool readOnly() const override { return read_only_; }
    bool isOpen() const override { return f_ != nullptr; }
    void clear() override { if (f_) std::clearerr(f_); }
    TagLib::offset_t tell() const override { return f_ ? ftello(f_) : 0; }

    void seek(TagLib::offset_t to, Position from = Beginning) override {
        if (f_) (void)fseeko(f_, to, from == Current ? SEEK_CUR : from == End ? SEEK_END : SEEK_SET);
    }
    TagLib::offset_t length() override {
        if (!f_) return 0;
        const off_t at = ftello(f_);
        if (fseeko(f_, 0, SEEK_END) != 0) return 0;
        const off_t end = ftello(f_);
        (void)fseeko(f_, at, SEEK_SET);
        return end;
    }
    TagLib::ByteVector readBlock(size_t n) override {
        if (!f_ || n == 0) return {};
        const TagLib::offset_t left = length() - tell();
        if (left <= 0) return {};
        n = (size_t)std::min<TagLib::offset_t>((TagLib::offset_t)std::min<size_t>(n, INT_MAX), left);
        TagLib::ByteVector out((unsigned int)n, 0);
        out.resize((unsigned int)std::fread(out.data(), 1, n, f_));
        return out;
    }
    void writeBlock(const TagLib::ByteVector& data) override {
        if (canWrite()) put(tell(), data.data(), data.size());
    }
    // What lies behind is moved first, from its end, so a full disk is found before anything
    // in the file has changed.
    void insert(const TagLib::ByteVector& data, TagLib::offset_t start = 0, size_t replace = 0) override {
        if (!canWrite()) return;
        const TagLib::offset_t end = length(), from = std::max(start, std::min(end, start + (TagLib::offset_t)replace)),
                               grow = (TagLib::offset_t)data.size() - (from - start);
        if (grow > 0)
            for (TagLib::offset_t at = end; at > from && !failed_;) {
                const size_t n = (size_t)std::min<TagLib::offset_t>(at - from, kPiece);
                at -= (TagLib::offset_t)n;
                move(at, at + grow, n);
            }
        put(start, data.data(), data.size());
        const TagLib::offset_t next = start + (TagLib::offset_t)data.size();
        if (grow < 0) removeBlock(next, (size_t)-grow);
        seek(next);
    }
    void removeBlock(TagLib::offset_t start = 0, size_t n = 0) override {
        if (!canWrite()) return;
        const TagLib::offset_t end = length();
        TagLib::offset_t to = start;
        for (TagLib::offset_t at = start + (TagLib::offset_t)n; at < end && !failed_;) {
            const size_t piece = (size_t)std::min<TagLib::offset_t>(end - at, kPiece);
            move(at, to, piece);
            at += (TagLib::offset_t)piece;
            to += (TagLib::offset_t)piece;
        }
        if (!failed_ && to < end) truncate(to);
    }
    void truncate(TagLib::offset_t n) override {
        if (canWrite() && (std::fflush(f_) != 0 || ftruncate(fileno(f_), n) != 0)) failed_ = true;
    }
    // True when all that was written is with the system. After a failure nothing more is written.
    bool written() { return f_ && !failed_ && std::fflush(f_) == 0; }

private:
    static constexpr TagLib::offset_t kPiece = 1 << 20;

    bool canWrite() const { return f_ && !read_only_ && !failed_; }
    void put(TagLib::offset_t at, const char* p, size_t n) {
        if (failed_) return;
        if (fseeko(f_, at, SEEK_SET) != 0 || std::fwrite(p, 1, n, f_) != n) failed_ = true;
    }
    void move(TagLib::offset_t from, TagLib::offset_t to, size_t n) {
        buf_.resize(n);
        if (fseeko(f_, from, SEEK_SET) != 0 || std::fread(buf_.data(), 1, n, f_) != n) failed_ = true;
        put(to, buf_.data(), n);
    }

    std::string name_;
    FILE* f_ = nullptr;
    bool read_only_ = false, failed_ = false;
    std::vector<char> buf_;
};

struct Holder {
    Stream stream;
    explicit Holder(const std::string& path) : stream(path) {}
    TagLib::IOStream* source() { return &stream; }
    bool written() { return stream.written(); }
};
#else
struct Holder {
#ifdef _WIN32
    std::wstring name;
    explicit Holder(const std::string& path) : name(utf8_to_wide(path)) {}
#else
    std::string name;
    explicit Holder(const std::string& path) : name(path) {}
#endif
    TagLib::FileName source() const { return name.c_str(); }
    bool written() const { return true; }
};
#endif

// The holder is a base in front of TagLib's class: it is there before it and outlives it.
class Ref : private Holder, public TagLib::FileRef {
public:
    explicit Ref(const std::string& path, bool audio = false,
                 TagLib::AudioProperties::ReadStyle style = TagLib::AudioProperties::Average)
        : Holder(path), TagLib::FileRef(source(), audio, style) {}
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    bool save() { return TagLib::FileRef::save() && written(); }
};

template <class T>
class File : private Holder, public T {
public:
    explicit File(const std::string& path, bool audio = false) : Holder(path), T(source(), audio) {}
};

struct Audio {
    long long ms = 0;
    int kbps = 0, rate = 0, channels = 0;
    int seconds() const { return (int)std::min<long long>(ms / 1000, INT_MAX); }
};

// Length and format of an opened file. All 0 when they are not known.
inline Audio audio(const TagLib::FileRef& ref, const std::string& path) {
    Audio a;
    if (const auto* p = ref.isNull() ? nullptr : ref.audioProperties())
        a = { p->lengthInMilliseconds(), p->bitrate(), p->sampleRate(), p->channels() };
    const std::string e = path.size() < 4 ? std::string() : path.substr(path.size() - 4);
    wavlen::Info w;
    if (e[0] == '.' && (e[1] | 32) == 'w' && (e[2] | 32) == 'a' && (e[3] | 32) == 'v' && wavlen::read(path, w) && (!w.plain || a.ms <= 0))
        a = { w.ms(), (int)(w.byte_rate / 125), (int)w.rate, w.channels };
    a.ms = std::max(a.ms, 0LL);
    return a;
}

// TagLib takes every WAV file for RIFF and would write a 32-bit size into an RF64 header.
inline bool canTag(const std::string& path) {
    wavlen::Info w;
    return !wavlen::read(path, w) || w.riff;
}

} // namespace tagfile
