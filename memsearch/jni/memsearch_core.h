// Logika pencarian memori murni (tanpa JNI / Android) supaya mudah diuji di PC.
// Ruang pencarian = daftar segmen alamat (bisa satu region RAM NDS atau seluruh memori proses).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace ms {

enum Type { T_I8 = 0, T_I16, T_I32, T_I64, T_F32, T_F64, T_AUTO_INT, T_AUTO_FLT };
enum Op { EQ = 0, NE, GT, LT, RANGE, CHANGED, UNCHANGED, INCREASED, DECREASED, INC_BY, DEC_BY };

static const size_t HIT_CAP = 2000000;          // maksimum hasil yang disimpan
static const size_t FUZZY_MAX = 192u << 20;     // maksimum snapshot untuk "nilai tak diketahui"
static const size_t CHUNK = 4u << 20;           // ukuran blok baca

static inline int typeWidth(int t) { static const int w[] = {1, 2, 4, 8, 4, 8}; return (t >= 0 && t <= 5) ? w[t] : 4; }
static inline bool isFloat(int t) { return t == 4 || t == 5; }

struct Num { int64_t i; double f; };
struct Query { int op; Num a, b; };
struct Seg { uint64_t start, size; };
typedef std::function<bool(uint64_t, void*, size_t)> ReadFn;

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

// Alamat 56-bit + tipe di byte teratas; prev = nilai mentah pada scan sebelumnya.
struct Hit { uint64_t a; uint64_t prev; };
static inline int hitType(const Hit& h) { return (int)(h.a >> 56); }
static inline uint64_t hitAddr(const Hit& h) { return h.a & 0x00FFFFFFFFFFFFFFull; }

// Kurangi segmen dengan daftar rentang terlarang (mis. buffer milik pemindai sendiri),
// lalu rapikan agar awal/akhir kelipatan 8 supaya perataan konsisten.
static inline std::vector<Seg> subtract(const std::vector<Seg>& segs, std::vector<Seg> ex) {
    std::sort(ex.begin(), ex.end(), [](const Seg& a, const Seg& b) { return a.start < b.start; });
    std::vector<Seg> out;
    for (const Seg& s : segs) {
        uint64_t cur = s.start, end = s.start + s.size;
        for (const Seg& e : ex) {
            uint64_t es = e.start, ee = e.start + e.size;
            if (ee <= cur || es >= end) continue;
            if (es > cur) out.push_back({cur, es - cur});
            cur = std::max(cur, ee);
            if (cur >= end) break;
        }
        if (cur < end) out.push_back({cur, end - cur});
    }
    std::vector<Seg> fin;
    for (const Seg& s : out) {
        uint64_t a = (s.start + 7) & ~7ull, b = (s.start + s.size) & ~7ull;
        if (b > a) fin.push_back({a, b - a});
    }
    return fin;
}

static inline std::vector<uint8_t>& chunkBuf() {
    static std::vector<uint8_t> c(CHUNK);
    return c;
}

static inline void pushHit(std::vector<Hit>& out, uint64_t addr, int t, uint64_t raw) {
    Hit h; h.a = addr | ((uint64_t)t << 56); h.prev = raw;
    out.push_back(h);
}

static inline void scanChunk(const uint8_t* mem, size_t len, uint64_t base, int t, const Query& q,
                             std::vector<Hit>& out) {
    const int w = typeWidth(t);
    const size_t n = len / w;
    if (q.op == EQ && !isFloat(t)) {  // jalur cepat: bilangan bulat sama dengan
        switch (w) {
            case 4: { uint32_t tv = (uint32_t)q.a.i;
                for (size_t i = 0; i < n && out.size() < HIT_CAP; i++) { uint32_t v; memcpy(&v, mem + i * 4, 4); if (v == tv) pushHit(out, base + i * 4, t, v); }
                return; }
            case 2: { uint16_t tv = (uint16_t)q.a.i;
                for (size_t i = 0; i < n && out.size() < HIT_CAP; i++) { uint16_t v; memcpy(&v, mem + i * 2, 2); if (v == tv) pushHit(out, base + i * 2, t, v); }
                return; }
            case 1: { uint8_t tv = (uint8_t)q.a.i;
                for (size_t i = 0; i < n && out.size() < HIT_CAP; i++) { if (mem[i] == tv) pushHit(out, base + i, t, mem[i]); }
                return; }
            case 8: { uint64_t tv = (uint64_t)q.a.i;
                for (size_t i = 0; i < n && out.size() < HIT_CAP; i++) { uint64_t v; memcpy(&v, mem + i * 8, 8); if (v == tv) pushHit(out, base + i * 8, t, v); }
                return; }
        }
    }
    for (size_t i = 0; i < n && out.size() < HIT_CAP; i++) {
        uint64_t raw = loadRaw(mem + i * w, w);
        if (match(t, raw, 0, q)) pushHit(out, base + i * w, t, raw);
    }
}

class Scanner {
public:
    enum Status { OK = 0, TRUNCATED = 1, FUZZY_TOO_BIG = 2, AUTO_FUZZY = 3 };

    void reset() {
        std::vector<Hit>().swap(hits_);
        std::vector<uint8_t>().swap(snapBuf_);
        snaps_.clear();
        started_ = false; fuzzy_ = false; type_ = T_I32; status_ = OK; fuzzyCount_ = 0;
    }
    bool started() const { return started_; }
    bool fuzzy() const { return fuzzy_; }
    int type() const { return type_; }
    int status() const { return status_; }
    size_t count() const { return fuzzy_ ? fuzzyCount_ : hits_.size(); }
    const std::vector<Hit>& hits() const { return hits_; }

