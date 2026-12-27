// FileBytes.h - the encoded file of a custom decoder (AAC, Opus, WavPack, Vorbis).
//
// A file of ordinary size is read into memory once, as these decoders always did. A larger
// one stays on disk and is read as it plays, like WAV, FLAC and MP3: a file of some GB has no
// place in the memory of a 32-bit process, and none in that of a small computer. Positions
// and sizes are 64-bit on every platform.
#pragma once

#include "miniaudio.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

#ifdef _WIN32
#  define FSEEK64 _fseeki64
#  define FTELL64 _ftelli64
#else
#  include <sys/types.h>
#  define FSEEK64 fseeko
#  define FTELL64 ftello
static_assert(sizeof(off_t) >= 8, "large files need -D_FILE_OFFSET_BITS=64");
#endif

class FileBytes {
public:
    using Sniff = bool (*)(const uint8_t*, size_t);

    // The largest file that is kept in memory. A test sets it to 0 to use the disk.
    static inline uint64_t in_memory = 256ull << 20;

    FileBytes() = default;
    ~FileBytes() { if (f_) std::fclose(f_); }
    FileBytes(const FileBytes&) = delete;
    FileBytes& operator=(const FileBytes&) = delete;

    // Takes f, also when the answer is false: not a file of this kind, or not readable.
    bool open(FILE* f, Sniff wanted) {
        if (!f) return false;
        f_ = f;
        uint8_t head[16];
        const size_t got = std::fread(head, 1, sizeof(head), f_);
        if (!wanted(head, got)) return false;
        if (FSEEK64(f_, 0, SEEK_END) != 0) return false;
        const long long end = FTELL64(f_);
        if (end <= 0) return false;
        size_ = (uint64_t)end;
        at_   = size_;
        if (size_ > in_memory) return true;
        try { mem_.resize((size_t)size_); } catch (...) { return true; }     // no room: from the disk
        if (FSEEK64(f_, 0, SEEK_SET) != 0 || std::fread(mem_.data(), 1, mem_.size(), f_) != mem_.size()) return false;
        std::fclose(f_);
        f_ = nullptr;
        return true;
    }

    // What the caller has in memory already.
    void take(std::vector<uint8_t>&& bytes) { mem_ = std::move(bytes); size_ = mem_.size(); }

    uint64_t size() const { return size_; }

    // Up to n bytes from a position, fewer at the end.
    size_t readAt(uint64_t off, void* dst, size_t n) {
        if (off >= size_) return 0;
        n = (size_t)std::min<uint64_t>(n, size_ - off);
        if (!f_) { std::memcpy(dst, mem_.data() + (size_t)off, n); return n; }
        if (off != at_ && FSEEK64(f_, (long long)off, SEEK_SET) != 0) { at_ = UINT64_MAX; return 0; }
        const size_t got = std::fread(dst, 1, n, f_);
        at_ = off + got;
        if (got < n) { std::clearerr(f_); at_ = UINT64_MAX; }                // the next read seeks
        return got;
    }

    // Exactly n bytes from a position, valid until the next call. Null when they are not all
    // there, or when more is asked for than one piece of a file on disk can be.
    const uint8_t* view(uint64_t off, size_t n) {
        if (off > size_ || n > size_ - off) return nullptr;
        if (!f_) return mem_.data() + (size_t)off;
        if (off >= win_at_ && off - win_at_ <= win_len_ && n <= win_len_ - (size_t)(off - win_at_))
            return win_.data() + (size_t)(off - win_at_);
        if (n > kMostInOne) return nullptr;
        if (win_.size() < std::max(n, kWindow)) win_.resize(std::max(n, kWindow));
        win_at_  = off;
        win_len_ = readAt(off, win_.data(), win_.size());
        return n <= win_len_ ? win_.data() : nullptr;
    }

private:
    static constexpr size_t kWindow = 64u << 10, kMostInOne = 1u << 20;

    std::vector<uint8_t> mem_;
    FILE*    f_    = nullptr;                                                // null: all of it is in mem_
    uint64_t size_ = 0, at_ = 0;                                             // at_: where f_ stands
    std::vector<uint8_t> win_;
    uint64_t win_at_  = 0;
    size_t   win_len_ = 0;
};

