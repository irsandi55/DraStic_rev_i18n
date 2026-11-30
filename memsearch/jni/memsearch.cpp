// JNI: membaca/menulis RAM utama NDS yang di-emulasi DraStic dari dalam proses sendiri.
// DraStic tidak mengekspos peek/poke. Region RAM dicari lewat /proc/self/maps, dikenali dari
// header ROM yang disalin ke 0x027FFE00 (logo Nintendo di +0xC0). Akses memori lewat
// /proc/self/mem; jika gagal, langsung ke ruang alamat sendiri (setelah mincore).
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
static std::atomic<uint64_t> g_start{0}, g_size{0};
static uint32_t g_ndsBase = 0x02000000;  // alamat NDS untuk offset 0 di region
static std::string g_diag;               // pesan diagnosa terakhir (untuk UI)

static std::mutex g_frzMu;
static std::map<uint32_t, std::vector<uint8_t>> g_frozen;  // alamat NDS -> byte yang dikunci
static std::once_flag g_frzOnce;

struct Region { uint64_t start, size; };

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

// alamat NDS -> alamat proses (hanya di dalam region terpilih)
static bool ndsToProc(uint32_t nds, size_t len, uint64_t* out) {
    uint64_t s = g_start, z = g_size;
    if (!s) return false;
    uint64_t off = (uint64_t)(uint32_t)(nds - g_ndsBase);
    if (off + len > z) return false;
    *out = s + off;
    return true;
}

// ---------------------------------------------------------------- region
static std::vector<Region> listRegions(uint64_t maxSize) {
    std::vector<Region> out;
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return out;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long long a, b;
        char perms[8];
        int n = 0;
        if (sscanf(line, "%llx-%llx %7s %*s %*s %*s %n", &a, &b, perms, &n) < 3) continue;
        std::string path = (n > 0) ? std::string(line + n) : "";
        while (!path.empty() && (path.back() == '\n' || path.back() == ' ')) path.pop_back();
        uint64_t size = b - a;
        bool anon = path.empty() || path.rfind("[anon", 0) == 0;
        if (perms[0] == 'r' && perms[1] == 'w' && perms[2] != 'x' && perms[3] == 'p' && anon &&
            size >= 0x400000 && size <= maxSize)
            out.push_back({a, size});
    }
    fclose(f);
    return out;
}

static size_t nonzeroWords(const std::vector<uint8_t>& b) {
    size_t c = 0, n = b.size() / 4;
    for (size_t i = 0; i < n; i++) {
        uint32_t v;
        memcpy(&v, &b[i * 4], 4);
        if (v) c++;
    }
    return c;
}