    void first(const std::vector<Seg>& segs0, const ReadFn& rd, int type, bool unknown, const Query& q) {
        reset();
        type_ = type;
        const bool fuzzy = unknown || q.op >= CHANGED;
        if (fuzzy && type >= T_AUTO_INT) { status_ = AUTO_FUZZY; return; }
        started_ = true;
        std::vector<uint8_t>& buf = chunkBuf();
        std::vector<Seg> ex;
        ex.push_back({(uint64_t)(uintptr_t)buf.data(), buf.size()});

        if (fuzzy) {
            uint64_t pre = 0;
            for (const Seg& s : subtract(segs0, ex)) pre += s.size;
            if (pre > FUZZY_MAX) { status_ = FUZZY_TOO_BIG; started_ = false; return; }
            snapBuf_.assign((size_t)pre, 0);
            ex.push_back({(uint64_t)(uintptr_t)snapBuf_.data(), snapBuf_.size()});
            std::vector<Seg> segs = subtract(segs0, ex);
            size_t off = 0, total = 0;
            for (const Seg& s : segs) {
                uint64_t pos = 0;
                for (; pos < s.size; pos += CHUNK) {
                    size_t n = (size_t)std::min<uint64_t>(CHUNK, s.size - pos);
                    if (off + pos + n > snapBuf_.size()) break;
                    if (!rd(s.start + pos, snapBuf_.data() + off + pos, n)) break;
                }
                uint64_t got = std::min<uint64_t>(pos, s.size);
                if (got) { snaps_.push_back({s.start, (size_t)got, off}); off += (size_t)got; total += (size_t)got; }
            }
            fuzzy_ = true;
            fuzzyCount_ = total / typeWidth(type);
            return;
        }

        hits_.reserve(HIT_CAP);  // alamat tetap -> bisa dikecualikan dari pemindaian
        ex.push_back({(uint64_t)(uintptr_t)hits_.data(), HIT_CAP * sizeof(Hit)});
        std::vector<Seg> segs = subtract(segs0, ex);
        std::vector<int> types;
        if (type == T_AUTO_INT) { types.push_back(T_I32); types.push_back(T_I16); types.push_back(T_I8); }
        else if (type == T_AUTO_FLT) { types.push_back(T_F32); types.push_back(T_F64); }
        else types.push_back(type);
        for (const Seg& s : segs) {
            for (uint64_t pos = 0; pos < s.size && hits_.size() < HIT_CAP; pos += CHUNK) {
                size_t n = (size_t)std::min<uint64_t>(CHUNK, s.size - pos);
                if (!rd(s.start + pos, buf.data(), n)) continue;
                for (int t : types) scanChunk(buf.data(), n, s.start + pos, t, q, hits_);
            }
        }
        if (types.size() > 1)
            std::sort(hits_.begin(), hits_.end(), [](const Hit& x, const Hit& y) { return x.a < y.a; });
        if (hits_.size() >= HIT_CAP) status_ = TRUNCATED;
    }

    void next(const ReadFn& rd, const Query& q) {
        if (!started_) return;
        std::vector<uint8_t>& buf = chunkBuf();
        if (fuzzy_) {
            const int w = typeWidth(type_);
            std::vector<Hit> out;
            bool full = false;
            for (const Snap& sp : snaps_) {
                for (uint64_t pos = 0; pos < sp.size && !full; pos += CHUNK) {
                    size_t n = (size_t)std::min<uint64_t>(CHUNK, sp.size - pos);
                    if (!rd(sp.start + pos, buf.data(), n)) continue;
                    for (size_t o = 0; o + w <= n; o += w) {
                        uint64_t cur = loadRaw(buf.data() + o, w);
                        uint64_t prev = loadRaw(snapBuf_.data() + sp.off + pos + o, w);
                        if (match(type_, cur, prev, q)) {
                            pushHit(out, sp.start + pos + o, type_, cur);
                            if (out.size() >= HIT_CAP) { full = true; break; }
                        }
                    }
                }
            }
            hits_.swap(out);
            fuzzy_ = false;
            std::vector<uint8_t>().swap(snapBuf_);
            snaps_.clear();
            status_ = full ? TRUNCATED : OK;
            return;
        }
        const size_t BLK = 64 << 10;
        uint64_t cbase = 0;
        size_t clen = 0, k = 0;
        for (size_t i = 0; i < hits_.size(); i++) {
            Hit h = hits_[i];
            const int t = hitType(h), w = typeWidth(t);
            const uint64_t a = hitAddr(h);
            uint8_t tmp[8];
            const uint8_t* p = nullptr;
            if (clen && a >= cbase && a + w <= cbase + clen) {
                p = buf.data() + (a - cbase);
            } else {
                uint64_t nb = a & ~(uint64_t)(BLK - 1);
                if (rd(nb, buf.data(), BLK)) { cbase = nb; clen = BLK; p = buf.data() + (a - cbase); }
                else { clen = 0; if (rd(a, tmp, w)) p = tmp; }
            }
            if (!p) continue;
            uint64_t cur = loadRaw(p, w);
            if (match(t, cur, h.prev, q)) { h.prev = cur; hits_[k++] = h; }
        }
        hits_.resize(k);
    }

private:
    struct Snap { uint64_t start; size_t size; size_t off; };
    std::vector<Hit> hits_;
    std::vector<uint8_t> snapBuf_;
    std::vector<Snap> snaps_;
    bool started_ = false, fuzzy_ = false;
    int type_ = T_I32, status_ = OK;
    size_t fuzzyCount_ = 0;
};

}  // namespace ms
