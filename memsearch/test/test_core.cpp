// Uji logika pemindai (tanpa Android): ruang alamat nyata berisi beberapa segmen.
#include "../jni/memsearch_core.h"
#include <cassert>
#include <cstdio>
using namespace ms;

static Query Q(int op, int64_t ai = 0, double af = 0, int64_t bi = 0, double bf = 0) {
    Query q; q.op = op; q.a.i = ai; q.a.f = af; q.b.i = bi; q.b.f = bf; return q;
}

struct Mem {
    std::vector<uint8_t> m1, m2;
    uint64_t b1, b2;
    Mem() : m1(0x400000, 0), m2(0x200000, 0) { b1 = (uint64_t)(uintptr_t)m1.data(); b2 = (uint64_t)(uintptr_t)m2.data(); }
    ReadFn rd() {
        return [this](uint64_t a, void* o, size_t n) {
            auto in = [&](uint64_t b, size_t sz) { return a >= b && a + n <= b + sz; };
            if (in(b1, m1.size()) || in(b2, m2.size()) ||
                in((uint64_t)(uintptr_t)chunkBuf().data(), chunkBuf().size())) {
                memmove(o, (const void*)(uintptr_t)a, n);
                return true;
            }
            return false;
        };
    }
    std::vector<Seg> segs() { return {{b1, m1.size()}, {b2, m2.size()}}; }
    void w32(uint64_t a, uint32_t v) { memcpy((void*)(uintptr_t)a, &v, 4); }
    void wf(uint64_t a, float v) { memcpy((void*)(uintptr_t)a, &v, 4); }
};