// Logo Nintendo (16 byte pertama) ada di header ROM +0xC0. Emulator menyalin header ke
// 0x027FFE00, jadi logo ada di RAM+0x3FFEC0. Dari situ awal RAM 4 MiB bisa dihitung persis.
static bool detectByHeader(Region* out, std::string* note) {
    static const uint8_t LOGO[16] = {0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21,
                                     0x3D, 0x84, 0x82, 0x0A, 0x84, 0xE4, 0x09, 0xAD};
    const uint64_t RAM = 0x400000, HDR = 0x3FFE00, LOGOFF = 0xC0, CH = 1 << 20;
    auto rs = listRegions(0x20000000);
    std::vector<uint8_t> buf(CH + 16);
    uint64_t scanned = 0, budget = 1ull << 30;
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
                                    *out = {base, RAM};
                                    char tmp[160];
                                    snprintf(tmp, sizeof tmp, "RAM terdeteksi dari header ROM (%.4s) di %llx",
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
    char tmp[120];
    snprintf(tmp, sizeof tmp, "header ROM tidak ditemukan (%zu region, %zu tak terbaca)", rs.size(), unreadable);
    *note = tmp;
    return false;
}

// Cadangan: kandidat 4 MiB yang terbaca dan paling banyak berisi data.
static bool detectByHeuristic(Region* out, std::string* note) {
    auto rs = listRegions(0x10000000);
    std::vector<Region> exact, other;
    for (auto& r : rs) (r.size == 0x400000 ? exact : other).push_back(r);
    std::sort(other.begin(), other.end(), [](const Region& a, const Region& b) { return a.size < b.size; });
    std::vector<uint8_t> buf(0);
    size_t bestScore = 0;
    bool found = false;
    for (auto& r : exact) {
        buf.resize(r.size);
        if (!rdMem(r.start, buf.data(), r.size)) continue;
        size_t sc = nonzeroWords(buf);
        if (!found || sc > bestScore) { *out = r; bestScore = sc; found = true; }
    }
    char tmp[200];
    if (found) {
        snprintf(tmp, sizeof tmp, "TEBAKAN: %zu kandidat 4MiB, dipilih %llx", exact.size(), (unsigned long long)out->start);
        *note += std::string("; ") + tmp;
        return true;
    }
    int tries = 0;
    for (auto& r : other) {
        if (++tries > 8) break;
        buf.resize(r.size);
        if (rdMem(r.start, buf.data(), r.size)) {
            *out = r;
            snprintf(tmp, sizeof tmp, "TEBAKAN: pakai region %llx (%llu KiB)", (unsigned long long)r.start,
                     (unsigned long long)(r.size / 1024));
            *note += std::string("; ") + tmp;
            return true;
        }
    }
    *note += "; tak ada region yang bisa dibaca";
    return false;
}

static bool autoSelect() {
    Region r = {0, 0};
    std::string note;
    bool ok = detectByHeader(&r, &note) || detectByHeuristic(&r, &note);
    g_diag = note;
    if (!ok) return false;
    g_start = r.start; g_size = r.size; g_ndsBase = 0x02000000;
    g_scan.reset();
    return true;
}

static bool snapshot(std::vector<uint8_t>& buf) {
    uint64_t s = g_start, z = g_size;
    if (!s || !z) { g_diag = "region belum dipilih"; return false; }
    buf.resize(z);
    int err = 0;
    if (rdMem(s, buf.data(), z, &err)) return true;
    char tmp[120];
    snprintf(tmp, sizeof tmp, "gagal baca region %llx (errno=%d)", (unsigned long long)s, err);
    g_diag = tmp;
    return false;
}

// ---------------------------------------------------------------- freeze
static void freezeLoop() {
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(g_frzMu);
            for (auto& kv : g_frozen) {
                uint64_t p;
                if (ndsToProc(kv.first, kv.second.size(), &p)) wrMem(p, kv.second.data(), kv.second.size());
            }
        }
        struct timespec ts = {0, 16 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
}

static void startFreezer() { std::call_once(g_frzOnce, [] { std::thread(freezeLoop).detach(); }); }

#ifndef MEMSEARCH_NO_JNI
extern "C" {

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeListRegions(JNIEnv* env, jclass) {
    std::string s;
    char tmp[96];
    for (auto& r : listRegions(0x20000000)) {
        snprintf(tmp, sizeof tmp, "%llx %llx\n", (unsigned long long)r.start, (unsigned long long)r.size);
        s += tmp;
    }
    return env->NewStringUTF(s.c_str());
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeAutoSelect(JNIEnv*, jclass) { return autoSelect() ? JNI_TRUE : JNI_FALSE; }

// Pakai region sekarang jika masih terpetakan, kalau tidak deteksi ulang.
JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeEnsureRegion(JNIEnv*, jclass) {
    uint64_t s = g_start, z = g_size;
    if (s && z && mappedRange(s, (size_t)z)) return JNI_TRUE;
    return autoSelect() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSelectRegion(JNIEnv*, jclass, jlong start, jlong size, jlong ndsBase) {
    g_start = (uint64_t)start; g_size = (uint64_t)size; g_ndsBase = (uint32_t)ndsBase;
    g_scan.reset();
    g_diag = "region dipilih manual";
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeScan(JNIEnv*, jclass, jboolean first, jint type, jboolean unknown, jint op,
                                            jlong ai, jdouble af, jlong bi, jdouble bf) {
    if (type < 0 || type > ms::T_F64) { g_diag = "tipe data tidak valid"; return -1; }
    if (!first && !g_scan.started()) { g_diag = "mulai dengan pencarian baru dulu"; return -1; }
    ms::Query q;
    q.op = op; q.a.i = ai; q.a.f = af; q.b.i = bi; q.b.f = bf;
    std::vector<uint8_t> buf;
    if (!snapshot(buf)) return -1;
    if (first) g_scan.first(buf.data(), buf.size(), type, unknown == JNI_TRUE, q);
    else g_scan.next(buf.data(), buf.size(), q);
    return (jint)g_scan.count();
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeCount(JNIEnv*, jclass) { return (jint)g_scan.count(); }

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeType(JNIEnv*, jclass) { return g_scan.started() ? g_scan.type() : -1; }

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeIsFuzzy(JNIEnv*, jclass) { return g_scan.fuzzy() ? JNI_TRUE : JNI_FALSE; }

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeReset(JNIEnv*, jclass) { g_scan.reset(); }

// [alamatNDS0, nilaiMentah0, alamatNDS1, nilaiMentah1, ...]
JNIEXPORT jlongArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeResults(JNIEnv* env, jclass, jint start, jint max) {
    const auto& h = g_scan.hits();
    size_t s = start < 0 ? 0 : (size_t)start, n = 0;
    if (!g_scan.fuzzy() && s < h.size()) n = std::min<size_t>(max < 0 ? 0 : (size_t)max, h.size() - s);
    std::vector<jlong> tmp(n * 2);
    for (size_t i = 0; i < n; i++) {
        tmp[i * 2] = (jlong)(uint32_t)(g_ndsBase + h[s + i].off);
        tmp[i * 2 + 1] = (jlong)h[s + i].prev;
    }
    jlongArray arr = env->NewLongArray((jsize)(n * 2));
    if (n) env->SetLongArrayRegion(arr, 0, (jsize)(n * 2), tmp.data());
    return arr;
}

JNIEXPORT jbyteArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeRead(JNIEnv* env, jclass, jint addr, jint len) {
    if (len <= 0 || len > 4096) return nullptr;
    uint64_t p;
    if (!ndsToProc((uint32_t)addr, (size_t)len, &p)) return nullptr;
    std::vector<uint8_t> buf((size_t)len);
    if (!rdMem(p, buf.data(), buf.size())) return nullptr;
    jbyteArray arr = env->NewByteArray(len);
    env->SetByteArrayRegion(arr, 0, len, (const jbyte*)buf.data());
    return arr;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeWrite(JNIEnv* env, jclass, jint addr, jbyteArray data) {
    jsize len = env->GetArrayLength(data);
    if (len <= 0 || len > 4096) return JNI_FALSE;
    std::vector<uint8_t> buf((size_t)len);
    env->GetByteArrayRegion(data, 0, len, (jbyte*)buf.data());
    uint64_t p;
    if (!ndsToProc((uint32_t)addr, buf.size(), &p)) return JNI_FALSE;
    return wrMem(p, buf.data(), buf.size()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFreeze(JNIEnv* env, jclass, jint addr, jbyteArray data, jboolean on) {
    std::lock_guard<std::mutex> lk(g_frzMu);
    if (on && data) {
        jsize len = env->GetArrayLength(data);
        std::vector<uint8_t> buf((size_t)len);
        env->GetByteArrayRegion(data, 0, len, (jbyte*)buf.data());
        g_frozen[(uint32_t)addr] = buf;
        startFreezer();
    } else {
        g_frozen.erase((uint32_t)addr);
    }
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeIsFrozen(JNIEnv*, jclass, jint addr) {
    std::lock_guard<std::mutex> lk(g_frzMu);
    return g_frozen.count((uint32_t)addr) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFreezeClear(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_frzMu);
    g_frozen.clear();
}

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeLastError(JNIEnv* env, jclass) { return env->NewStringUTF(g_diag.c_str()); }

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeRegionInfo(JNIEnv* env, jclass) {
    char tmp[96];
    uint64_t s = g_start;
    if (s) snprintf(tmp, sizeof tmp, "Region: %llx (%llu KiB)", (unsigned long long)s, (unsigned long long)(g_size / 1024));
    else snprintf(tmp, sizeof tmp, "Region: belum dipilih");
    return env->NewStringUTF(tmp);
}

}  // extern "C"
#endif
