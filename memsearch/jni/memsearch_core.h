// Logika pencarian memori murni (tanpa JNI / Android) supaya mudah diuji di PC.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace ms {

enum Cmp { EQ = 0, NE, GT, LT, CHANGED, UNCHANGED, INCREASED, DECREASED };

struct Hit {
    uint32_t off;   // offset di dalam region (byte)
    uint32_t prev;  // nilai pada scan sebelumnya
};

static inline uint32_t rd(const uint8_t* p, int width) {
    uint32_t v = 0;
    memcpy(&v, p, width);  // ARM/x86 little-endian = sama dengan NDS
    return v;
}

static inline bool isRelative(int c) { return c >= CHANGED; }

static inline bool match(uint32_t cur, uint32_t prev, uint32_t val, int c) {
    switch (c) {
        case EQ: return cur == val;
        case NE: return cur != val;
        case GT: return cur > val;
        case LT: return cur < val;
        case CHANGED: return cur != prev;
        case UNCHANGED: return cur == prev;
        case INCREASED: return cur > prev;
        case DECREASED: return cur < prev;
    }
    return false;
}

class Scanner {
public:
    void reset() { hits_.clear(); width_ = 4; started_ = false; }
    bool started() const { return started_; }
    int width() const { return width_; }
    size_t count() const { return hits_.size(); }
    const std::vector<Hit>& hits() const { return hits_; }

    // Scan pertama. unknown=true -> simpan semua alamat (untuk "nilai awal tidak diketahui").
    void first(const uint8_t* mem, size_t len, int width, bool unknown, uint32_t val, int cmp) {
        reset();
        width_ = width;
        started_ = true;
        if (isRelative(cmp)) unknown = true;
        hits_.reserve(unknown ? len / width : 4096);
        for (size_t off = 0; off + width <= len; off += width) {
            uint32_t v = rd(mem + off, width);
            if (unknown || match(v, 0, val, cmp)) hits_.push_back({(uint32_t)off, v});
        }
    }

    // Scan lanjutan: saring hasil sebelumnya terhadap snapshot memori terbaru.
    void next(const uint8_t* mem, size_t len, uint32_t val, int cmp) {
        size_t w = 0;
        for (size_t i = 0; i < hits_.size(); i++) {
            Hit h = hits_[i];
            if (h.off + width_ > len) continue;
            uint32_t cur = rd(mem + h.off, width_);
            if (match(cur, h.prev, val, cmp)) {
                h.prev = cur;
                hits_[w++] = h;
            }
        }
        hits_.resize(w);
    }

private:
    std::vector<Hit> hits_;
    int width_ = 4;
    bool started_ = false;
};

// Bentuk kode Action Replay (tipe 0/1/2 = tulis 32/16/8 bit) untuk alamat NDS.
// Kembalikan 2 word: [(tipe<<28)|alamat, nilai]
static inline void toActionReplay(uint32_t ndsAddr, uint32_t value, int width, uint32_t out[2]) {
    uint32_t type = (width == 4) ? 0 : (width == 2) ? 1 : 2;
    uint32_t mask = (width == 4) ? 0xFFFFFFFFu : (width == 2) ? 0xFFFFu : 0xFFu;
    out[0] = (type << 28) | (ndsAddr & 0x0FFFFFFF);
    out[1] = value & mask;
}

}  // namespace ms