// A read position over a FileBytes, for libraries that want read, seek and tell.
struct FileCursor {
    FileBytes* file = nullptr;
    uint64_t   pos  = 0;                                                     // may lie past the end: reads then give 0

    size_t read(void* dst, size_t n) { const size_t got = file->readAt(pos, dst, n); pos += got; return got; }
    bool seek(int64_t offset, int whence) {
        const int64_t to = offset + (whence == SEEK_CUR ? (int64_t)pos : whence == SEEK_END ? (int64_t)file->size() : 0);
        if (to < 0) return false;
        pos = (uint64_t)to;
        return true;
    }
};

// How miniaudio opens a custom backend B: a path, a block of memory or read callbacks. B has
// its data source `ds` first and its FileBytes `file`. construct() starts the decoder on
// that file, dispose() ends one that may be only partly set up. An exception must not reach
// miniaudio, which is C.
template <class B, ma_result (*construct)(B*), void (*dispose)(B*), FileBytes::Sniff wanted>
struct BackendOpen {
    static ma_result start(std::unique_ptr<B> b, ma_data_source** out) {
        ma_result r;
        try { r = construct(b.get()); } catch (...) { r = MA_OUT_OF_MEMORY; }
        if (r != MA_SUCCESS) { dispose(b.get()); return r; }
        *out = &b.release()->ds;
        return MA_SUCCESS;
    }
    static ma_result fromFile(FILE* f, ma_data_source** out) {
        std::unique_ptr<B> b(new (std::nothrow) B());
        if (!b) { if (f) std::fclose(f); return MA_OUT_OF_MEMORY; }
        if (!b->file.open(f, wanted)) return MA_NO_BACKEND;
        return start(std::move(b), out);
    }
    static ma_result file(void*, const char* path, const ma_decoding_backend_config*,
                          const ma_allocation_callbacks*, ma_data_source** out) {
        return fromFile(std::fopen(path, "rb"), out);
    }
#ifdef _WIN32
    static ma_result file_w(void*, const wchar_t* path, const ma_decoding_backend_config*,
                            const ma_allocation_callbacks*, ma_data_source** out) {
        return fromFile(_wfopen(path, L"rb"), out);
    }
#else
    static constexpr std::nullptr_t file_w = nullptr;
#endif
    static ma_result memory(void*, const void* data, size_t size, const ma_decoding_backend_config*,
                            const ma_allocation_callbacks*, ma_data_source** out) {
        if (!wanted((const uint8_t*)data, size)) return MA_NO_BACKEND;
        try {
            auto b = std::make_unique<B>();
            b->file.take({ (const uint8_t*)data, (const uint8_t*)data + size });
            return start(std::move(b), out);
        } catch (...) { return MA_OUT_OF_MEMORY; }
    }
    // The first bytes decide before anything else is read: miniaudio also asks here about
    // files that no other decoder took, whatever their size.
    static ma_result callbacks(void*, ma_read_proc onRead, ma_seek_proc onSeek, ma_tell_proc, void* user,
                               const ma_decoding_backend_config*, const ma_allocation_callbacks*, ma_data_source** out) {
        try {
            std::vector<uint8_t> all;
            uint8_t part[16384];
            if (onSeek) onSeek(user, 0, ma_seek_origin_start);
            for (bool first = true;; first = false) {
                size_t got = 0;
                const ma_result r = onRead(user, part, sizeof(part), &got);
                if (first && !wanted(part, got)) return MA_NO_BACKEND;
                all.insert(all.end(), part, part + got);
                if (r != MA_SUCCESS || got == 0) break;
            }
            auto b = std::make_unique<B>();
            b->file.take(std::move(all));
            return start(std::move(b), out);
        } catch (...) { return MA_OUT_OF_MEMORY; }
    }
    static void uninit(void*, ma_data_source* backend, const ma_allocation_callbacks*) {
        if (!backend) return;
        std::unique_ptr<B> b((B*)backend);
        dispose(b.get());
    }
    static ma_decoding_backend_vtable* vtable() {
        static ma_decoding_backend_vtable v = { callbacks, file, file_w, memory, uninit };
        return &v;
    }
};
