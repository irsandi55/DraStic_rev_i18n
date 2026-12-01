// JNI: membaca/menulis memori proses DraStic dari dalam proses sendiri.
// Ruang pencarian: RAM NDS (dikenali dari header ROM di 0x027FFE00), atau seluruh memori
// anonim proses (seperti GameGuardian). Akses lewat /proc/self/mem; jika gagal, langsung ke
// ruang alamat sendiri setelah mincore.
#ifndef MEMSEARCH_NO_JNI
#include <jni.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include "memsearch_core.h"

static ms::Scanner g_scan;
static std::mutex g_spMu;
static std::vector<ms::Seg> g_space;     // ruang pencarian aktif
static std::vector<ms::Seg> g_writable;  // semua ruang yang pernah dipakai (izin tulis/bekukan)
static ms::Seg g_ram = {0, 0};           // RAM NDS 4 MiB bila diketahui (0 = tidak diketahui)
static int g_mode = 0;                   // 0 otomatis, 1 RAM NDS, 2 semua memori, 3 manual
static std::string g_diag, g_info;
static std::mutex g_dgMu;

static void setDiag(const std::string& s) { std::lock_guard<std::mutex> l(g_dgMu); g_diag = s; }
[[maybe_unused]] static std::string getDiag() { std::lock_guard<std::mutex> l(g_dgMu); return g_diag; }
static void setInfo(const std::string& s) { std::lock_guard<std::mutex> l(g_dgMu); g_info = s; }
static std::string getInfo() { std::lock_guard<std::mutex> l(g_dgMu); return g_info; }

static std::mutex g_frzMu;
static std::map<uint64_t, std::vector<uint8_t>> g_frozen;  // alamat proses -> byte yang dikunci
static std::once_flag g_frzOnce;

struct Region { uint64_t start, size; std::string name; };

// ---------------------------------------------------------------- akses memori
static int g_fd = -1;
static bool g_fdRW = false;
static std::once_flag g_fdOnce;

static int memFd() {
    std::call_once(g_fdOnce, [] {
        g_fd = open("/proc/self/mem", O_RDWR | O_CLOEXEC);
        if (g_fd >= 0) g_fdRW = true;
        else g_fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    });
    return g_fd;
}

static bool mappedRange(uint64_t addr, size_t len) {
    uint64_t pg = (uint64_t)sysconf(_SC_PAGESIZE);
    uint64_t s = addr & ~(pg - 1), e = (addr + len + pg - 1) & ~(pg - 1);
    std::vector<unsigned char> vec((size_t)((e - s) / pg));
    return mincore((void*)(uintptr_t)s, (size_t)(e - s), vec.data()) == 0;
}

static bool rdMem(uint64_t addr, void* out, size_t len, int* err = nullptr) {
    int fd = memFd(), e = 0;
    size_t done = 0;
    if (fd >= 0) {
        while (done < len) {
            ssize_t r = pread64(fd, (uint8_t*)out + done, len - done, (off64_t)(addr + done));
            if (r <= 0) { e = (r < 0) ? errno : 0; break; }
            done += (size_t)r;
        }
    } else e = errno;
    if (done == len) return true;
    if (mappedRange(addr, len)) { memcpy(out, (const void*)(uintptr_t)addr, len); return true; }
    if (err) *err = e;
    return false;
}

static bool wrMem(uint64_t addr, const void* data, size_t len) {
    int fd = memFd();
    if (fd >= 0 && g_fdRW) {
        size_t done = 0;
        while (done < len) {
            ssize_t r = pwrite64(fd, (const uint8_t*)data + done, len - done, (off64_t)(addr + done));
            if (r <= 0) break;
            done += (size_t)r;
        }
        if (done == len) return true;
    }
    if (mappedRange(addr, len)) { memcpy((void*)(uintptr_t)addr, data, len); return true; }
    return false;
}

static bool inSegs(const std::vector<ms::Seg>& v, uint64_t addr, size_t len) {
    for (const auto& s : v) if (addr >= s.start && addr + len <= s.start + s.size) return true;
    return false;
}
static bool inWritable(uint64_t addr, size_t len) {
    std::lock_guard<std::mutex> l(g_spMu);
    return inSegs(g_writable, addr, len);
}

