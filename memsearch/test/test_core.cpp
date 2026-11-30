#include "../jni/memsearch_core.h"
#include <cassert>
#include <cstdio>
using namespace ms;

int main() {
    std::vector<uint8_t> ram(0x400000, 0);
    auto w32 = [&](uint32_t o, uint32_t v) { memcpy(&ram[o], &v, 4); };
    w32(0x1000, 100); w32(0x2000, 100); w32(0x3000, 7);

    Scanner s;
    s.first(ram.data(), ram.size(), 4, false, 100, EQ);
    assert(s.count() == 2);

    w32(0x1000, 95);
    s.next(ram.data(), ram.size(), 95, EQ);
    assert(s.count() == 1 && s.hits()[0].off == 0x1000);

    Scanner u;
    u.first(ram.data(), ram.size(), 4, true, 0, EQ);
    assert(u.count() == 0x400000 / 4);
    w32(0x1000, 90);
    u.next(ram.data(), ram.size(), 0, DECREASED);
    assert(u.count() == 1 && u.hits()[0].off == 0x1000);
    u.next(ram.data(), ram.size(), 0, UNCHANGED);
    assert(u.count() == 1);

    ram[0x50] = 0x34; ram[0x51] = 0x12;
    Scanner h; h.first(ram.data(), ram.size(), 2, false, 0x1234, EQ);
    assert(h.count() == 1 && h.hits()[0].off == 0x50);

    uint32_t c[2];
    toActionReplay(0x02001000, 99, 4, c);
    assert(c[0] == 0x02001000 && c[1] == 99);
    toActionReplay(0x02001000, 0xABCD, 2, c);
    assert(c[0] == 0x12001000 && c[1] == 0xABCD);
    toActionReplay(0x02001000, 0xFF, 1, c);
    assert(c[0] == 0x22001000 && c[1] == 0xFF);
    puts("semua tes lulus");
}
