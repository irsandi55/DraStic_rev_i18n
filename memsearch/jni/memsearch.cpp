// JNI: membaca RAM utama NDS yang di-emulasi DraStic dari dalam proses sendiri.
// DraStic tidak mengekspos peek/poke, jadi kita cari region RAM lewat /proc/self/maps,
// lalu baca lewat /proc/self/mem. Jika gagal, salin langsung dari ruang alamat sendiri
// (setelah mincore memastikan seluruh halaman terpetakan).
#include <jni.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "memsearch_core.h"

static ms::Scanner g_scan;
static uint64_t g_start = 0, g_size = 0;
static uint32_t g_ndsBase = 0x02000000;  // alamat NDS untuk offset 0 di region
static std::string g_diag;               // pesan diagnosa terakhir (untuk ditampilkan di UI)

struct Region { uint64_t start, size; };

static std::vector<Region> listRegions() {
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
        // rw-p, bukan executable (cache dynarec bukan RAM NDS)
        if (perms[0] == 'r' && perms[1] == 'w' && perms[2] != 'x' && perms[3] == 'p' && anon &&
            size >= 0x400000 && size <= 0x10000000)
            out.push_back({a, size});
    }
    fclose(f);
    return out;
}

// Baca [start, start+size) ke buf. Mengembalikan true jika sukses; jika gagal isi *why.
static bool readRegion(uint64_t start, uint64_t size, std::vector<uint8_t>& buf, std::string* why) {
    buf.resize(size);
    int fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    int eOpen = (fd < 0) ? errno : 0;
    size_t done = 0;
    int eRead = 0;
    if (fd >= 0) {
        while (done < size) {
            ssize_t r = pread64(fd, buf.data() + done, size - done, (off64_t)(start + done));
            if (r <= 0) { eRead = (r < 0) ? errno : 0; break; }
            done += (size_t)r;
        }
        close(fd);
    }
    if (done == size) return true;

    long pg = sysconf(_SC_PAGESIZE);
    size_t pages = (size_t)((size + pg - 1) / pg);
    std::vector<unsigned char> vec(pages);
    int mc = mincore((void*)(uintptr_t)start, (size_t)size, vec.data());
    int eMc = (mc != 0) ? errno : 0;
    if (mc == 0) {
        memcpy(buf.data(), (const void*)(uintptr_t)start, (size_t)size);
        return true;
    }
    char tmp[200];
    snprintf(tmp, sizeof tmp, "open errno=%d; pread %zu/%llu errno=%d; mincore errno=%d",
             eOpen, done, (unsigned long long)size, eRead, eMc);
    if (why) *why = tmp;
    return false;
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

static bool snapshot(std::vector<uint8_t>& buf) {
    if (!g_start || !g_size) { g_diag = "region belum dipilih"; return false; }
    std::string why;
    if (readRegion(g_start, g_size, buf, &why)) return true;
    char tmp[64];
    snprintf(tmp, sizeof tmp, "region %llx: ", (unsigned long long)g_start);
    g_diag = std::string(tmp) + why;
    return false;
}

extern "C" {

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeListRegions(JNIEnv* env, jclass) {
    std::string s;
    char tmp[96];
    for (auto& r : listRegions()) {
        snprintf(tmp, sizeof tmp, "%llx %llx\n", (unsigned long long)r.start, (unsigned long long)r.size);
        s += tmp;
    }
    return env->NewStringUTF(s.c_str());
}

// Pilih otomatis: dari kandidat berukuran tepat 4 MiB yang BISA DIBACA, ambil yang paling
// banyak berisi data (word bukan nol). Jika tidak ada, ambil kandidat lain yang bisa dibaca.
// Heuristik: tetap perlu diverifikasi di perangkat.
JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeAutoSelect(JNIEnv*, jclass) {
    auto rs = listRegions();
    std::vector<Region> exact, other;
    for (auto& r : rs) (r.size == 0x400000 ? exact : other).push_back(r);
    std::sort(other.begin(), other.end(), [](const Region& a, const Region& b) { return a.size < b.size; });

    std::vector<uint8_t> buf;
    std::string why, lastWhy;
    Region best = {0, 0};
    size_t bestScore = 0;
    bool found = false;
    for (auto& r : exact) {
        if (!readRegion(r.start, r.size, buf, &why)) { lastWhy = why; continue; }
        size_t sc = nonzeroWords(buf);
        if (!found || sc > bestScore) { best = r; bestScore = sc; found = true; }
    }
    char tmp[256];
    if (found) {
        snprintf(tmp, sizeof tmp, "%zu kandidat 4MiB, dipilih %llx (data=%zu word)",
                 exact.size(), (unsigned long long)best.start, bestScore);
    } else {
        int tries = 0;
        for (auto& r : other) {
            if (++tries > 8) break;
            if (readRegion(r.start, r.size, buf, &why)) { best = r; found = true; break; }
            lastWhy = why;
        }
        if (found)
            snprintf(tmp, sizeof tmp, "tak ada region 4MiB terbaca (%zu kandidat), pakai %llx (%llu KiB)",
                     exact.size(), (unsigned long long)best.start, (unsigned long long)(best.size / 1024));
        else
            snprintf(tmp, sizeof tmp, "tak ada region terbaca. kandidat=%zu+%zu. %s",
                     exact.size(), other.size(), lastWhy.c_str());
    }
    g_diag = tmp;
    if (!found) return JNI_FALSE;
    g_start = best.start; g_size = best.size; g_ndsBase = 0x02000000;
    g_scan.reset();
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSelectRegion(JNIEnv*, jclass, jlong start, jlong size, jlong ndsBase) {
    g_start = (uint64_t)start; g_size = (uint64_t)size; g_ndsBase = (uint32_t)ndsBase;
    g_scan.reset();
    g_diag = "region dipilih manual";
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeFirstScan(JNIEnv*, jclass, jint width, jboolean unknown, jint cmp, jint value) {
    std::vector<uint8_t> buf;
    if (!snapshot(buf)) return -1;
    g_scan.first(buf.data(), buf.size(), width, unknown, (uint32_t)value, cmp);
    return (jint)g_scan.count();
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeNextScan(JNIEnv*, jclass, jint cmp, jint value) {
    if (!g_scan.started()) return -1;
    std::vector<uint8_t> buf;
    if (!snapshot(buf)) return -1;
    g_scan.next(buf.data(), buf.size(), (uint32_t)value, cmp);
    return (jint)g_scan.count();
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeCount(JNIEnv*, jclass) { return (jint)g_scan.count(); }

JNIEXPORT void JNICALL
Java_com_dsemu_drastic_MemSearch_nativeReset(JNIEnv*, jclass) { g_scan.reset(); }

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeLastError(JNIEnv* env, jclass) {
    return env->NewStringUTF(g_diag.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_dsemu_drastic_MemSearch_nativeRegionInfo(JNIEnv* env, jclass) {
    char tmp[96];
    if (g_start)
        snprintf(tmp, sizeof tmp, "Region: %llx (%llu KiB)", (unsigned long long)g_start,
                 (unsigned long long)(g_size / 1024));
    else
        snprintf(tmp, sizeof tmp, "Region: belum dipilih");
    return env->NewStringUTF(tmp);
}

// Hasil: [alamatNDS0, nilai0, alamatNDS1, nilai1, ...] maksimal `max` pasangan.
JNIEXPORT jintArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeResults(JNIEnv* env, jclass, jint max) {
    size_t n = g_scan.count() < (size_t)max ? g_scan.count() : (size_t)max;
    jintArray arr = env->NewIntArray((jsize)(n * 2));
    std::vector<jint> tmp(n * 2);
    for (size_t i = 0; i < n; i++) {
        tmp[i * 2] = (jint)(g_ndsBase + g_scan.hits()[i].off);
        tmp[i * 2 + 1] = (jint)g_scan.hits()[i].prev;
    }
    env->SetIntArrayRegion(arr, 0, (jsize)(n * 2), tmp.data());
    return arr;
}

JNIEXPORT jint JNICALL
Java_com_dsemu_drastic_MemSearch_nativeWidth(JNIEnv*, jclass) { return g_scan.width(); }

// Ubah hasil jadi kode Action Replay (2 word) untuk dikirim ke DraSticJNI.addCustomCheat.
JNIEXPORT jintArray JNICALL
Java_com_dsemu_drastic_MemSearch_nativeToCode(JNIEnv* env, jclass, jint addr, jint value, jint width) {
    uint32_t c[2];
    ms::toActionReplay((uint32_t)addr, (uint32_t)value, width, c);
    jintArray arr = env->NewIntArray(2);
    jint t[2] = {(jint)c[0], (jint)c[1]};
    env->SetIntArrayRegion(arr, 0, 2, t);
    return arr;
}

}  // extern "C"
