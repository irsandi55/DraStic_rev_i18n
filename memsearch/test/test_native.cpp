// Uji integrasi native di Linux (mmap meniru RAM NDS dan memori proses lain).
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
static ms::Query Q(int op, int64_t ai = 0, double af = 0) {
    ms::Query q; q.op = op; q.a.i = ai; q.a.f = af; q.b = q.a; return q;
}
static bool hasHit(uint64_t addr) {
    for (auto& h : g_scan.hits()) if (ms::hitAddr(h) == addr) return true;
    return false;
}

int main() {
    // RAM palsu dengan header di 0x3FFE00 (judul + kode game) dan logo di +0xC0
    uint8_t* ram = mk(0x400000);
    uint32_t magic = 0x5EEDBEEF;
    memcpy(ram + 0x4000, &magic, 4);
    memcpy(ram + 0x3FFE00, "TESTGAME\0\0\0\0", 12);
    memcpy(ram + 0x3FFE0C, "ABCD", 4);
    memcpy(ram + 0x3FFEC0, LOGO, 16);
    uint8_t* decoy = mk(0x400000);                      // region 4 MiB penuh data
    memset(decoy, 0x5A, 0x400000);
    uint32_t magic2 = 0x5EEDBEEF; memcpy(decoy + 0x9000, &magic2, 4);
    uint8_t* rom = mk(0x800000);                        // logo di +0xC0 tanpa ruang RAM sebelumnya
    memcpy(rom + 0xC0, LOGO, 16);

    // --- mode otomatis: RAM terdeteksi dari header, ruang = hanya RAM
    assert(setSpace(0));
    printf("%s\n", getInfo().c_str());
    assert(g_ram.start == (uint64_t)(uintptr_t)ram && g_space.size() == 1);
    assert(doScan(true, ms::T_I32, false, Q(ms::EQ, (int32_t)magic)) == 1);
    assert(hasHit((uint64_t)(uintptr_t)ram + 0x4000));

    // --- semua memori: nilai di RAM *dan* di region lain sama-sama ketemu, RAM tetap dikenali
    g_mode = 2;                                         // doScan mendeteksi ulang sesuai mode
    assert(setSpace(2));
    assert(g_ram.start == (uint64_t)(uintptr_t)ram);
    int n = doScan(true, ms::T_I32, false, Q(ms::EQ, (int32_t)magic));
    assert(n >= 2 && hasHit((uint64_t)(uintptr_t)ram + 0x4000) && hasHit((uint64_t)(uintptr_t)decoy + 0x9000));
    // saring: ubah nilai di RAM saja, lalu cari nilai baru -> hanya RAM
    uint32_t nv = 1234567;
    memcpy(ram + 0x4000, &nv, 4);
    assert(doScan(false, ms::T_I32, false, Q(ms::EQ, (int32_t)nv)) == 1);
    assert(hasHit((uint64_t)(uintptr_t)ram + 0x4000));

    // --- tanpa header: mode otomatis beralih ke semua memori, NDS tidak diketahui
    g_mode = 0;
    memset(ram + 0x3FFEC0, 0, 16);
    assert(setSpace(0));
    assert(g_ram.start == 0 && g_space.size() >= 1);
    memcpy(ram + 0x4000, &magic, 4);
    n = doScan(true, ms::T_I32, false, Q(ms::EQ, (int32_t)magic));
    assert(n >= 2 && hasHit((uint64_t)(uintptr_t)ram + 0x4000));
    // mode 1 tanpa header: tebakan hanya bekerja untuk region persis 4 MiB (mapping bertetangga
    // digabung kernel), jadi boleh gagal -- yang penting tidak crash dan memberi pesan
    bool ok1 = setSpace(1);
    assert(ok1 || !getInfo().empty());

    // --- fuzzy di ruang kecil (RAM saja) jalan, di semua memori boleh ditolak bila terlalu besar
    memcpy(ram + 0x3FFEC0, LOGO, 16);
    assert(setSpace(0));
    assert(doScan(true, ms::T_I32, true, Q(ms::EQ)) > 0 && g_scan.fuzzy());
    uint32_t up = 9999; memcpy(ram + 0x5000, &up, 4);
    assert(doScan(false, ms::T_I32, false, Q(ms::INCREASED)) >= 1);
    assert(hasHit((uint64_t)(uintptr_t)ram + 0x5000));

    // --- tulis hanya ke ruang yang pernah dipakai
    uint64_t target = (uint64_t)(uintptr_t)ram + 0x6000;
    assert(inWritable(target, 4));
    uint32_t stackVar = 5;
    assert(!inWritable((uint64_t)(uintptr_t)&stackVar, 4));
    uint32_t w7 = 7;
    assert(wrMem(target, &w7, 4) && *(uint32_t*)(ram + 0x6000) == 7);

    // --- freeze (kunci alamat 64-bit)
    {
        std::lock_guard<std::mutex> lk(g_frzMu);
        uint32_t keep = 100;
        g_frozen[target] = std::vector<uint8_t>((uint8_t*)&keep, (uint8_t*)&keep + 4);
    }
    startFreezer();
    *(volatile uint32_t*)(ram + 0x6000) = 5;
    struct timespec ts = {0, 150 * 1000 * 1000}; nanosleep(&ts, nullptr);
    assert(*(volatile uint32_t*)(ram + 0x6000) == 100);
    { std::lock_guard<std::mutex> lk(g_frzMu); g_frozen.clear(); }
    nanosleep(&ts, nullptr);
    *(volatile uint32_t*)(ram + 0x6000) = 5;
    nanosleep(&ts, nullptr);
    assert(*(volatile uint32_t*)(ram + 0x6000) == 5);

    // --- region hilang: tidak crash
    munmap(decoy, 0x400000);
    assert(!mappedRange((uint64_t)(uintptr_t)decoy, 0x400000));
    puts("tes native lulus");
}
