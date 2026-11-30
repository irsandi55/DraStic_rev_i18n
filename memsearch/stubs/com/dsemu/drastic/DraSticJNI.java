package com.dsemu.drastic;
public class DraSticJNI {
    public static native int addCustomCheat(String name, int[] words, int count, boolean enabled);
    public static native void pauseSystem(int p);
}
