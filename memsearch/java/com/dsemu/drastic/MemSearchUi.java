package com.dsemu.drastic;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.Typeface;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.util.Locale;

/** Tombol "MEM" melayang + dialog pencarian memori. Dipasang dari DraSticEmuActivity.onResume(). */
public final class MemSearchUi {
    private static final int BTN_ID = 0x6d730001;
    private static final int MAX_SHOW = 40;
    private static boolean manualRegion = false;

    private MemSearchUi() {}

    private static int dp(Activity a, int v) {
        return (int) (v * a.getResources().getDisplayMetrics().density + 0.5f);
    }

    /** Aman dipanggil berulang (idempotent). */
    public static void install(final Activity a) {
        try {
            if (!MemSearch.isAvailable()) return;
            if (a.findViewById(BTN_ID) != null) return;
            Button b = new Button(a);
            b.setId(BTN_ID);
            b.setText("MEM");
            b.setTextSize(11);
            b.setTextColor(Color.WHITE);
            b.setBackgroundColor(0x88000000);
            b.setAlpha(0.45f);
            b.setPadding(dp(a, 6), 0, dp(a, 6), 0);
            b.setOnClickListener(new View.OnClickListener() {
                public void onClick(View v) { open(a); }
            });
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(dp(a, 44), dp(a, 32),
                    Gravity.TOP | Gravity.RIGHT);
            lp.setMargins(0, dp(a, 36), dp(a, 4), 0);
            a.addContentView(b, lp);
        } catch (Throwable ignored) { }
    }

    private static void pause(int p) {
        try { DraSticJNI.pauseSystem(p); } catch (Throwable ignored) { }
    }

    private static void open(final Activity a) {
        pause(1);

        final LinearLayout root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(a, 12), dp(a, 8), dp(a, 12), dp(a, 8));

        final TextView status = new TextView(a);
        root.addView(status);

        LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        final EditText value = new EditText(a);
        value.setHint("Nilai");
        value.setSingleLine(true);
        value.setInputType(InputType.TYPE_CLASS_TEXT);
        row.addView(value, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        final Spinner width = new Spinner(a);
        width.setAdapter(new ArrayAdapter<String>(a, android.R.layout.simple_spinner_dropdown_item,
                new String[] { "8-bit", "16-bit", "32-bit" }));
        width.setSelection(2);
        row.addView(width);
        root.addView(row);

        final CheckBox hex = new CheckBox(a);
        hex.setText("Nilai heksadesimal");
        root.addView(hex);

        final LinearLayout results = new LinearLayout(a);
        results.setOrientation(LinearLayout.VERTICAL);

        final Runnable[] refreshRef = new Runnable[1];
        final Runnable refresh = new Runnable() {
            public void run() {
                int n = MemSearch.nativeCount();
                int w = MemSearch.nativeWidth();
                String head = n <= 0 ? "Belum ada hasil. Mulai dengan Scan baru."
                        : "Hasil: " + n + (n > MAX_SHOW ? " (persempit hingga ≤ " + MAX_SHOW + " untuk melihat daftar)" : "");
                status.setText(head + "\n" + MemSearch.nativeRegionInfo() + "\n" + MemSearch.nativeLastError());
                results.removeAllViews();
                if (n > 0 && n <= MAX_SHOW) {
                    int[] r = MemSearch.nativeResults(MAX_SHOW);
                    for (int i = 0; i + 1 < r.length; i += 2) {
                        final int addr = r[i], val = r[i + 1];
                        int mask = w == 1 ? 0xFF : w == 2 ? 0xFFFF : -1;
                        TextView t = new TextView(a);
                        t.setTypeface(Typeface.MONOSPACE);
                        t.setPadding(0, dp(a, 8), 0, dp(a, 8));
                        t.setText(String.format(Locale.US, "%08X  =  %d  (0x%X)", addr, val & mask, val & mask));
                        t.setOnClickListener(new View.OnClickListener() {
                            public void onClick(View v) { addDialog(a, addr, val, refreshRef[0]); }
                        });
                        results.addView(t);
                    }
                }
            }
        };
        refreshRef[0] = refresh;

        // --- tombol-tombol ---
        class Act {
            int bits() { int s = width.getSelectedItemPosition(); return s == 0 ? 1 : s == 1 ? 2 : 4; }
            Integer val() {
                try {
                    String s = value.getText().toString().trim();
                    long v = hex.isChecked() ? Long.parseLong(s, 16) : Long.parseLong(s);
                    int w = bits();
                    int mask = w == 1 ? 0xFF : w == 2 ? 0xFFFF : -1;
                    return Integer.valueOf(((int) v) & mask);
                } catch (Exception e) {
                    Toast.makeText(a, "Isi nilai yang valid dulu", Toast.LENGTH_SHORT).show();
                    return null;
                }
            }
            void first(boolean unknown) {
                Integer v = unknown ? Integer.valueOf(0) : val();
                if (v == null) return;
                if (!manualRegion && !MemSearch.nativeAutoSelect()) {
                    Toast.makeText(a, "Region RAM tidak ditemukan: " + MemSearch.nativeLastError(),
                            Toast.LENGTH_LONG).show();
                    refresh.run();
                    return;
                }
                int n = MemSearch.nativeFirstScan(bits(), unknown, MemSearch.EQ, v.intValue());
                if (n < 0) Toast.makeText(a, "Gagal membaca memori: " + MemSearch.nativeLastError(),
                        Toast.LENGTH_LONG).show();
                refresh.run();
            }
            void next(int cmp, boolean needValue) {
                int v = 0;
                if (needValue) { Integer x = val(); if (x == null) return; v = x.intValue(); }
                int n = MemSearch.nativeNextScan(cmp, v);
                if (n < 0) Toast.makeText(a, "Scan gagal: " + MemSearch.nativeLastError(),
                        Toast.LENGTH_LONG).show();
                refresh.run();
            }
        }
        final Act act = new Act();

        addButtons(a, root,
                btn(a, "Scan baru (=)", new View.OnClickListener() { public void onClick(View v) { act.first(false); } }),
                btn(a, "Nilai tak diketahui", new View.OnClickListener() { public void onClick(View v) { act.first(true); } }));
        addButtons(a, root,
                btn(a, "=", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.EQ, true); } }),
                btn(a, "≠", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.NE, true); } }),
                btn(a, ">", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.GT, true); } }),
                btn(a, "<", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.LT, true); } }));
        addButtons(a, root,
                btn(a, "Berubah", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.CHANGED, false); } }),
                btn(a, "Tetap", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.UNCHANGED, false); } }),
                btn(a, "Naik", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.INCREASED, false); } }),
                btn(a, "Turun", new View.OnClickListener() { public void onClick(View v) { act.next(MemSearch.DECREASED, false); } }));
        addButtons(a, root,
                btn(a, "Reset", new View.OnClickListener() { public void onClick(View v) { MemSearch.nativeReset(); refresh.run(); } }),
                btn(a, "Region…", new View.OnClickListener() { public void onClick(View v) { regionDialog(a, refresh); } }));

        root.addView(results);
        refresh.run();

        ScrollView sv = new ScrollView(a);
        sv.addView(root);

        AlertDialog d = new AlertDialog.Builder(a)
                .setTitle("Pencarian Memori")
                .setView(sv)
                .setNegativeButton("Tutup", null)
                .create();
        d.setOnDismissListener(new DialogInterface.OnDismissListener() {
            public void onDismiss(DialogInterface x) { pause(0); }
        });
        d.show();
    }

    private static Button btn(Activity a, String text, View.OnClickListener l) {
        Button b = new Button(a);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private static void addButtons(Activity a, LinearLayout root, Button... bs) {
        LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (Button b : bs) {
            row.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        root.addView(row);
    }

    private static void regionDialog(final Activity a, final Runnable refresh) {
        String raw = MemSearch.nativeListRegions();
        final java.util.ArrayList<long[]> regs = new java.util.ArrayList<long[]>();
        final java.util.ArrayList<String> labels = new java.util.ArrayList<String>();
        labels.add("Otomatis (tebak region 4 MiB)");
        regs.add(null);
        for (String line : raw.split("\n")) {
            line = line.trim();
            if (line.length() == 0) continue;
            String[] p = line.split(" ");
            try {
                long s = Long.parseLong(p[0], 16), z = Long.parseLong(p[1], 16);
                regs.add(new long[] { s, z });
                labels.add(String.format(Locale.US, "%X  (%d KiB)", s, z / 1024));
            } catch (Exception ignored) { }
        }
        new AlertDialog.Builder(a)
                .setTitle("Pilih region RAM NDS")
                .setItems(labels.toArray(new String[0]), new DialogInterface.OnClickListener() {
                    public void onClick(DialogInterface dlg, int which) {
                        if (which == 0) { manualRegion = false; }
                        else {
                            long[] r = regs.get(which);
                            MemSearch.nativeSelectRegion(r[0], r[1], 0x02000000L);
                            manualRegion = true;
                        }
                        refresh.run();
                    }
                })
                .setNegativeButton("Batal", null)
                .show();
    }

    private static void addDialog(final Activity a, final int addr, final int val, final Runnable refresh) {
        final int w = MemSearch.nativeWidth();
        int mask = w == 1 ? 0xFF : w == 2 ? 0xFFFF : -1;
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setPadding(dp(a, 16), dp(a, 8), dp(a, 16), 0);
        final EditText name = new EditText(a);
        name.setSingleLine(true);
        name.setText(String.format(Locale.US, "Mem %08X", addr));
        l.addView(name);
        final EditText v = new EditText(a);
        v.setSingleLine(true);
        v.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_FLAG_SIGNED);
        v.setText(String.valueOf(val & mask));
        l.addView(v);
        new AlertDialog.Builder(a)
                .setTitle(String.format(Locale.US, "Jadikan cheat (%08X)", addr))
                .setMessage("Nilai yang akan dikunci:")
                .setView(l)
                .setPositiveButton("Tambah", new DialogInterface.OnClickListener() {
                    public void onClick(DialogInterface dlg, int which) {
                        try {
                            int nv = (int) Long.parseLong(v.getText().toString().trim());
                            int rc = MemSearch.addAsCheat(a, name.getText().toString(), addr, nv, w);
                            Toast.makeText(a, rc == 0 ? "Cheat ditambahkan (aktif)"
                                    : "Gagal menambah cheat (kode " + rc + ")", Toast.LENGTH_LONG).show();
                        } catch (Exception e) {
                            Toast.makeText(a, "Nilai tidak valid", Toast.LENGTH_SHORT).show();
                        }
                    }
                })
                .setNegativeButton("Batal", null)
                .show();
    }
}
