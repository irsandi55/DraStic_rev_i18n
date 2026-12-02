package com.dsemu.drastic;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import java.math.BigInteger;
import java.util.ArrayList;
import java.util.Locale;

/** Tombol "MEM" melayang + dialog pencarian memori ala GameGuardian. */
public final class MemSearchUi {
    private static final int BTN_ID = 0x6d730001;
    private static final int PAGE = 50;
    private static boolean paused = false;
    private static volatile boolean scanBusy = false;
    /** Daftar tersimpan: {alamat proses, tipe}. Bertahan selama aplikasi berjalan. */
    private static final ArrayList<long[]> saved = new ArrayList<long[]>();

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
                public void onClick(View v) { new Panel(a).show(); }
            });
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(dp(a, 44), dp(a, 32),
                    Gravity.TOP | Gravity.RIGHT);
            lp.setMargins(0, dp(a, 36), dp(a, 4), 0);
            a.addContentView(b, lp);
        } catch (Throwable ignored) { }
    }

    private static void setPaused(boolean on) {
        if (on == paused) return;
        paused = on;
        try { DraSticJNI.pauseSystem(on ? 1 : 0); } catch (Throwable ignored) { }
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

    private static TextView rowView(Activity a, String text) {
        TextView t = new TextView(a);
        t.setTypeface(Typeface.MONOSPACE);
        t.setPadding(0, dp(a, 9), 0, dp(a, 9));
        t.setText(text);
        return t;
    }

    private static String shortType(int type) {
        return (type >= 0 && type < MemSearch.TYPE_SHORT.length) ? MemSearch.TYPE_SHORT[type] : "?";
    }

    private static final class Q { int op; long ai, bi; double af, bf; }

    private static final int A_FIRST = 1, A_UNKNOWN = 2, A_EQ = 3, A_NE = 4, A_GT = 5, A_LT = 6,
            A_CHG = 7, A_SAME = 8, A_INC = 9, A_DEC = 10, A_INCBY = 11, A_DECBY = 12,
            A_RESET = 13, A_REGION = 14, A_PREV = 15, A_NEXT = 16, A_SAVEALL = 17, A_EDITALL = 18,
            A_LIST_REFRESH = 19, A_LIST_UNFREEZE = 20, A_LIST_CLEAR = 21,
            A_MEM_OPEN = 22, A_MEM_PREV = 23, A_MEM_NEXT = 24,
            A_TAB0 = 30, A_TAB1 = 31, A_TAB2 = 32;

    private static final class Panel {
        final Activity a;
        final Handler handler = new Handler(Looper.getMainLooper());
        AlertDialog dlg;
        LinearLayout tabSearch, tabList, tabMem, listRows, results;
        TextView status, pageInfo, memDump;
        EditText value, memAddr;
        Spinner typeSp;
        CheckBox hex;
        int curTab = 0, page = 0;
        long memCur = 0;
        volatile int scanResult = 0;

        Panel(Activity a) { this.a = a; }

        private final class Click implements View.OnClickListener {
            private final int id;
            Click(int id) { this.id = id; }
            public void onClick(View v) { act(id); }
        }

        View.OnClickListener c(int id) { return new Click(id); }

        void toast(String s) { Toast.makeText(a, s, Toast.LENGTH_LONG).show(); }
        String err() { return MemSearch.nativeLastError(); }

        // ------------------------------------------------------------ tampilan
        void show() {
            setPaused(true);
            LinearLayout root = new LinearLayout(a);
            root.setOrientation(LinearLayout.VERTICAL);
            root.setPadding(dp(a, 10), dp(a, 6), dp(a, 10), dp(a, 6));

            CheckBox pauseCb = new CheckBox(a);
            pauseCb.setText("Jeda game saat dialog terbuka");
            pauseCb.setChecked(true);
            pauseCb.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                public void onCheckedChanged(CompoundButton b, boolean on) { setPaused(on); }
            });
            root.addView(pauseCb);

            addButtons(a, root, btn(a, "Cari", c(A_TAB0)), btn(a, "Daftar", c(A_TAB1)), btn(a, "Memori", c(A_TAB2)));

            buildSearch();
            buildList();
            buildMem();
            root.addView(tabSearch);
            root.addView(tabList);
            root.addView(tabMem);

            ScrollView sv = new ScrollView(a);
            sv.addView(root);
            dlg = new AlertDialog.Builder(a)
                    .setTitle("Pencarian Memori")
                    .setView(sv)
                    .setNegativeButton("Tutup", null)
                    .create();
            dlg.setOnDismissListener(new DialogInterface.OnDismissListener() {
                public void onDismiss(DialogInterface x) {
                    handler.removeCallbacksAndMessages(null);
                    setPaused(false);
                }
            });
            dlg.show();
            showTab(0);
            handler.postDelayed(new Runnable() {
                public void run() {
                    if (dlg == null || !dlg.isShowing()) return;
                    if (curTab == 1) renderList();
                    handler.postDelayed(this, 700);
                }
            }, 700);
        }

        LinearLayout vbox() {
            LinearLayout l = new LinearLayout(a);
            l.setOrientation(LinearLayout.VERTICAL);
            return l;
        }

        void buildSearch() {
            tabSearch = vbox();
            status = new TextView(a);
            tabSearch.addView(status);

            LinearLayout row = new LinearLayout(a);
            row.setOrientation(LinearLayout.HORIZONTAL);
            value = new EditText(a);
            value.setHint("Nilai atau min~maks");
            value.setSingleLine(true);
            row.addView(value, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            typeSp = new Spinner(a);
            typeSp.setAdapter(new ArrayAdapter<String>(a, android.R.layout.simple_spinner_dropdown_item,
                    MemSearch.TYPE_NAMES));
            typeSp.setSelection(2);
            row.addView(typeSp);
            tabSearch.addView(row);

            hex = new CheckBox(a);
            hex.setText("Heksadesimal (bilangan bulat)");
            tabSearch.addView(hex);

            addButtons(a, tabSearch, btn(a, "Cari baru", c(A_FIRST)), btn(a, "Nilai tak diketahui", c(A_UNKNOWN)));
            addButtons(a, tabSearch, btn(a, "=", c(A_EQ)), btn(a, "\u2260", c(A_NE)), btn(a, ">", c(A_GT)), btn(a, "<", c(A_LT)));
            addButtons(a, tabSearch, btn(a, "Berubah", c(A_CHG)), btn(a, "Tetap", c(A_SAME)),
                    btn(a, "Naik", c(A_INC)), btn(a, "Turun", c(A_DEC)));
            addButtons(a, tabSearch, btn(a, "Naik sebesar", c(A_INCBY)), btn(a, "Turun sebesar", c(A_DECBY)));
            addButtons(a, tabSearch, btn(a, "Reset", c(A_RESET)), btn(a, "Ruang pencarian\u2026", c(A_REGION)));

            results = vbox();
            tabSearch.addView(results);
            pageInfo = new TextView(a);
            tabSearch.addView(pageInfo);
            addButtons(a, tabSearch, btn(a, "\u25c0", c(A_PREV)), btn(a, "\u25b6", c(A_NEXT)),
                    btn(a, "Simpan semua", c(A_SAVEALL)), btn(a, "Ubah semua", c(A_EDITALL)));
        }

        void buildList() {
            tabList = vbox();
            addButtons(a, tabList, btn(a, "Segarkan", c(A_LIST_REFRESH)),
                    btn(a, "Lepas semua beku", c(A_LIST_UNFREEZE)), btn(a, "Kosongkan", c(A_LIST_CLEAR)));
            listRows = vbox();
            tabList.addView(listRows);
        }

        void buildMem() {
            tabMem = vbox();
            LinearLayout row = new LinearLayout(a);
            row.setOrientation(LinearLayout.HORIZONTAL);
            memAddr = new EditText(a);
            memAddr.setHint("Alamat NDS atau proses (hex)");
            memAddr.setSingleLine(true);
            memAddr.setText("02000000");
            row.addView(memAddr, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            row.addView(btn(a, "Buka", c(A_MEM_OPEN)));
            tabMem.addView(row);
            addButtons(a, tabMem, btn(a, "\u25c0 \u2212256", c(A_MEM_PREV)), btn(a, "\u25b6 +256", c(A_MEM_NEXT)));
            memDump = new TextView(a);
            memDump.setTypeface(Typeface.MONOSPACE);
            memDump.setTextSize(11);
            tabMem.addView(memDump);
        }

        void showTab(int t) {
            curTab = t;
            tabSearch.setVisibility(t == 0 ? View.VISIBLE : View.GONE);
            tabList.setVisibility(t == 1 ? View.VISIBLE : View.GONE);
            tabMem.setVisibility(t == 2 ? View.VISIBLE : View.GONE);
            refreshCurrent();
        }

        void refreshCurrent() {
            if (curTab == 0) renderSearch();
            else if (curTab == 1) renderList();
            else renderMem();
        }

        // ------------------------------------------------------------ aksi tombol
        void act(int id) {
            if (scanBusy && id != A_TAB0 && id != A_TAB1 && id != A_TAB2 && id != A_MEM_OPEN
                    && id != A_MEM_PREV && id != A_MEM_NEXT && id != A_LIST_REFRESH) {
                toast("Masih memindai, tunggu sebentar");
                return;
            }
            switch (id) {
                case A_TAB0: showTab(0); break;
                case A_TAB1: showTab(1); break;
                case A_TAB2: showTab(2); break;
                case A_FIRST: first(false); break;
                case A_UNKNOWN: first(true); break;
                case A_EQ: next(MemSearch.EQ, true); break;
                case A_NE: next(MemSearch.NE, true); break;
                case A_GT: next(MemSearch.GT, true); break;
                case A_LT: next(MemSearch.LT, true); break;
                case A_CHG: next(MemSearch.CHANGED, false); break;
                case A_SAME: next(MemSearch.UNCHANGED, false); break;
                case A_INC: next(MemSearch.INCREASED, false); break;
                case A_DEC: next(MemSearch.DECREASED, false); break;
                case A_INCBY: next(MemSearch.INC_BY, true); break;
                case A_DECBY: next(MemSearch.DEC_BY, true); break;
                case A_RESET: MemSearch.nativeReset(); page = 0; renderSearch(); break;
                case A_REGION: regionDialog(); break;
                case A_PREV: page--; renderSearch(); break;
                case A_NEXT: page++; renderSearch(); break;
                case A_SAVEALL: saveAll(); break;
                case A_EDITALL: editAll(); break;
                case A_LIST_REFRESH: renderList(); break;
                case A_LIST_UNFREEZE: MemSearch.nativeFreezeClear(); renderList(); break;
                case A_LIST_CLEAR: MemSearch.nativeFreezeClear(); saved.clear(); renderList(); break;
                case A_MEM_OPEN: memOpen(); break;
                case A_MEM_PREV: memCur -= 256; memAddr.setText(Long.toHexString(memCur).toUpperCase(Locale.US)); renderMem(); break;
                case A_MEM_NEXT: memCur += 256; memAddr.setText(Long.toHexString(memCur).toUpperCase(Locale.US)); renderMem(); break;
                default: break;
            }
        }

        // ------------------------------------------------------------ pencarian
        Q parse(int type, int op) {
            String s = value.getText().toString().trim();
            if (s.length() == 0) { toast("Isi nilai dulu"); return null; }
            Q q = new Q();
            q.op = op;
            try {
                String s1 = s, s2 = null;
                int t = s.indexOf('~');
                if (t > 0) {
                    s1 = s.substring(0, t).trim();
                    s2 = s.substring(t + 1).trim();
                    if (op == MemSearch.EQ) q.op = MemSearch.RANGE;
                }
                num(q, type, s1, false);
                if (s2 != null && q.op == MemSearch.RANGE) num(q, type, s2, true);
                else { q.bi = q.ai; q.bf = q.af; }
                if (q.op == MemSearch.RANGE) {
                    boolean swap = MemSearch.isFloat(type) ? q.af > q.bf : q.ai > q.bi;
                    if (swap) {
                        long ti = q.ai; q.ai = q.bi; q.bi = ti;
                        double tf = q.af; q.af = q.bf; q.bf = tf;
                    }
                }
                return q;
            } catch (Exception e) {
                toast("Nilai tidak valid");
                return null;
            }
        }

        void num(Q q, int type, String s, boolean second) {
            long i = 0;
            double f = 0;
            if (MemSearch.isFloat(type)) {
                f = Double.parseDouble(s);
            } else {
                i = parseLong(s);
                switch (type) {
                    case MemSearch.T_I8: i = (byte) i; break;
                    case MemSearch.T_I16: i = (short) i; break;
                    case MemSearch.T_I32: i = (int) i; break;
                    default: break;
                }
            }
            if (second) { q.bi = i; q.bf = f; } else { q.ai = i; q.af = f; }
        }

        long parseLong(String s) {
            if (hex.isChecked()) {
                String h = (s.startsWith("0x") || s.startsWith("0X")) ? s.substring(2) : s;
                return new BigInteger(h, 16).longValue();
            }
            return Long.parseLong(s);
        }

        byte[] toBytes(int type, String s) {
            if (MemSearch.isFloat(type)) return MemSearch.encode(type, 0, Double.parseDouble(s));
            return MemSearch.encode(type, parseLong(s), 0);
        }

        /** Jalankan pemindaian di thread terpisah supaya UI tidak hang pada memori besar. */
        void runScan(final Runnable job) {
            if (scanBusy) { toast("Masih memindai, tunggu sebentar"); return; }
            scanBusy = true;
            status.setText("Memindai\u2026 (bisa beberapa detik untuk memori besar)");
            results.removeAllViews();
            pageInfo.setText("");
            new Thread(new Runnable() {
                public void run() {
                    try { job.run(); } catch (Throwable t) { scanResult = -1; }
                    a.runOnUiThread(new Runnable() {
                        public void run() {
                            scanBusy = false;
                            if (scanResult < 0) toast(err());
                            if (dlg != null && dlg.isShowing()) renderSearch();
                        }
                    });
                }
            }).start();
        }

        void first(final boolean unknown) {
            int type = typeSp.getSelectedItemPosition();
            if (type == MemSearch.T_AUTO_INT && !hex.isChecked() && value.getText().toString().indexOf('.') >= 0)
                type = MemSearch.T_AUTO_FLT;   // Auto + titik desimal => Float/Double
            final int ftype = type;
            Q q = new Q();
            q.op = MemSearch.EQ;
            if (!unknown) {
                q = parse(ftype, MemSearch.EQ);
                if (q == null) return;
            }
            final Q fq = q;
            page = 0;
            runScan(new Runnable() {
                public void run() {
                    scanResult = MemSearch.nativeScan(true, ftype, unknown, fq.op, fq.ai, fq.af, fq.bi, fq.bf);
                }
            });
        }

        void next(int op, boolean needValue) {
            final int type = MemSearch.nativeType();
            if (type < 0) { toast("Mulai dengan Cari baru dulu"); return; }
            Q q = new Q();
            q.op = op;
            if (needValue) {
                q = parse(type, op);
                if (q == null) return;
            }
            final Q fq = q;
            page = 0;
            runScan(new Runnable() {
                public void run() {
                    scanResult = MemSearch.nativeScan(false, type, false, fq.op, fq.ai, fq.af, fq.bi, fq.bf);
                }
            });
        }

        void renderSearch() {
            if (scanBusy) { status.setText("Memindai\u2026"); return; }
            int n = MemSearch.nativeCount();
            int type = MemSearch.nativeType();
            boolean fuzzy = MemSearch.nativeIsFuzzy();
            String head;
            if (type < 0) head = "Belum ada pencarian.";
            else if (fuzzy) head = "Kandidat: " + n + " [" + shortType(type)
                    + "] (nilai awal tersimpan \u2014 persempit dengan Berubah/Naik/Turun/Tetap)";
            else head = "Hasil: " + n + " [" + shortType(type) + "]";
            status.setText(head + "\n" + MemSearch.nativeSpaceInfo() + "\n" + err());
            results.removeAllViews();
            pageInfo.setText("");
            if (type < 0 || fuzzy || n <= 0) return;

            int pages = (n + PAGE - 1) / PAGE;
            if (page >= pages) page = pages - 1;
            if (page < 0) page = 0;
            pageInfo.setText("Hal " + (page + 1) + "/" + pages + "  (ketuk alamat untuk aksi)");
            long[] r = MemSearch.nativeResults(page * PAGE, PAGE);
            for (int i = 0; i + 2 < r.length; i += 3) {
                final long addr = r[i];
                final int ht = (int) r[i + 2];
                byte[] live = MemSearch.nativeRead(addr, MemSearch.width(ht));
                String v = (live != null) ? MemSearch.format(ht, live)
                        : MemSearch.format(ht, MemSearch.rawToBytes(ht, r[i + 1]));
                TextView t = rowView(a, MemSearch.addrText(addr) + "  " + shortType(ht) + "  " + v
                        + (MemSearch.nativeIsFrozen(addr) ? "   [BEKU]" : ""));
                t.setOnClickListener(new View.OnClickListener() {
                    public void onClick(View x) { itemMenu(addr, ht, false); }
                });
                results.addView(t);
            }
        }

        void saveAll() {
            int type = MemSearch.nativeType();
            if (type < 0 || MemSearch.nativeIsFuzzy()) { toast("Persempit hasil dulu"); return; }
            long[] r = MemSearch.nativeResults(0, 200);
            int added = 0;
            for (int i = 0; i + 2 < r.length; i += 3) if (addSaved(r[i], (int) r[i + 2])) added++;
            toast(added + " alamat ditambahkan ke Daftar");
        }

        void editAll() {
            final int type = MemSearch.nativeType();
            if (type < 0 || MemSearch.nativeIsFuzzy()) { toast("Persempit hasil dulu"); return; }
            final int n = Math.min(MemSearch.nativeCount(), 500);
            final EditText v = new EditText(a);
            v.setSingleLine(true);
            v.setHint("Nilai baru");
            new AlertDialog.Builder(a)
                    .setTitle("Ubah " + n + " hasil pertama")
                    .setView(v)
                    .setPositiveButton("Tulis", new DialogInterface.OnClickListener() {
                        public void onClick(DialogInterface d, int w) {
                            try {
                                String s = v.getText().toString().trim();
                                long[] r = MemSearch.nativeResults(0, n);
                                int ok = 0;
                                for (int i = 0; i + 2 < r.length; i += 3) {
                                    int ht = (int) r[i + 2];
                                    byte[] data = toBytes(ht, s);
                                    long addr = r[i];
                                    if (MemSearch.nativeWrite(addr, data)) ok++;
                                    if (MemSearch.nativeIsFrozen(addr)) MemSearch.nativeFreeze(addr, data, true);
                                }
                                toast(ok + " alamat ditulis");
                                renderSearch();
                            } catch (Exception e) {
                                toast("Nilai tidak valid");
                            }
                        }
                    })
                    .setNegativeButton("Batal", null)
                    .show();
        }

        // ------------------------------------------------------------ aksi per alamat
        void itemMenu(final long addr, final int type, final boolean fromList) {
            boolean frozen = MemSearch.nativeIsFrozen(addr);
            String[] items = {
                    "Ubah nilai",
                    frozen ? "Lepas beku" : "Bekukan",
                    "Lihat di memori",
                    "Jadikan cheat DraStic",
                    fromList ? "Hapus dari daftar" : "Simpan ke daftar" };
            new AlertDialog.Builder(a)
                    .setTitle(MemSearch.addrText(addr) + " (" + shortType(type) + ")")
                    .setItems(items, new DialogInterface.OnClickListener() {
                        public void onClick(DialogInterface d, int which) {
                            switch (which) {
                                case 0: editValue(addr, type); break;
                                case 1: toggleFreeze(addr, type); break;
                                case 2: viewMem(addr); break;
                                case 3: addCheat(addr, type); break;
                                default:
                                    if (fromList) removeSaved(addr, type);
                                    else { addSaved(addr, type); toast("Disimpan ke Daftar"); }
                                    break;
                            }
                        }
                    })
                    .setNegativeButton("Batal", null)
                    .show();
        }

        boolean addSaved(long addr, int type) {
            for (long[] s : saved) if (s[0] == addr && s[1] == type) return false;
            saved.add(new long[] { addr, type });
            return true;
        }

        void removeSaved(long addr, int type) {
            for (int i = 0; i < saved.size(); i++) {
                long[] s = saved.get(i);
                if (s[0] == addr && s[1] == type) { saved.remove(i); break; }
            }
            MemSearch.nativeFreeze(addr, null, false);
            refreshCurrent();
        }

        void editValue(final long addr, final int type) {
            final EditText v = new EditText(a);
            v.setSingleLine(true);
            byte[] cur = MemSearch.nativeRead(addr, MemSearch.width(type));
            if (cur != null) v.setText(MemSearch.format(type, cur));
            new AlertDialog.Builder(a)
                    .setTitle("Ubah " + MemSearch.addrText(addr) + " (" + shortType(type) + ")")
                    .setView(v)
                    .setPositiveButton("Tulis", new DialogInterface.OnClickListener() {
                        public void onClick(DialogInterface d, int w) {
                            try {
                                byte[] data = toBytes(type, v.getText().toString().trim());
                                boolean ok = MemSearch.nativeWrite(addr, data);
                                if (ok && MemSearch.nativeIsFrozen(addr)) MemSearch.nativeFreeze(addr, data, true);
                                toast(ok ? "Nilai ditulis" : "Gagal menulis memori: " + err());
                                refreshCurrent();
                            } catch (Exception e) {
                                toast("Nilai tidak valid");
                            }
                        }
                    })
                    .setNegativeButton("Batal", null)
                    .show();
        }

        void toggleFreeze(long addr, int type) {
            if (MemSearch.nativeIsFrozen(addr)) {
                MemSearch.nativeFreeze(addr, null, false);
                toast("Beku dilepas");
            } else {
                byte[] cur = MemSearch.nativeRead(addr, MemSearch.width(type));
                if (cur == null) { toast("Gagal membaca nilai"); return; }
                MemSearch.nativeFreeze(addr, cur, true);
                toast(MemSearch.nativeIsFrozen(addr) ? "Dibekukan di " + MemSearch.format(type, cur)
                        : "Gagal membekukan (alamat di luar ruang pencarian)");
            }
            refreshCurrent();
        }

        void addCheat(final long addr, int type) {
            final int nds = MemSearch.nativeToNds(addr);
            if (nds < 0) {
                toast("Alamat ini bukan di RAM NDS yang terdeteksi, jadi tidak bisa jadi cheat DraStic. Pakai Bekukan.");
                return;
            }
            final byte[] cur = MemSearch.nativeRead(addr, MemSearch.width(type));
            if (cur == null) { toast("Gagal membaca nilai"); return; }
            final EditText name = new EditText(a);
            name.setSingleLine(true);
            name.setText(String.format(Locale.US, "Mem %08X", nds));
            new AlertDialog.Builder(a)
                    .setTitle("Jadikan cheat DraStic")
                    .setMessage("Nilai saat ini (" + MemSearch.format(type, cur) + ") akan dikunci oleh cheat.")
                    .setView(name)
                    .setPositiveButton("Tambah", new DialogInterface.OnClickListener() {
                        public void onClick(DialogInterface d, int w) {
                            int rc = MemSearch.addAsCheat(a, name.getText().toString(), nds, cur);
                            toast(rc == 0 ? "Cheat ditambahkan" : "Gagal menambah cheat (kode " + rc + ")");
                        }
                    })
                    .setNegativeButton("Batal", null)
                    .show();
        }

        void viewMem(long addr) {
            memCur = addr & ~0xFL;
            int nds = MemSearch.nativeToNds(memCur);
            memAddr.setText(nds >= 0 ? String.format(Locale.US, "%08X", nds)
                    : Long.toHexString(memCur).toUpperCase(Locale.US));
            showTab(2);
        }

        // ------------------------------------------------------------ daftar
        void renderList() {
            listRows.removeAllViews();
            if (saved.isEmpty()) {
                listRows.addView(rowView(a, "Daftar kosong. Simpan alamat dari hasil pencarian."));
                return;
            }
            for (final long[] it : new ArrayList<long[]>(saved)) {
                final long addr = it[0];
                final int type = (int) it[1];
                byte[] live = MemSearch.nativeRead(addr, MemSearch.width(type));
                TextView t = rowView(a, MemSearch.addrText(addr) + "  " + shortType(type) + "  "
                        + (live != null ? MemSearch.format(type, live) : "?")
                        + (MemSearch.nativeIsFrozen(addr) ? "  [BEKU]" : ""));
                t.setOnClickListener(new View.OnClickListener() {
                    public void onClick(View x) { itemMenu(addr, type, true); }
                });
                listRows.addView(t);
            }
        }

        // ------------------------------------------------------------ memori (hex)
        void memOpen() {
            try {
                String s = memAddr.getText().toString().trim();
                if (s.startsWith("0x") || s.startsWith("0X")) s = s.substring(2);
                long v = new BigInteger(s, 16).longValue();
                if (v >= 0 && v < 0x10000000L) {   // alamat NDS
                    long p = MemSearch.nativeFromNds((int) v);
                    if (p == 0) { toast("Alamat NDS di luar RAM yang terdeteksi. Lakukan pencarian dulu atau pakai alamat proses."); return; }
                    memCur = p;
                } else {
                    memCur = v;
                }
                renderMem();
            } catch (Exception e) {
                toast("Alamat hex tidak valid");
            }
        }

        void renderMem() {
            if (memCur == 0) {
                long p = MemSearch.nativeFromNds(0x02000000);
                if (p != 0) memCur = p;
            }
            byte[] d = (memCur != 0) ? MemSearch.nativeRead(memCur, 256) : null;
            if (d == null) {
                memDump.setText("Tidak bisa membaca alamat ini.\n" + MemSearch.nativeSpaceInfo() + "\n" + err()
                        + "\n(Lakukan pencarian dulu agar RAM NDS terdeteksi.)");
                return;
            }
            StringBuilder sb = new StringBuilder();
            for (int row = 0; row < 32; row++) {
                sb.append(MemSearch.addrText(memCur + row * 8)).append(": ");
                StringBuilder asc = new StringBuilder();
                for (int c = 0; c < 8; c++) {
                    int bv = d[row * 8 + c] & 0xFF;
                    sb.append(String.format(Locale.US, "%02X ", bv));
                    asc.append(bv >= 32 && bv < 127 ? (char) bv : '.');
                }
                sb.append(asc).append('\n');
            }
            memDump.setText(sb.toString());
        }

        // ------------------------------------------------------------ ruang pencarian
        void regionDialog() {
            String raw = MemSearch.nativeListRegions();
            final ArrayList<long[]> regs = new ArrayList<long[]>();
            final ArrayList<String> labels = new ArrayList<String>();
            labels.add("Otomatis: RAM NDS dari header ROM; jika gagal, pindai semua memori");
            labels.add("RAM NDS saja (header, lalu tebakan)");
            labels.add("Semua memori (lebih lambat, seperti GameGuardian)");
            regs.add(null); regs.add(null); regs.add(null);
            for (String line : raw.split("\n")) {
                line = line.trim();
                if (line.length() == 0) continue;
                String[] p = line.split(" ", 3);
                try {
                    long s = Long.parseLong(p[0], 16), z = Long.parseLong(p[1], 16);
                    regs.add(new long[] { s, z });
                    labels.add(String.format(Locale.US, "Manual: %X (%d KiB) %s", s, z / 1024, p.length > 2 ? p[2] : ""));
                } catch (Exception ignored) { }
            }
            new AlertDialog.Builder(a)
                    .setTitle("Ruang pencarian")
                    .setItems(labels.toArray(new String[0]), new DialogInterface.OnClickListener() {
                        public void onClick(DialogInterface dlg2, int which) {
                            if (which <= 2) {
                                MemSearch.nativeSetMode(which);
                                toast("Dipilih: " + (which == 0 ? "otomatis" : which == 1 ? "RAM NDS saja" : "semua memori")
                                        + ". Berlaku pada Cari baru berikutnya.");
                            } else {
                                long[] r = regs.get(which);
                                MemSearch.nativeSelectRegion(r[0], r[1]);
                            }
                            renderSearch();
                        }
                    })
                    .setNegativeButton("Batal", null)
                    .show();
        }
    }
}
