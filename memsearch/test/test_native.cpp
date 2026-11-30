// Uji integrasi native di Linux (mmap meniru RAM NDS di dalam proses).
#define MEMSEARCH_NO_JNI
#include "../jni/memsearch.cpp"
#include <cassert>

static const uint8_t LOGO[16] = {0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21,
                                 0x3D, 0x84, 0x82, 0x0A, 0x84, 0xE4, 0x09, 0xAD};

static uint8_t* mk(size_t sz) {
    void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(p != MAP_FAILED);
    return (uint8_t*)p;
}

int main() {
    // RAM palsu: header di 0x3FFE00 (judul + kode game), logo di +0xC0
    uint8_t* ram = mk(0x400000);
    uint32_t* w = (uint32_t*)ram;
    for (int i = 0; i < 0x1000; i++) w[i] = 0xABCD0000u + i;
    w[0x4000 / 4] = 100;                                  // "HP" di offset 0x4000
    float hp = 1.5f; memcpy(ram + 0x8000, &hp, 4);        // float di 0x8000
    memcpy(ram + 0x3FFE00, "TESTGAME\0\0\0\0", 12);
    memcpy(ram + 0x3FFE0C, "ABCD", 4);
    memcpy(ram + 0x3FFEC0, LOGO, 16);

    // umpan: region 4 MiB penuh data (akan menang di heuristik, tapi bukan RAM)
    uint8_t* decoy = mk(0x400000);
    memset(decoy, 0x5A, 0x400000);
    // umpan 2: ROM di buffer (logo di +0xC0 tapi tidak ada ruang RAM sebelum itu)
    uint8_t* rom = mk(0x800000);
    memcpy(rom + 0xC0, LOGO, 16);

    Region r; std::string note;
    assert(detectByHeader(&r, &note));
    printf("%s\n", note.c_str());
    assert(r.start == (uint64_t)(uintptr_t)ram && r.size == 0x400000);

    assert(autoSelect());
    assert(g_start == (uint64_t)(uintptr_t)ram);

    // baca via alamat NDS
    uint64_t p;
    assert(ndsToProc(0x02004000, 4, &p) && p == (uint64_t)(uintptr_t)(ram + 0x4000));
    uint32_t v = 0; assert(rdMem(p, &v, 4) && v == 100);
    assert(!ndsToProc(0x01FFFFFC, 4, &p));                 // di bawah region
    assert(!ndsToProc(0x02400000, 4, &p));                 // di atas region

    // pindai lewat snapshot nyata
    std::vector<uint8_t> buf; assert(snapshot(buf));
    ms::Scanner s; ms::Query q; q.op = ms::EQ; q.a.i = 100; q.a.f = 0; q.b = q.a;
    s.first(buf.data(), buf.size(), ms::T_I32, false, q);
    assert(s.count() == 1 && s.hits()[0].off == 0x4000);
    ms::Query qf; qf.op = ms::EQ; qf.a.i = 0; qf.a.f = 1.5; qf.b = qf.a;
    ms::Scanner sf; sf.first(buf.data(), buf.size(), ms::T_F32, false, qf);
    assert(sf.count() == 1 && sf.hits()[0].off == 0x8000);

    // tulis
    uint32_t nv = 7;
    assert(ndsToProc(0x02004000, 4, &p) && wrMem(p, &nv, 4));
    assert(*(uint32_t*)(ram + 0x4000) == 7);

    // freeze: kunci ke 100 lalu ubah paksa; nilai harus kembali
    {
        std::lock_guard<std::mutex> lk(g_frzMu);
        uint32_t keep = 100;
        g_frozen[0x02004000] = std::vector<uint8_t>((uint8_t*)&keep, (uint8_t*)&keep + 4);
    }
    startFreezer();
    *(volatile uint32_t*)(ram + 0x4000) = 5;
    struct timespec ts = {0, 150 * 1000 * 1000}; nanosleep(&ts, nullptr);
    assert(*(volatile uint32_t*)(ram + 0x4000) == 100);
    { std::lock_guard<std::mutex> lk(g_frzMu); g_frozen.clear(); }
    nanosleep(&ts, nullptr);
    *(volatile uint32_t*)(ram + 0x4000) = 5;
    nanosleep(&ts, nullptr);
    assert(*(volatile uint32_t*)(ram + 0x4000) == 5);      // dilepas -> tidak dikunci lagi

    // region hilang -> mappedRange false, tidak crash
    munmap(decoy, 0x400000);
    assert(!mappedRange((uint64_t)(uintptr_t)decoy, 0x400000));
    puts("tes native lulus");
}