// ---------------------------------------------------------------- daftar region
static bool nameAllowed(const std::string& path) {
    auto has = [&](const char* s) { return path.find(s) != std::string::npos; };
    if (path.empty() || path == "[heap]") return true;
    if (path.rfind("[anon", 0) == 0)
        return !(has("dalvik") || has("linear-alloc") || has("stack") || has("guard") || has("jit") ||
                 has("cfi") || has("art"));
    if (path.rfind("/dev/ashmem", 0) == 0 || has("/memfd:"))
        return !(has("dalvik") || has("jit") || has(".so") || has("art"));
    return false;
}

// rw-p, bukan executable, bukan file biasa.
static std::vector<Region> readMaps() {
    std::vector<Region> out;
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return out;
    char line[640];
    while (fgets(line, sizeof line, f)) {
        unsigned long long a, b;
        char perms[8];
        int n = 0;
        if (sscanf(line, "%llx-%llx %7s %*s %*s %*s %n", &a, &b, perms, &n) < 3) continue;
        std::string path = (n > 0) ? std::string(line + n) : "";
        while (!path.empty() && (path.back() == '\n' || path.back() == ' ')) path.pop_back();
        uint64_t size = b - a;
        if (perms[0] == 'r' && perms[1] == 'w' && perms[2] != 'x' && perms[3] == 'p' && nameAllowed(path))
            out.push_back({a, size, path});
    }
    fclose(f);
    return out;
}

// Seperti readMaps, tapi buffer baca milik pemindai sendiri dikeluarkan (isinya salinan memori
// yang dipindai, termasuk header ROM, sehingga bisa terdeteksi palsu) dan disaring menurut ukuran.
static std::vector<Region> readMapsSafe(uint64_t minSize, uint64_t maxSize) {
    std::vector<ms::Seg> ex;
    ex.push_back({(uint64_t)(uintptr_t)ms::chunkBuf().data(), ms::chunkBuf().size()});
    std::vector<Region> out;
    for (auto& r : readMaps()) {
        for (auto& pc : ms::subtract({{r.start, r.size}}, ex))
            if (pc.size >= minSize && pc.size <= maxSize) out.push_back({pc.start, pc.size, r.name});
    }
    return out;
}

static std::vector<ms::Seg> allSegs() {
    std::vector<ms::Seg> v;
    uint64_t total = 0;
    for (auto& r : readMapsSafe(64 << 10, 1ull << 30)) {
        if (total + r.size > (2ull << 30)) break;
        total += r.size;
        v.push_back({r.start, r.size});
    }
    return v;
}

static size_t nonzeroWords(const uint8_t* b, size_t len) {
    size_t c = 0, n = len / 4;
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, b + i * 4, 4);
        if (v) c++;
    }
    return c;
}

// Logo Nintendo (16 byte) ada di header ROM +0xC0; emulator menyalin header ke 0x027FFE00,
// jadi logo ada di RAM+0x3FFEC0. Dari situ awal RAM 4 MiB bisa dihitung persis.
static bool detectByHeader(Region* out, std::string* note) {
    static const uint8_t LOGO[16] = {0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21,
                                     0x3D, 0x84, 0x82, 0x0A, 0x84, 0xE4, 0x09, 0xAD};
    const uint64_t RAM = 0x400000, HDR = 0x3FFE00, LOGOFF = 0xC0, CH = 1 << 20;
    auto rs = readMapsSafe(0x400000, 1ull << 30);
    std::vector<uint8_t>& buf = ms::chunkBuf();  // dikecualikan dari daftar region
    uint64_t scanned = 0, budget = 2ull << 30;
    size_t unreadable = 0;
    for (auto& r : rs) {
        if (scanned >= budget) break;
        scanned += r.size;
        for (uint64_t pos = 0; pos < r.size; pos += CH) {
            size_t n = (size_t)std::min<uint64_t>(CH + 15, r.size - pos);
            if (!rdMem(r.start + pos, buf.data(), n)) { unreadable++; break; }
            const uint8_t* p = buf.data();
            const uint8_t* end = buf.data() + n;
            while (p + 16 <= end) {
                const uint8_t* q = (const uint8_t*)memchr(p, LOGO[0], (size_t)(end - p - 15));
                if (!q) break;
                if (memcmp(q, LOGO, 16) == 0) {
                    uint64_t hit = r.start + pos + (uint64_t)(q - buf.data());
                    if (hit >= r.start + LOGOFF + HDR) {
                        uint64_t base = hit - LOGOFF - HDR;
                        if (base + RAM <= r.start + r.size) {
                            uint8_t h[16];  // judul 12 byte + kode game 4 byte
                            if (rdMem(base + HDR, h, 16)) {
                                bool ok = true;
                                for (int i = 0; i < 12; i++) if (h[i] != 0 && (h[i] < 0x20 || h[i] > 0x7E)) ok = false;
                                for (int i = 12; i < 16; i++) if (!((h[i] >= '0' && h[i] <= '9') || (h[i] >= 'A' && h[i] <= 'Z'))) ok = false;
                                if (ok) {
                                    *out = {base, RAM, ""};
                                    char tmp[160];
                                    snprintf(tmp, sizeof tmp, "RAM NDS terdeteksi dari header ROM (%.4s) di %llx",
                                             (const char*)h + 12, (unsigned long long)base);
                                    *note = tmp;
                                    return true;
                                }
                            }
                        }
                    }
                }
                p = q + 1;
            }
        }
    }
    char tmp[140];
    snprintf(tmp, sizeof tmp, "header ROM tidak ditemukan (%zu region diperiksa, %zu tak terbaca)", rs.size(), unreadable);
    *note = tmp;
    return false;
}

