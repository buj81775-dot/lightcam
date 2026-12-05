# LightCam Studio — Tahap 4: Virtual Camera + capture layar + webcam (Windows 10/11)

**Ini belum aplikasi final.** Paket ini berisi source code komponen kamera virtual dan program konsol
yang mengirim monitor atau jendela game, dengan webcam di salah satu pojok, ke kamera tersebut. Target: Windows 10 versi 1903 atau lebih baru (64-bit).

## Cara tercepat mendapatkan .exe (tanpa memasang Visual Studio)

1. Buat repository baru di github.com.
2. Ekstrak ZIP, lalu unggah **isi** folder `LightCamStudio` (Add file > Upload files).
3. Pastikan file `.github/workflows/build.yml` ikut terunggah. Jika tidak, buat lewat Add file > Create new file
   dengan nama persis itu dan salin isinya.
4. Buka tab **Actions**, tunggu build, lalu unduh artifact `lightcam`.
   Jika build gagal (merah), salin pesan errornya untuk diperbaiki.
5. Ekstrak artifact, klik dua kali `INSTALL.bat`, setujui permintaan Administrator.
6. Klik dua kali `START.bat`, pilih monitor, lalu pilih **LightCam Studio Camera** di TikTok LIVE Studio.

## Status

| Bagian | Status |
|---|---|
| Kanal frame, skala NV12, konversi BGRA/YUY2 (`core/`) | Lulus tes di Linux |
| Kamera virtual DirectShow (`vcam/`) | Ditulis, **belum di-compile, belum diuji di Windows** |
| Host konsol: list, start, selftest, capture monitor/jendela (`host/`) | Ditulis, **belum di-compile** |
| Skrip dan workflow GitHub Actions | Ditulis, **belum dijalankan** |
| Deteksi oleh TikTok LIVE Studio | **Belum diuji** |
| Penempatan webcam di 4 pojok (`core/compose.h`) | Lulus tes di Linux |
| Capture webcam (Media Foundation) | Ditulis, **belum di-compile**; komposisi masih di CPU |
| Compositor Direct3D 11, UI, canvas editor, preset layout, overlay, settings, installer | Belum ditulis |

## Cara kerja

    lightcam_host.exe --(shared memory NV12)--> lightcam_vcam.dll (dimuat oleh aplikasi pemakai kamera)

Tanpa `--monitor` atau `--window`, host mengirim pola uji. Lihat pilihan dengan `lightcam_host.exe list`,
contoh: `lightcam_host.exe start --window "judul game"`. Mode `--portrait` menampilkan game utuh dengan bar hitam;
jalankan host sebelum memilih kamera agar format portrait ditawarkan lebih dulu.
Webcam: `--webcam 1 --cam-pos br --cam-size 28` (posisi `br`, `bl`, `tr`, `tl`; ukuran 10-60% lebar canvas).
Pilih **LightCam Studio Camera** di TikTok LIVE Studio, bukan webcam asli, karena webcam sedang dipakai LightCam.

Jika host berhenti lebih dari 2 detik, kamera menampilkan layar abu-abu dengan garis bergerak.
Kamera tetap terdaftar di Windows selama terpasang, walaupun host tidak berjalan.

Di Windows 10, capture layar menampilkan garis kuning di tepi area yang ditangkap.

## Build di PC sendiri (opsional)

Visual Studio 2022 atau Build Tools dengan workload **Desktop development with C++**, lalu di
Developer PowerShell:

    powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1

Hasilnya ada di folder `dist`.

## Instal, uji, uninstall

1. Di folder hasil build / artifact, jalankan `INSTALL.bat` (perlu Administrator).
2. Uji: `& "$env:ProgramFiles\LightCam Studio\lightcam_host.exe" selftest`
3. Jalankan `START.bat`, lalu pilih **LightCam Studio Camera** di TikTok LIVE Studio.
4. Uninstall: `UNINSTALL.bat` (tutup TikTok LIVE Studio dan LightCam dulu).

GitHub Actions juga menjalankan selftest di mesin Windows. Itu tidak menggantikan uji di TikTok LIVE Studio.

## Troubleshooting

- **Build merah**: salin pesan errornya. Pada kompilasi pertama error cukup mungkin terjadi.
- **Kamera tidak muncul**: tutup lalu buka ulang TikTok LIVE Studio setelah instalasi.
- **Gambar abu-abu**: host belum berjalan atau tidak menampilkan "Frame bus tersambung".

## Catatan

- Tidak memakai OBS, tidak ada streaming, audio, atau encoding. Bukan driver kernel.
- Hanya komponen 64-bit; aplikasi 32-bit tidak akan melihat kamera ini.
- File belum ditandatangani, sehingga SmartScreen dapat memperingatkan.
