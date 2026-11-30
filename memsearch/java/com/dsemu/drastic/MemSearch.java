package com.dsemu.drastic;

import android.content.Context;

/** Pencarian memori (cheat finder) untuk RAM utama NDS. */
public final class MemSearch {
    public static final int EQ = 0, NE = 1, GT = 2, LT = 3,
            CHANGED = 4, UNCHANGED = 5, INCREASED = 6, DECREASED = 7;

    private static boolean loaded;
    static {
        try { System.loadLibrary("memsearch"); loaded = true; }
        catch (Throwable e) { loaded = false; }
    }

    private MemSearch() {}

    public static boolean isAvailable() { return loaded; }

    public static native String nativeListRegions();
    public static native boolean nativeAutoSelect();
    public static native boolean nativeSelectRegion(long start, long size, long ndsBase);
    public static native int nativeFirstScan(int width, boolean unknown, int cmp, int value);
    public static native int nativeNextScan(int cmp, int value);
    public static native int nativeCount();
    public static native void nativeReset();
    public static native int nativeWidth();
    public static native int[] nativeResults(int max);
    public static native int[] nativeToCode(int addr, int value, int width);
    public static native String nativeLastError();
    public static native String nativeRegionInfo();

    /**
     * Tambah cheat Action Replay. Mengikuti CheatEditor bawaan DraStic:
     * addCustomCheat(nama, kode, jumlahWord, aktif) -> 0 = berhasil.
     */
    public static int addAsCheat(Context ctx, String name, int addr, int value, int width) {
        int[] code = nativeToCode(addr, value, width);
        try { // CheatEditor membuat folder "cheats" dulu sebelum menyimpan
            com.dsemu.drastic.filesystem.b dir = com.dsemu.drastic.filesystem.d.j().u("cheats");
            Context app = ctx.getApplicationContext();
            if (!dir.c(app)) dir.d(app);
        } catch (Throwable ignored) { }
        return DraSticJNI.addCustomCheat(name, code, code.length, true);
    }
}
