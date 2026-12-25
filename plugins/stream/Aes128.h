#pragma once
// AES-128 in CBC mode, decryption only (FIPS 197, SP 800-38A): what HLS calls METHOD=AES-128.
// The station hands the key to every listener. Nothing here works around a protection.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aes {

using Block = std::array<uint8_t, 16>;

// Overwrite a key when it is no longer needed. volatile, so that it is not optimised away.
inline void wipe(void* p, size_t n) { volatile uint8_t* b = static_cast<uint8_t*>(p); while (n--) *b++ = 0; }

struct Tables {
    uint8_t s[256], inv[256], m9[256], mb[256], md[256], me[256];
    static uint8_t mul(uint8_t a, uint8_t b) {
        uint8_t r = 0;
        for (; b; b >>= 1) { if (b & 1) r ^= a; a = (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1B : 0)); }
        return r;
    }
    Tables() {
        uint8_t p = 1, q = 1;                                   // q is always the inverse of p
        do {
            p = (uint8_t)(p ^ p << 1 ^ (p & 0x80 ? 0x1B : 0));
            q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
            if (q & 0x80) q ^= 0x09;
            auto rot = [](uint8_t x, int k) { return (uint8_t)(x << k | x >> (8 - k)); };
            s[p] = (uint8_t)(q ^ rot(q, 1) ^ rot(q, 2) ^ rot(q, 3) ^ rot(q, 4) ^ 0x63);
        } while (p != 1);
        s[0] = 0x63;
        for (int i = 0; i < 256; ++i) {
            const uint8_t b = (uint8_t)i;
            inv[s[i]] = b; m9[i] = mul(b, 9); mb[i] = mul(b, 11); md[i] = mul(b, 13); me[i] = mul(b, 14);
        }
    }
};

// Decrypts in place and takes the padding off. False when the padding does not fit, and then
// the data is what came out, without the last incomplete block. That alone does not say that
// the key is wrong: a segment that was cut short looks the same. Look at the data.
inline bool cbcDecrypt(std::vector<uint8_t>& d, const Block& key, const Block& iv) {
    static const Tables t;
    const bool whole = !d.empty() && d.size() % 16 == 0;
    d.resize(d.size() / 16 * 16);
    if (d.empty()) return false;
    uint8_t k[176];
    std::memcpy(k, key.data(), 16);
    uint8_t rc = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t w[4] = { k[i - 4], k[i - 3], k[i - 2], k[i - 1] };
        if (i % 16 == 0) {
            const uint8_t f = w[0];
            w[0] = (uint8_t)(t.s[w[1]] ^ rc); w[1] = t.s[w[2]]; w[2] = t.s[w[3]]; w[3] = t.s[f];
            rc = (uint8_t)(rc << 1 ^ (rc & 0x80 ? 0x1B : 0));
        }
        for (int j = 0; j < 4; ++j) k[i + j] = (uint8_t)(k[i + j - 16] ^ w[j]);
    }
    Block prev = iv, in;
    uint8_t x[16], y[16];
    for (size_t at = 0; at < d.size(); at += 16) {
        std::memcpy(in.data(), d.data() + at, 16);
        for (int i = 0; i < 16; ++i) x[i] = in[(size_t)i] ^ k[160 + i];
        for (int r = 9;; --r) {
            for (int i = 0; i < 16; ++i) y[(i + 4 * (i % 4)) % 16] = t.inv[x[i]];     // shift rows, substitute
            for (int i = 0; i < 16; ++i) y[i] ^= k[16 * r + i];
            if (r == 0) break;
            for (int c = 0; c < 16; c += 4) {                                         // mix columns
                const uint8_t a = y[c], b = y[c + 1], e = y[c + 2], f = y[c + 3];
                x[c]     = t.me[a] ^ t.mb[b] ^ t.md[e] ^ t.m9[f];
                x[c + 1] = t.m9[a] ^ t.me[b] ^ t.mb[e] ^ t.md[f];
                x[c + 2] = t.md[a] ^ t.m9[b] ^ t.me[e] ^ t.mb[f];
                x[c + 3] = t.mb[a] ^ t.md[b] ^ t.m9[e] ^ t.me[f];
            }
        }
        for (int i = 0; i < 16; ++i) d[at + (size_t)i] = y[i] ^ prev[(size_t)i];
        prev = in;
    }
    wipe(k, sizeof k);
    const size_t pad = d.back();
    if (!whole || pad == 0 || pad > 16) return false;
    for (size_t i = d.size() - pad; i < d.size(); ++i) if (d[i] != pad) return false;
    d.resize(d.size() - pad);
    return true;
}

} // namespace aes