// Cadangan: kandidat 4 MiB yang terbaca dan paling banyak berisi data (hanya tebakan).
static bool detectByHeuristic(Region* out, std::string* note) {
    auto rs = readMapsSafe(0x400000, 0x400000);
    std::vector<uint8_t>& buf = ms::chunkBuf();
    size_t bestScore = 0;
    bool found = false;
    for (auto& r : rs) {
        if (!rdMem(r.start, buf.data(), r.size)) continue;
        size_t sc = nonzeroWords(buf.data(), r.size);
        if (!found || sc > bestScore) { *out = r; bestScore = sc; found = true; }
    }
    if (found) {
        char tmp[120];
        snprintf(tmp, sizeof tmp, "; TEBAKAN: %zu kandidat 4MiB, dipilih %llx", rs.size(), (unsigned long long)out->start);
        *note += tmp;
        return true;
    }
    *note += "; tak ada kandidat 4MiB yang bisa dibaca";
    return false;
}

static void commitSpace(const std::vector<ms::Seg>& space, ms::Seg ram) {
    std::lock_guard<std::mutex> l(g_spMu);
    g_space = space;
    g_ram = ram;
    for (const auto& s : space) {
        bool have = false;
        for (const auto& w : g_writable) if (w.start == s.start && w.size == s.size) { have = true; break; }
        if (!have && g_writable.size() < 8192) g_writable.push_back(s);
    }
}

static std::string spaceSummary(const std::vector<ms::Seg>& space) {
    uint64_t total = 0;
    for (auto& s : space) total += s.size;
    char tmp[80];
    snprintf(tmp, sizeof tmp, " | %zu segmen, %llu MiB", space.size(), (unsigned long long)(total >> 20));
    return tmp;
}

// mode: 0 otomatis, 1 RAM NDS saja, 2 semua memori
static bool setSpace(int mode) {
    std::vector<ms::Seg> space;
    ms::Seg ram = {0, 0};
    std::string note;
    Region r;
    bool ok = true;
    if (mode == 2) {
        std::string n2;
        if (detectByHeader(&r, &n2)) { ram = {r.start, r.size}; note = n2; }
        else note = "RAM NDS tidak terdeteksi (alamat NDS & cheat DraStic nonaktif)";
        space = allSegs();
        note = "Semua memori; " + note;
    } else if (detectByHeader(&r, &note)) {
        ram = {r.start, r.size};
        space.push_back(ram);
    } else if (mode == 1) {
        if (detectByHeuristic(&r, &note)) { ram = {r.start, r.size}; space.push_back(ram); }
        else ok = false;
    } else {
        space = allSegs();
        note += "; beralih ke pencarian semua memori";
    }
    if (space.empty()) { ok = false; note += "; tak ada memori yang bisa dipindai"; }
    setDiag(note);
    setInfo(note + spaceSummary(space));
    if (ok) commitSpace(space, ram);
    return ok;
}

