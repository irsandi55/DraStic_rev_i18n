// Logika pencarian memori murni (tanpa JNI / Android) supaya mudah diuji di PC.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ms {

enum Type { T_I8 = 0, T_I16, T_I32, T_I64, T_F32, T_F64 };
enum Op { EQ = 0, NE, GT, LT, RANGE, CHANGED, UNCHANGED, INCREASED, DECREASED, INC_BY, DEC_BY };

static inline int typeWidth(int t) { static const int w[] = {1, 2, 4, 8, 4, 8}; return w[t]; }
static inline bool isFloat(int t) { return t >= T_F32; }

struct Num { int64_t i; double f; };
struct Query { int op; Num a, b; };

static inline uint64_t loadRaw(const uint8_t* p, int width) {
    uint64_t r = 0;
    memcpy(&r, p, width);  // little-endian (ARM/x86) = sama dengan NDS
    return r;
}

static inline Num decode(uint64_t raw, int t) {
    Num n = {0, 0.0};
    switch (t) {
        case T_I8:  n.i = (int8_t)raw; break;
        case T_I16: n.i = (int16_t)raw; break;
        case T_I32: n.i = (int32_t)raw; break;
        case T_I64: n.i = (int64_t)raw; break;
        case T_F32: { uint32_t u = (uint32_t)raw; float f; memcpy(&f, &u, 4); n.f = f; break; }
        case T_F64: { double d; memcpy(&d, &raw, 8); n.f = d; break; }
    }
    return n;
}

// Potong ke lebar tipe (bertanda) supaya Byte 127+1 menjadi -128 seperti di memori.
static inline int64_t wrap(int t, int64_t v) {
    switch (t) {
        case T_I8:  return (int8_t)v;
        case T_I16: return (int16_t)v;
        case T_I32: return (int32_t)v;
        default:    return v;
    }
}

static inline bool nearEq(int t, double x, double y) {
    double scale = std::max(1.0, std::max(std::fabs(x), std::fabs(y)));
    return std::fabs(x - y) <= (t == T_F32 ? 1e-6 : 1e-12) * scale;
}

static inline bool eqVal(int t, const Num& c, const Num& a) {
    if (!isFloat(t)) return c.i == a.i;
    if (t == T_F32) return (float)c.f == (float)a.f;
    return c.f == a.f;
}

static inline bool match(int t, uint64_t curRaw, uint64_t prevRaw, const Query& q) {
    const bool fl = isFloat(t);
    const Num c = decode(curRaw, t);
    switch (q.op) {
        case EQ: return eqVal(t, c, q.a);
        case NE: return !eqVal(t, c, q.a);
        case GT: return fl ? c.f > q.a.f : c.i > q.a.i;
        case LT: return fl ? c.f < q.a.f : c.i < q.a.i;
        case RANGE: return fl ? (c.f >= q.a.f && c.f <= q.b.f) : (c.i >= q.a.i && c.i <= q.b.i);
        case CHANGED: return curRaw != prevRaw;
        case UNCHANGED: return curRaw == prevRaw;
        case INCREASED: { Num p = decode(prevRaw, t); return fl ? c.f > p.f : c.i > p.i; }
        case DECREASED: { Num p = decode(prevRaw, t); return fl ? c.f < p.f : c.i < p.i; }
        case INC_BY: {
            Num p = decode(prevRaw, t);
            if (fl) return nearEq(t, c.f, p.f + q.a.f);
            return c.i == wrap(t, (int64_t)((uint64_t)p.i + (uint64_t)q.a.i));
        }
        case DEC_BY: {
            Num p = decode(prevRaw, t);
            if (fl) return nearEq(t, c.f, p.f - q.a.f);
            return c.i == wrap(t, (int64_t)((uint64_t)p.i - (uint64_t)q.a.i));
        }
    }
    return false;
}

struct Hit {
    uint32_t off;   // offset di dalam region (byte)
    uint64_t prev;  // nilai mentah pada scan sebelumnya
};

class Scanner {
public:
    void reset() {
        std::vector<Hit>().swap(hits_);
        std::vector<uint8_t>().swap(snap_);
        started_ = false; all_ = false; type_ = T_I32; len_ = 0;
    }
    bool started() const { return started_; }
    bool fuzzy() const { return all_; }
    int type() const { return type_; }
    size_t count() const { return all_ ? len_ / typeWidth(type_) : hits_.size(); }
    const std::vector<Hit>& hits() const { return hits_; }

    // Scan pertama. unknown / op relatif -> simpan snapshot saja (mode fuzzy, hemat memori).
    void first(const uint8_t* mem, size_t len, int type, bool unknown, const Query& q) {
        reset();
        type_ = type; started_ = true; len_ = len;
        const int w = typeWidth(type);
        if (unknown || q.op >= CHANGED) {
            all_ = true;
            snap_.assign(mem, mem + len);
            return;
        }
        for (size_t off = 0; off + w <= len; off += w) {
            uint64_t raw = loadRaw(mem + off, w);
            if (match(type, raw, 0, q)) hits_.push_back({(uint32_t)off, raw});
        }
    }

    // Scan lanjutan: saring terhadap memori terbaru.
    void next(const uint8_t* mem, size_t len, const Query& q) {
        const int w = typeWidth(type_);
        if (all_) {
            std::vector<Hit> out;
            size_t n = std::min(len, snap_.size());
            for (size_t off = 0; off + w <= n; off += w) {
                uint64_t cur = loadRaw(mem + off, w);
                uint64_t prev = loadRaw(snap_.data() + off, w);
                if (match(type_, cur, prev, q)) out.push_back({(uint32_t)off, cur});
            }
            hits_.swap(out);
            all_ = false;
            std::vector<uint8_t>().swap(snap_);
            return;
        }
        size_t k = 0;
        for (size_t i = 0; i < hits_.size(); i++) {
            Hit h = hits_[i];
            if (h.off + w > len) continue;
            uint64_t cur = loadRaw(mem + h.off, w);
            if (match(type_, cur, h.prev, q)) { h.prev = cur; hits_[k++] = h; }
        }
        hits_.resize(k);
    }

private:
    std::vector<Hit> hits_;
    std::vector<uint8_t> snap_;
    bool started_ = false, all_ = false;
    int type_ = T_I32;
    size_t len_ = 0;
};

}  // namespace ms
