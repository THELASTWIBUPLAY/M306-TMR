# Hillinger M306 TMR — Full-Auto & Select-Fire Mod (`.asi` / ViceHook `v1.1.0`)

**Language:** **English** | [Bahasa Indonesia](README.id.md)

An external ViceHook `.asi` plugin for GTA VI (**Xbox Series build `1.0.2.1`** on VODKA / larp / VIctory with **ViceHook `0.12.0+`**, built against SDK `0.33.0`) that converts the semi-auto **Hillinger M306** and **Hillinger M306 TMR** marksman rifles (`weapon_tacrifle_marksman`) into **select-fire (Single ↔ Full-Auto)** directly in memory at runtime — **without modifying or injecting original `.rpf` game archives**.

> **Note:** `ViceHook.dll` is not bundled. Download and install [ViceHook](https://github.com/0x000NULL/vicehook/releases) (`0.12.0` or newer, `0.33.0` recommended) first.

## Fire-Mode Toggle Controls (Xbox, PlayStation & PC Compatible)

While holding the **Hillinger M306 / Hillinger M306 TMR**:

| Platform | Toggle Fire Mode (`Single` ↔ `Full-Auto`) | Notes |
|---|---|---|
| **Xbox** | Hold **Aim (`LT`)** + click **Left Stick (`LS` / `L3`)** | **Dead Eye (`Aim + LS + RS`)** & **Scope/Zoom (`Aim + RS`)** remain untouched |
| **PlayStation** (DualSense / DualShock 4) | Hold **Aim (`L2`)** + click **`L3`** | Compatible with both VODKA/larp SDL3 input and ViceHook direct HID |
| **PC** (Mouse & Keyboard) | Hold **Aim (`Right Click`)** + **`B`** *(default)* | Remappable via ViceMenu or `.ini` (`B`, `V`, `C`, `Mouse4`, `Mouse5`, `Middle Mouse`, `Left Ctrl`, or custom VK) |

Each switch displays an on-screen notification (`Hillinger M306: FULL-AUTO (750 RPM)` / `Hillinger M306: SINGLE (Semi-Auto)`) with 4 selectable styles in ViceMenu (`Corner Toast`, `Game HUD Toast`, `HUD Banner`, or `Banner + Toast`) and syncs automatically with ViceMenu and `M306FullAuto.ini`.

## Runtime Memory Changes

1. **Weapon Item Lookup (`item_def_by_hash`):**
   - Resolves `0xACBF3E81` (`Hillinger M306`), `0xCF339C0D` (`Hillinger M306 TMR`), and `0x26CE0483` (`weapon_tacrifle_marksman`) along with the `+0x28` parent `CWeaponInfo` pointer.
2. **Fire Mode Flags (`CWeaponInfo`):**
   - Offset `+0x74` (`_0x2772D9CA` byte 0): sets bit `0x02` (**Automatic**) in Full-Auto and restores the original byte in Single.
   - Offset `+0x78` (`_0x2772D9CA` byte 4, flag `0x22`): clears bit `0x04` (**SemiAuto**) in Full-Auto and restores the original bit in Single.
3. **Fire Rate (`WeaponControlGraphsTimings` `0x6AE92050`, key `0x297A5E32`):**
   - Adjusts default shot delay (`0.19s` / ~316 RPM) to your selected preset (`500`, `650`, `700`, `750`, `800 RPM`) or `CustomShotDelaySec` in `.ini` (e.g. `0.08` for ~750 RPM), and restores `0.19s` in **Single** mode.

## Installation & Removal

### Install
1. Make sure **ViceHook (`0.12.0+` / `0.33.0`)** is installed in your launcher's `mods\` folder (e.g. `%LOCALAPPDATA%\VODKA\mods\`).
2. Copy the files from `build\` into your `mods\` folder:
   - `M306FullAuto.asi`
   - `M306FullAuto.ini` *(optional default configuration)*
   - `M306FullAuto.manifest.ini`
3. Start the game (or press **`Insert`** in-game to hot-reload plugins).
4. Open **ViceMenu (`F4` or `RB + D-Pad Right`) > Plugins > M306 TMR Full-Auto** to adjust fire rate, PC key, and notification style.

### Uninstall
Delete `M306FullAuto.asi`, `M306FullAuto.ini`, and `M306FullAuto.manifest.ini` from your `mods\` folder. Original `.rpf` files and saves are never altered, and memory edits revert automatically on unload.

## Build Checksums (`v1.1.0`)

```text
M306FullAuto.asi          SHA256: 862BD75AAD6E818A4300D1196BC8531DBDC9D908AD94BCE743E54DB16A0E76F9
M306FullAuto.ini          SHA256: 3E4C37A399E26C3468C61E3F1A280CD38AD6ACAC4F0348F02E84A95E56AEA1FB
M306FullAuto.manifest.ini SHA256: B68154049EB9A663F109ED6B76494EB611E731AEEC0CDF986F8BBD1021B5B770
```

## Building from Source

Requires Visual Studio / MSVC x64 Build Tools:

```bat
build.bat
```

See [NOTICE.md](NOTICE.md) for ViceHook SDK and GTA VI NativeDB third-party notices.
