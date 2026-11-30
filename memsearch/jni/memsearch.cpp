// JNI: membaca RAM utama NDS yang di-emulasi DraStic dari dalam proses sendiri.
// DraStic tidak mengekspos peek/poke, jadi kita cari region RAM lewat /proc/self/maps
// lalu baca lewat /proc/self/mem (pread -> EIO bila gagal, tidak crash).
#include <jni.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "memsearch_core.h"

static ms::Scanner g_scan;
static uint64_t g_start = 0, g_size = 0;
static uint32_t g_ndsBase = 0x02000000;  // alamat NDS untuk offset 0 di region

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
        if (perms[0] == 'r' && perms[1] == 'w' && perms[3] == 'p' && anon &&
            size >= 0x400000 && size <= 0x10000000)
            out.push_back({a, size});
    }
    fclose(f);
    return out;
}

static bool snapshot(std::vector<uint8_t>& buf) {
    if (!g_start || !g_size) return false;
    int fd = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    buf.resize(g_size);
    size_t done = 0;
    while (done < g_size) {
        ssize_t r = pread64(fd, buf.data() + done, g_size - done, (off64_t)(g_start + done));
        if (r <= 0) break;
        done += r;
    }
    close(fd);
    return done == g_size;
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

// Pilih otomatis: region berukuran tepat 4 MiB dulu, kalau tidak ada ambil yang terkecil >= 4 MiB.
// Heuristik: WAJIB diverifikasi di perangkat (lihat README).
JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeAutoSelect(JNIEnv*, jclass) {
    auto rs = listRegions();
    const Region* best = nullptr;
    for (auto& r : rs) {
        if (r.size == 0x400000) { best = &r; break; }
        if (!best || r.size < best->size) best = &r;
    }
    if (!best) return JNI_FALSE;
    g_start = best->start; g_size = best->size; g_ndsBase = 0x02000000;
    g_scan.reset();
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_com_dsemu_drastic_MemSearch_nativeSelectRegion(JNIEnv*, jclass, jlong start, jlong size, jlong ndsBase) {
    g_start = (uint64_t)start; g_size = (uint64_t)size; g_ndsBase = (uint32_t)ndsBase;
    g_scan.reset();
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
