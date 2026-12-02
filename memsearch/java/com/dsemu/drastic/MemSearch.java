package com.dsemu.drastic;

import android.content.Context;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Locale;

/** Pencarian memori (seperti GameGuardian) untuk proses DraStic. */
public final class MemSearch {
    public static final int T_I8 = 0, T_I16 = 1, T_I32 = 2, T_I64 = 3, T_F32 = 4, T_F64 = 5,
            T_AUTO_INT = 6, T_AUTO_FLT = 7;
    public static final String[] TYPE_NAMES = {
            "Byte (8-bit)", "Word (16-bit)", "Dword (32-bit)", "Qword (64-bit)", "Float", "Double",
            "Auto (Byte+Word+Dword)" };
    public static final String[] TYPE_SHORT = { "i8", "i16", "i32", "i64", "f32", "f64", "auto", "auto" };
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
    public static int width(int type) { return (type >= 0 && type <= 5) ? WIDTH[type] : 4; }
    public static boolean isFloat(int type) { return type == T_F32 || type == T_F64 || type == T_AUTO_FLT; }

    // ---- native ----
    public static native String nativeListRegions();
    public static native void nativeSetMode(int mode);
    public static native boolean nativeSelectRegion(long start, long size);
    public static native int nativeScan(boolean first, int type, boolean unknown, int op,
                                        long ai, double af, long bi, double bf);
    public static native int nativeCount();
    public static native int nativeType();
    public static native boolean nativeIsFuzzy();
    public static native void nativeReset();
    /** Tiga long per hasil: alamat, nilai mentah, tipe. */
    public static native long[] nativeResults(int start, int max);
    public static native byte[] nativeRead(long addr, int len);
    public static native boolean nativeWrite(long addr, byte[] data);
    public static native void nativeFreeze(long addr, byte[] data, boolean on);
    public static native boolean nativeIsFrozen(long addr);
    public static native void nativeFreezeClear();
    public static native int nativeToNds(long addr);
    public static native long nativeFromNds(int nds);
    public static native String nativeLastError();
    public static native String nativeSpaceInfo();

    // ---- pembantu ----
    /** Alamat NDS (02xxxxxx) bila di RAM NDS yang terdeteksi, selain itu alamat proses "p:...". */
    public static String addrText(long addr) {
        int nds = nativeToNds(addr);
        if (nds >= 0) return String.format(Locale.US, "%08X", nds);
        return String.format(Locale.US, "p:%X", addr);
    }

    public static byte[] encode(int type, long i, double f) {
        ByteBuffer b = ByteBuffer.allocate(width(type)).order(ByteOrder.LITTLE_ENDIAN);
        switch (type) {
            case T_I8: b.put((byte) i); break;
            case T_I16: b.putShort((short) i); break;
            case T_I64: b.putLong(i); break;
            case T_F32: b.putFloat((float) f); break;
            case T_F64: b.putDouble(f); break;
            default: b.putInt((int) i); break;
        }
        return b.array();
    }

    public static byte[] rawToBytes(int type, long raw) {
        ByteBuffer b = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);
        b.putLong(raw);
        byte[] out = new byte[width(type)];
        System.arraycopy(b.array(), 0, out, 0, out.length);
        return out;
    }

    public static String format(int type, byte[] d) {
        if (d == null || d.length < width(type)) return "?";
        ByteBuffer b = ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN);
        switch (type) {
            case T_I8: return String.valueOf(b.get());
            case T_I16: return String.valueOf(b.getShort());
            case T_I64: return String.valueOf(b.getLong());
            case T_F32: return String.valueOf(b.getFloat());
            case T_F64: return String.valueOf(b.getDouble());
            default: return String.valueOf(b.getInt());
        }
    }

    /**
     * Tambah cheat Action Replay (tulis 8/16/32 bit; 64 bit jadi dua kode 32 bit) di alamat NDS.
     * Mengikuti CheatEditor bawaan DraStic: addCustomCheat(nama, kode, jumlahWord, aktif) -> 0 = berhasil.
     */
    public static int addAsCheat(Context ctx, String name, int ndsAddr, byte[] data) {
        int n = data.length;
        int words = (n == 8) ? 2 : 1;
        int[] code = new int[words * 2];
        ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        for (int w = 0; w < words; w++) {
            int a = (ndsAddr + w * 4) & 0x0FFFFFFF;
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
