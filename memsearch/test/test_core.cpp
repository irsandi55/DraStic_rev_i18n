// Uji logika pemindai (tanpa Android).
#include "../jni/memsearch_core.h"
#include <cassert>
#include <cstdio>
using namespace ms;

static Query Q(int op, int64_t ai = 0, double af = 0, int64_t bi = 0, double bf = 0) {
    Query q; q.op = op; q.a.i = ai; q.a.f = af; q.b.i = bi; q.b.f = bf; return q;
}

int main() {
    std::vector<uint8_t> ram(0x400000, 0);
    auto w32 = [&](uint32_t o, uint32_t v) { memcpy(&ram[o], &v, 4); };
    auto wf = [&](uint32_t o, float v) { memcpy(&ram[o], &v, 4); };

    // --- Dword exact lalu persempit
    w32(0x1000, 100); w32(0x2000, 100); w32(0x3000, 7);
    Scanner s;
    s.first(ram.data(), ram.size(), T_I32, false, Q(EQ, 100));
    assert(s.count() == 2 && !s.fuzzy());
    w32(0x1000, 95);
    s.next(ram.data(), ram.size(), Q(EQ, 95));
    assert(s.count() == 1 && s.hits()[0].off == 0x1000);

    // --- fuzzy: tak diketahui -> turun -> tetap
    Scanner u;
    u.first(ram.data(), ram.size(), T_I32, true, Q(EQ));
    assert(u.fuzzy() && u.count() == 0x400000 / 4);
    w32(0x1000, 90);
    u.next(ram.data(), ram.size(), Q(DECREASED));
    assert(!u.fuzzy() && u.count() == 1 && u.hits()[0].off == 0x1000);
    u.next(ram.data(), ram.size(), Q(UNCHANGED));
    assert(u.count() == 1);
    w32(0x1000, 80);
    u.next(ram.data(), ram.size(), Q(DEC_BY, 10));
    assert(u.count() == 1);
    w32(0x1000, 81);
    u.next(ram.data(), ram.size(), Q(INC_BY, 1));
    assert(u.count() == 1);

    // --- range
    Scanner r;
    r.first(ram.data(), ram.size(), T_I32, false, Q(RANGE, 80, 0, 100, 0));
    assert(r.count() == 2);   // 81 dan 100

    // --- 16-bit, 8-bit bertanda & wrap
    ram[0x50] = 0x34; ram[0x51] = 0x12;
    Scanner h; h.first(ram.data(), ram.size(), T_I16, false, Q(EQ, 0x1234));
    assert(h.count() == 1 && h.hits()[0].off == 0x50);
    ram[0x60] = 127;
    Scanner b; b.first(ram.data(), ram.size(), T_I8, false, Q(EQ, 127));
    assert(b.count() == 1);
    ram[0x60] = 128;                       // -128 sebagai int8
    b.next(ram.data(), ram.size(), Q(INC_BY, 1));
    assert(b.count() == 1);                // 127 + 1 membungkus ke -128
    b.next(ram.data(), ram.size(), Q(LT, 0));
    assert(b.count() == 1);

    // --- float & double
    wf(0x4000, 1.5f);
    Scanner f; f.first(ram.data(), ram.size(), T_F32, false, Q(EQ, 0, 1.5));
    assert(f.count() == 1 && f.hits()[0].off == 0x4000);
    wf(0x4000, 2.25f);
    f.next(ram.data(), ram.size(), Q(INC_BY, 0, 0.75));
    assert(f.count() == 1);
    f.next(ram.data(), ram.size(), Q(RANGE, 0, 2.0, 0, 3.0));
    assert(f.count() == 1);
    wf(0x4000, 0.1f);
    Scanner f2; f2.first(ram.data(), ram.size(), T_F32, false, Q(EQ, 0, 0.1));
    assert(f2.count() == 1);               // 0.1 diketik sebagai double tetap cocok dengan float
    double d = 123456.789;
    memcpy(&ram[0x5000], &d, 8);
    Scanner dd; dd.first(ram.data(), ram.size(), T_F64, false, Q(EQ, 0, 123456.789));
    assert(dd.count() == 1 && dd.hits()[0].off == 0x5000);

    // --- 64-bit
    int64_t big = 0x1122334455667788LL;
    memcpy(&ram[0x6000], &big, 8);
    Scanner q64; q64.first(ram.data(), ram.size(), T_I64, false, Q(EQ, big));
    assert(q64.count() == 1 && q64.hits()[0].off == 0x6000);

    puts("tes inti lulus");
}
