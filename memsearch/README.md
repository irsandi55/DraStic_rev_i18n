# Pencarian memori (ala GameGuardian) untuk DraStic

Overlay yang ditambahkan saat build CI (kode smali di repo tidak diubah, kecuali satu baris hook
di `DraSticEmuActivity.onResume()` yang disisipkan `patch_smali.py` pada salinan CI).

## Cara pakai
1. Jalankan game, tekan tombol **MEM** (kanan atas, transparan).
2. Tab **Cari**: isi nilai (mis. `100` atau rentang `90~110`), pilih tipe, tekan **Cari baru**.
   - Tidak tahu nilainya? Tekan **Nilai tak diketahui**, lalu saring dengan Berubah/Tetap/Naik/Turun.
   - Tipe **Auto** mencari Byte+Word+Dword sekaligus (jika ada titik desimal: Float+Double).
3. Tutup dialog, ubah nilai di game, buka lagi, lalu saring dengan `=`, `≠`, `>`, `<`, Naik/Turun (sebesar X).
4. Ketuk alamat: ubah nilai, bekukan, simpan ke daftar, lihat di memori, atau jadikan cheat DraStic.

## Ruang pencarian ("Ruang pencarian..." di tab Cari)
- **Otomatis**: RAM NDS dikenali dari header ROM (logo Nintendo di 0x027FFEC0). Jika tidak ketemu, memindai semua memori.
- **RAM NDS saja**: header, lalu tebakan region 4 MiB.
- **Semua memori**: seperti GameGuardian, lebih lambat. Alamat NDS & cheat DraStic hanya tersedia jika RAM NDS terdeteksi.
- **Manual**: pilih region dari daftar.
Deteksi diulang pada setiap **Cari baru**, jadi tidak menempel ke game sebelumnya.

## Batas
- Hasil maksimal 2 juta; "nilai tak diketahui" maksimal 192 MiB.
- Menulis/membekukan hanya di ruang yang pernah dipindai.
- Belum ada: pointer scan, group search, speed hack.

## Uji
`g++ -std=c++17 memsearch/test/test_core.cpp && ./a.out` dan
`g++ -std=c++17 memsearch/test/test_native.cpp -lpthread && ./a.out` (Linux).
