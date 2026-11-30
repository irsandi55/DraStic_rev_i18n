package com.dsemu.drastic;

import android.content.Context;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Pencarian memori (seperti GameGuardian) untuk RAM utama NDS. */
public final class MemSearch {
    public static final int T_I8 = 0, T_I16 = 1, T_I32 = 2, T_I64 = 3, T_F32 = 4, T_F64 = 5;
    public static final String[] TYPE_NAMES = {
            "Byte (8-bit)", "Word (16-bit)", "Dword (32-bit)", "Qword (64-bit)", "Float", "Double" };
    public static final String[] TYPE_SHORT = { "i8", "i16", "i32", "i64", "f32", "f64" };
    private static final int[] WIDTH = { 1, 2, 4, 8, 4, 8 };

    public static final int EQ = 0, NE = 1, GT = 2, LT = 3, RANGE = 4, CHANGED = 5, UNCHANGED = 6,
            INCREASED = 7, DECREASED = 8, INC_BY = 9, DEC_BY = 10;

    private static boolean loaded;
    static {
        try { System.loadLibrary("memsearch"); loaded = true; }
        catch (Throwable e) { loaded = false; }
    }

    private MemSearch() {}

    public static boolean isAvailable() { return loaded; }
    public static int width(int type) { return WIDTH[type]; }
    public static boolean isFloat(int type) { return type >= T_F32; }

    // ---- native ----
    public static native String nativeListRegions();
    public static native boolean nativeAutoSelect();
    public static native boolean nativeEnsureRegion();
    public static native boolean nativeSelectRegion(long start, long size, long ndsBase);
    public static native int nativeScan(boolean first, int type, boolean unknown, int op,
                                        long ai, double af, long bi, double bf);
    public static native int nativeCount();
    public static native int nativeType();
    public static native boolean nativeIsFuzzy();
    public static native void nativeReset();
    public static native long[] nativeResults(int start, int max);
    public static native byte[] nativeRead(int addr, int len);
    public static native boolean nativeWrite(int addr, byte[] data);
    public static native void nativeFreeze(int addr, byte[] data, boolean on);
    public static native boolean nativeIsFrozen(int addr);
    public static native void nativeFreezeClear();
    public static native String nativeLastError();
    public static native String nativeRegionInfo();

    // ---- pembantu ----
    public static byte[] encode(int type, long i, double f) {
        ByteBuffer b = ByteBuffer.allocate(WIDTH[type]).order(ByteOrder.LITTLE_ENDIAN);
        switch (type) {
            case T_I8: b.put((byte) i); break;
            case T_I16: b.putShort((short) i); break;
            case T_I32: b.putInt((int) i); break;
            case T_I64: b.putLong(i); break;
            case T_F32: b.putFloat((float) f); break;
            default: b.putDouble(f); break;
        }
        return b.array();
    }

    public static byte[] rawToBytes(int type, long raw) {
        ByteBuffer b = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);
        b.putLong(raw);
        byte[] out = new byte[WIDTH[type]];
        System.arraycopy(b.array(), 0, out, 0, out.length);
        return out;
    }

    public static String format(int type, byte[] d) {
        if (d == null || d.length < WIDTH[type]) return "?";
        ByteBuffer b = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN);
        switch (type) {
            case T_I8: return String.valueOf(b.get());
            case T_I16: return String.valueOf(b.getShort());
            case T_I32: return String.valueOf(b.getInt());
            case T_I64: return String.valueOf(b.getLong());
            case T_F32: return String.valueOf(b.getFloat());
            default: return String.valueOf(b.getDouble());
        }
    }

    /**
     * Tambah cheat Action Replay (tulis 8/16/32 bit; 64 bit jadi dua kode 32 bit).
     * Mengikuti CheatEditor bawaan DraStic: addCustomCheat(nama, kode, jumlahWord, aktif) -> 0 = berhasil.
     */
    public static int addAsCheat(Context ctx, String name, int addr, byte[] data) {
        int n = data.length;
        int words = (n == 8) ? 2 : 1;
        int[] code = new int[words * 2];
        ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        for (int w = 0; w < words; w++) {
            int a = (addr + w * 4) & 0x0FFFFFFF;
            int type, val;
            if (n == 1) { type = 2; val = b.get(0) & 0xFF; }
            else if (n == 2) { type = 1; val = b.getShort(0) & 0xFFFF; }
            else { type = 0; val = b.getInt(w * 4); }
            code[w * 2] = (type << 28) | a;
            code[w * 2 + 1] = val;
        }
        try { // CheatEditor membuat folder "cheats" dulu sebelum menyimpan
            com.dsemu.drastic.filesystem.b dir = com.dsemu.drastic.filesystem.d.j().u("cheats");
            Context app = ctx.getApplicationContext();
            if (!dir.c(app)) dir.d(app);
        } catch (Throwable ignored) { }
        return DraSticJNI.addCustomCheat(name, code, code.length, true);
    }
}