// ---------------------------------------------------------------- freeze
static void freezeLoop() {
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(g_frzMu);
            for (auto& kv : g_frozen) wrMem(kv.first, kv.second.data(), kv.second.size());
        }
        struct timespec ts = {0, 16 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
}
static void startFreezer() { std::call_once(g_frzOnce, [] { std::thread(freezeLoop).detach(); }); }

// ---------------------------------------------------------------- pindai (dipakai JNI & tes)
// Mengembalikan jumlah hasil, atau -1/-2 jika gagal (pesan di getDiag()).
static int doScan(bool first, int type, bool unknown, const ms::Query& q) {
    if (type < 0 || type > ms::T_AUTO_FLT) { setDiag("tipe data tidak valid"); return -1; }
    if (!first && !g_scan.started()) { setDiag("mulai dengan pencarian baru dulu"); return -1; }
    if (first) {
        int mode;
        { std::lock_guard<std::mutex> l(g_spMu); mode = g_mode; }
        g_scan.reset();  // bebaskan snapshot lama (berisi salinan memori) sebelum mendeteksi ulang
        if (mode != 3 && !setSpace(mode)) return -1;
    }
    std::vector<ms::Seg> segs;
    { std::lock_guard<std::mutex> l(g_spMu); segs = g_space; }
    ms::ReadFn rd = [](uint64_t a, void* o, size_t n) { return rdMem(a, o, n); };
    if (first) g_scan.first(segs, rd, type, unknown, q);
    else g_scan.next(rd, q);
    switch (g_scan.status()) {
        case ms::Scanner::AUTO_FUZZY: setDiag("Tipe Auto tidak bisa untuk nilai tak diketahui; pilih tipe tertentu"); return -2;
        case ms::Scanner::FUZZY_TOO_BIG:
            setDiag("Ruang pencarian terlalu besar untuk nilai tak diketahui (>192 MiB). Pilih Region > RAM NDS saja");
            return -2;
        case ms::Scanner::TRUNCATED: setDiag("Terlalu banyak hasil, dipotong di 2 juta. Persempit pencarian"); break;
        default: break;
    }
    return (int)g_scan.count();
}

#ifndef MEMSEARCH_NO_JNI

