# Hillinger M306 TMR — Mod Full-Auto & Select-Fire (`.asi` / ViceHook `v1.1.0`)

**Bahasa:** [English](README.md) | **Bahasa Indonesia**

Mod eksternal `.asi` untuk GTA VI (**Xbox Series build `1.0.2.1`** via VODKA / larp / VIctory + **ViceHook `0.12.0+`**, di-build dengan SDK `0.33.0`) yang mengubah senapan **Hillinger M306** dan **Hillinger M306 TMR** (`weapon_tacrifle_marksman`, marksman rifle semi-auto) menjadi **select-fire (Single ↔ Full-Auto)** langsung di memori saat runtime — **tanpa mengubah atau meng-inject file `.rpf` asli game**.

> **Catatan:** Mod ini tidak menyertakan `ViceHook.dll`. Unduh dan pasang [ViceHook](https://github.com/0x000NULL/vicehook/releases) (`0.12.0` atau lebih baru, direkomendasikan `0.33.0`) terlebih dahulu.

## Kontrol Ganti Firing Mode (Kompatibel Xbox, PlayStation, dan PC)

Saat memegang **Hillinger M306 / Hillinger M306 TMR**:

| Platform | Kontrol Ganti Mode (`Single` ↔ `Full-Auto`) | Catatan |
|---|---|---|
| **Xbox** | Tahan **Aim (`LT`)** + klik **Left Stick (`LS` / `L3`)** | **Dead Eye (`Aim + LS + RS`)** & **Scope/Zoom (`Aim + RS`)** tetap normal |
| **PlayStation** (DualSense / DualShock 4) | Tahan **Aim (`L2`)** + klik **`L3`** | Kompatibel dengan input SDL3 (VODKA/larp) maupun HID langsung ViceHook |
| **PC** (Mouse & Keyboard) | Tahan **Aim (`Klik Kanan`)** + **`B`** *(default)* | Bisa diganti lewat ViceMenu / `.ini` (`B`, `V`, `C`, `Mouse4`, `Mouse5`, `Middle Mouse`, `Left Ctrl`, atau custom VK) |

Setiap pergantian firing mode menampilkan pemberitahuan di layar (`Hillinger M306: FULL-AUTO (750 RPM)` / `Hillinger M306: SINGLE (Semi-Auto)`) dengan 4 gaya notifikasi yang bisa dipilih di ViceMenu (`Corner Toast`, `Game HUD Toast`, `HUD Banner`, atau `Banner + Toast`) dan otomatis tersinkron dengan menu & `M306FullAuto.ini`.

## Perubahan Teknis di Memori Runtime

1. **Lookup Item Senjata (`item_def_by_hash`):**
   - Mencari `0xACBF3E81` (`Hillinger M306`), `0xCF339C0D` (`Hillinger M306 TMR`), dan `0x26CE0483` (`weapon_tacrifle_marksman`) beserta parent pointer `+0x28`.
2. **Fire Mode (`CWeaponInfo`):**
   - Offset `+0x74` (`_0x2772D9CA` byte 0): menyalakan bit `0x02` (**Automatic**) saat Full-Auto dan mengembalikan nilai asli saat Single.
   - Offset `+0x78` (`_0x2772D9CA` byte 4, flag `0x22`): mematikan bit `0x04` (**SemiAuto**) saat Full-Auto dan mengembalikan bit asli saat Single.
3. **Fire Rate (`WeaponControlGraphsTimings` `0x6AE92050`, key `0x297A5E32`):**
   - Mengubah jeda tembakan bawaan (`0.19s` / ~316 RPM) ke preset pilihan (`500`, `650`, `700`, `750`, `800 RPM`) atau `CustomShotDelaySec` di `.ini` (mis. `0.08` untuk ~750 RPM), serta mengembalikan `0.19s` saat mode **Single**.

## Instalasi & Uninstall

### Instalasi
1. Pastikan **ViceHook (`0.12.0+` / `0.33.0`)** sudah terpasang di folder `mods\` launcher Anda (mis. `%LOCALAPPDATA%\VODKA\mods\`).
2. Salin isi folder `build\` ke folder `mods\`:
   - `M306FullAuto.asi`
   - `M306FullAuto.ini` *(opsional, berisi pengaturan default & panduan)*
   - `M306FullAuto.manifest.ini`
3. Jalankan game (atau tekan **`Insert`** di dalam game untuk reload plugin).
4. Buka **ViceMenu (`F4` atau `RB + D-Pad Kanan`) > Plugins > M306 TMR Full-Auto** untuk mengatur RPM, tombol PC, dan gaya notifikasi.

### Uninstall
Hapus `M306FullAuto.asi`, `M306FullAuto.ini`, dan `M306FullAuto.manifest.ini` dari folder `mods\`. Tidak ada file `.rpf` maupun save game yang berubah permanen, dan flag memori otomatis dipulihkan saat plugin unload.

## Checksum File Build (`v1.1.0`)

```text
M306FullAuto.asi          SHA256: 862BD75AAD6E818A4300D1196BC8531DBDC9D908AD94BCE743E54DB16A0E76F9
M306FullAuto.ini          SHA256: 3E4C37A399E26C3468C61E3F1A280CD38AD6ACAC4F0348F02E84A95E56AEA1FB
M306FullAuto.manifest.ini SHA256: B68154049EB9A663F109ED6B76494EB611E731AEEC0CDF986F8BBD1021B5B770
```

## Build Ulang dari Source

Membutuhkan Visual Studio / MSVC x64 Build Tools:

```bat
build.bat
```

Lihat [NOTICE.md](NOTICE.md) untuk atribusi SDK ViceHook dan GTA VI NativeDB.