int main() {
    Mem m;
    // --- Dword di dua segmen, lalu persempit
    m.w32(m.b1 + 0x1000, 100); m.w32(m.b2 + 0x2000, 100); m.w32(m.b1 + 0x3000, 7);
    Scanner s;
    s.first(m.segs(), m.rd(), T_I32, false, Q(EQ, 100));
    assert(s.count() == 2 && !s.fuzzy());
    assert(hitAddr(s.hits()[0]) == m.b1 + 0x1000 && hitAddr(s.hits()[1]) == m.b2 + 0x2000);
    m.w32(m.b2 + 0x2000, 95);
    s.next(m.rd(), Q(EQ, 95));
    assert(s.count() == 1 && hitAddr(s.hits()[0]) == m.b2 + 0x2000);

    // --- fuzzy: tak diketahui -> turun -> turun sebesar -> naik sebesar
    m.w32(m.b1 + 0x1000, 100); m.w32(m.b2 + 0x2000, 100); m.w32(m.b1 + 0x3000, 0);
    Scanner u;
    u.first(m.segs(), m.rd(), T_I32, true, Q(EQ));
    assert(u.fuzzy() && u.count() == (0x400000 + 0x200000) / 4);
    m.w32(m.b1 + 0x1000, 90); m.w32(m.b2 + 0x2000, 120);
    u.next(m.rd(), Q(DECREASED));
    assert(!u.fuzzy() && u.count() == 1 && hitAddr(u.hits()[0]) == m.b1 + 0x1000);
    m.w32(m.b1 + 0x1000, 80);
    u.next(m.rd(), Q(DEC_BY, 10));
    assert(u.count() == 1);
    m.w32(m.b1 + 0x1000, 81);
    u.next(m.rd(), Q(INC_BY, 1));
    assert(u.count() == 1);
    u.next(m.rd(), Q(UNCHANGED));
    assert(u.count() == 1);

    // --- range (81 di b1, 120 di b2)
    Scanner r; r.first(m.segs(), m.rd(), T_I32, false, Q(RANGE, 80, 0, 100, 0));
    assert(r.count() == 1);

    // --- 16-bit
    m.m1[0x50] = 0x34; m.m1[0x51] = 0x12;
    Scanner h; h.first(m.segs(), m.rd(), T_I16, false, Q(EQ, 0x1234));
    assert(h.count() == 1 && hitAddr(h.hits()[0]) == m.b1 + 0x50);

    // --- Byte bertanda + wrap
    m.w32(m.b1 + 0x1000, 0); m.w32(m.b2 + 0x2000, 0);
    m.m1[0x60] = 127;
    Scanner b; b.first(m.segs(), m.rd(), T_I8, false, Q(EQ, 127));
    assert(b.count() == 1);
    m.m1[0x60] = 128;
    b.next(m.rd(), Q(INC_BY, 1));
    assert(b.count() == 1);
    b.next(m.rd(), Q(LT, 0));
    assert(b.count() == 1);
    m.m1[0x60] = 0; m.m1[0x50] = m.m1[0x51] = 0;

    // --- Auto (int): dword 100 -> hit Dword, Word, Byte di alamat sama
    m.w32(m.b1 + 0x4000, 100);
    Scanner a; a.first(m.segs(), m.rd(), T_AUTO_INT, false, Q(EQ, 100));
    assert(a.count() == 3);
    for (auto& x : a.hits()) assert(hitAddr(x) == m.b1 + 0x4000);
    m.w32(m.b1 + 0x4000, 300);                       // 0x12C: byte rendah = 0x2C (bukan 300)
    a.next(m.rd(), Q(EQ, 300));
    assert(a.count() == 2);                          // Dword & Word
    int types = 0; for (auto& x : a.hits()) types |= 1 << hitType(x);
    assert(types == ((1 << T_I32) | (1 << T_I16)));
    m.w32(m.b1 + 0x4000, 0);

    // --- Auto (float)
    m.wf(m.b2 + 0x100, 1.5f);
    Scanner af; af.first(m.segs(), m.rd(), T_AUTO_FLT, false, Q(EQ, 0, 1.5));
    assert(af.count() == 1 && hitType(af.hits()[0]) == T_F32);
    m.wf(m.b2 + 0x100, 0.0f);

    // --- float 0.1 (diketik sebagai double) tetap cocok dengan float
    m.wf(m.b2 + 0x200, 0.1f);
    Scanner f2; f2.first(m.segs(), m.rd(), T_F32, false, Q(EQ, 0, 0.1));
    assert(f2.count() == 1);
    m.wf(m.b2 + 0x200, 0.0f);

    // --- 64-bit
    int64_t big = 0x1122334455667788LL;
    memcpy(&m.m1[0x6000], &big, 8);
    Scanner q64; q64.first(m.segs(), m.rd(), T_I64, false, Q(EQ, big));
    assert(q64.count() == 1 && hitAddr(q64.hits()[0]) == m.b1 + 0x6000);
    memset(&m.m1[0x6000], 0, 8);

    // --- terlalu banyak hasil -> TRUNCATED di HIT_CAP
    Scanner t; t.first(m.segs(), m.rd(), T_I8, false, Q(EQ, 0));
    assert(t.status() == Scanner::TRUNCATED && t.count() == HIT_CAP);

    // --- Auto + fuzzy ditolak; ruang terlalu besar untuk fuzzy ditolak
    Scanner af2; af2.first(m.segs(), m.rd(), T_AUTO_INT, true, Q(EQ));
    assert(af2.status() == Scanner::AUTO_FUZZY && !af2.started());
    std::vector<Seg> huge = {{0x100000000ull, 300ull << 20}};
    Scanner big2; big2.first(huge, [](uint64_t, void*, size_t) { return false; }, T_I32, true, Q(EQ));
    assert(big2.status() == Scanner::FUZZY_TOO_BIG && !big2.started());

    // --- buffer milik pemindai sendiri tidak ikut dipindai (tak ada hit "hantu")
    m.w32(m.b1 + 0x7000, 4242);
    chunkBuf(); uint32_t ghost = 4242; memcpy(&chunkBuf()[128], &ghost, 4);
    std::vector<Seg> withSelf = m.segs();
    withSelf.push_back({(uint64_t)(uintptr_t)chunkBuf().data(), chunkBuf().size()});
    Scanner g; g.first(withSelf, m.rd(), T_I32, false, Q(EQ, 4242));
    assert(g.count() == 1 && hitAddr(g.hits()[0]) == m.b1 + 0x7000);

    // --- subtract
    std::vector<Seg> sub = subtract({{0x1000, 0x4000}}, {{0x2000, 0x1000}});
    assert(sub.size() == 2 && sub[0].start == 0x1000 && sub[0].size == 0x1000 &&
           sub[1].start == 0x3000 && sub[1].size == 0x2000);

    puts("tes inti lulus");
}