extern "C" {

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeListRegions(JNIEnv* env, jclass) {
    std::string s;
    char tmp[96];
    for (auto& r : readMapsSafe(0x400000, 1ull << 30)) {
        snprintf(tmp, sizeof tmp, "%llx %llx ", (unsigned long long)r.start, (unsigned long long)r.size);
        s += tmp + (r.name.empty() ? std::string("(anon)") : r.name) + "\n";
    }
    return env->NewStringUTF(s.c_str());
}

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSetMode(JNIEnv*, jclass, jint mode) {
    std::lock_guard<std::mutex> l(g_spMu);
    g_mode = (mode < 0 || mode > 2) ? 0 : mode;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSelectRegion(JNIEnv*, jclass, jlong start, jlong size) {
    std::vector<ms::Seg> space;
    space.push_back({(uint64_t)start, (uint64_t)size});
    commitSpace(space, {(uint64_t)start, std::min<uint64_t>((uint64_t)size, 0x400000)});
    { std::lock_guard<std::mutex> l(g_spMu); g_mode = 3; }
    g_scan.reset();
    char tmp[120];
    snprintf(tmp, sizeof tmp, "region manual %llx (%llu KiB), dianggap awal RAM NDS", (unsigned long long)start,
             (unsigned long long)(size / 1024));
    setDiag(tmp);
    setInfo(std::string(tmp) + spaceSummary(space));
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeScan(JNIEnv*, jclass, jboolean first, jint type, jboolean unknown, jint op,
                                            jlong ai, jdouble af, jlong bi, jdouble bf) {
    ms::Query q;
    q.op = op; q.a.i = ai; q.a.f = af; q.b.i = bi; q.b.f = bf;
    return doScan(first == JNI_TRUE, type, unknown == JNI_TRUE, q);
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeCount(JNIEnv*, jclass) { return (jint)g_scan.count(); }

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeType(JNIEnv*, jclass) { return g_scan.started() ? g_scan.type() : -1; }

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeIsFuzzy(JNIEnv*, jclass) { return g_scan.fuzzy() ? JNI_TRUE : JNI_FALSE; }

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeReset(JNIEnv*, jclass) { g_scan.reset(); }

// Tiga long per hasil: [alamat, nilaiMentah, tipe, ...]
JNIEXPORT jlongArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeResults(JNIEnv* env, jclass, jint start, jint max) {
    const auto& h = g_scan.hits();
    size_t s = start < 0 ? 0 : (size_t)start, n = 0;
    if (!g_scan.fuzzy() && s < h.size()) n = std::min<size_t>(max < 0 ? 0 : (size_t)max, h.size() - s);
    std::vector<jlong> tmp(n * 3);
    for (size_t i = 0; i < n; i++) {
        tmp[i * 3] = (jlong)ms::hitAddr(h[s + i]);
        tmp[i * 3 + 1] = (jlong)h[s + i].prev;
        tmp[i * 3 + 2] = (jlong)ms::hitType(h[s + i]);
    }
    jlongArray arr = env->NewLongArray((jsize)(n * 3));
    if (n) env->SetLongArrayRegion(arr, 0, (jsize)(n * 3), tmp.data());
    return arr;
}

JNIEXPORT jbyteArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeRead(JNIEnv* env, jclass, jlong addr, jint len) {
    if (len <= 0 || len > 4096) return nullptr;
    std::vector<uint8_t> buf((size_t)len);
    if (!rdMem((uint64_t)addr, buf.data(), buf.size())) return nullptr;
    jbyteArray arr = env->NewByteArray(len);
    env->SetByteArrayRegion(arr, 0, len, (const jbyte*)buf.data());
    return arr;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeWrite(JNIEnv* env, jclass, jlong addr, jbyteArray data) {
    jsize len = env->GetArrayLength(data);
    if (len <= 0 || len > 4096) return JNI_FALSE;
    std::vector<uint8_t> buf((size_t)len);
    env->GetByteArrayRegion(data, 0, len, (jbyte*)buf.data());
    if (!inWritable((uint64_t)addr, buf.size())) { setDiag("alamat di luar ruang pencarian, tulis ditolak"); return JNI_FALSE; }
    return wrMem((uint64_t)addr, buf.data(), buf.size()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFreeze(JNIEnv* env, jclass, jlong addr, jbyteArray data, jboolean on) {
    if (on && data) {
        jsize len = env->GetArrayLength(data);
        std::vector<uint8_t> buf((size_t)len);
        env->GetByteArrayRegion(data, 0, len, (jbyte*)buf.data());
        if (!inWritable((uint64_t)addr, buf.size())) return;
        std::lock_guard<std::mutex> lk(g_frzMu);
        g_frozen[(uint64_t)addr] = buf;
        startFreezer();
    } else {
        std::lock_guard<std::mutex> lk(g_frzMu);
        g_frozen.erase((uint64_t)addr);
    }
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeIsFrozen(JNIEnv*, jclass, jlong addr) {
    std::lock_guard<std::mutex> lk(g_frzMu);
    return g_frozen.count((uint64_t)addr) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFreezeClear(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_frzMu);
    g_frozen.clear();
}

// alamat proses -> alamat NDS (0x02xxxxxx) atau -1 jika bukan di RAM NDS yang terdeteksi
JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeToNds(JNIEnv*, jclass, jlong addr) {
    std::lock_guard<std::mutex> l(g_spMu);
    if (!g_ram.start || (uint64_t)addr < g_ram.start || (uint64_t)addr >= g_ram.start + g_ram.size) return -1;
    return (jint)(0x02000000u + (uint32_t)((uint64_t)addr - g_ram.start));
}

JNIEXPORT jlong JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFromNds(JNIEnv*, jclass, jint nds) {
    std::lock_guard<std::mutex> l(g_spMu);
    uint32_t off = (uint32_t)nds - 0x02000000u;
    if (!g_ram.start || off >= g_ram.size) return 0;
    return (jlong)(g_ram.start + off);
}

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeLastError(JNIEnv* env, jclass) { return env->NewStringUTF(getDiag().c_str()); }

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSpaceInfo(JNIEnv* env, jclass) {
    std::string s = getInfo();
    if (s.empty()) s = "Ruang pencarian: belum ditentukan (dideteksi saat Cari baru)";
    return env->NewStringUTF(s.c_str());
}

}  // extern "C"
#endif
