// M306FullAuto.cpp - External ViceHook ASI plugin for GTA VI (Xbox Series 1.0.2.1)
// Converts the Hillinger M306 / M306 TMR (weapon_tacrifle_marksman) from
// semi-auto to full-auto in memory without modifying original .rpf game files.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>

#include "natives.h"

namespace {

constexpr uint32_t kHashSpecM306 = 0xACBF3E81u;          // _0xBC92474A "Hillinger M306"
constexpr uint32_t kHashSpecM306Tmr = 0xCF339C0Du;       // _0xBC92474A "Hillinger M306 TMR"
constexpr uint32_t kHashInfoM306 = 0x26CE0483u;          // _0x454C2E3B joaat("weapon_tacrifle_marksman")

constexpr uint32_t kTimingsM306 = 0x6AE92050u;           // _0x574EAA3E for M306
constexpr uint32_t kTimingKeyShotDelay = 0x297A5E32u;    // Control graph shot cycle timing key

constexpr size_t kOffsetInfoNameHash = 0x20;             // uint32_t in CWeaponInfo (matched by item_def_by_hash)
constexpr size_t kOffsetInfoParentPtr = 0x28;            // void* in CWeaponInfo
constexpr size_t kOffsetInfoFlagsByte0 = 0x74;           // WeaponFlags (_0x2772D9CA) byte 0
constexpr size_t kOffsetInfoFlagsByte4 = 0x78;           // WeaponFlags (_0x2772D9CA) byte 4 (bit 0x22)
constexpr uint8_t kFlagBitAutomatic = 0x02u;             // byte 0 bit 1 -> Automatic
constexpr uint8_t kFlagBitSemiAuto = 0x04u;              // byte 4 bit 2 -> SemiAuto

constexpr const char* kSigGetWeaponInfo =
    "41 57 41 56 41 54 56 57 53 48 83 EC 28 85 C9 0F 84 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 D2";

constexpr const char* kSigTimingCallsite =
    "48 8B 48 58 BA 32 5E 7A 29 E8 ?? ?? ?? ?? 48 85 C0";

struct WeaponLookupTarget {
    uint32_t hash;
    const char* label;
};

constexpr WeaponLookupTarget kWeaponTargets[] = {
    { kHashSpecM306,    "Hillinger M306" },
    { kHashSpecM306Tmr, "Hillinger M306 TMR" },
    { kHashInfoM306,    "weapon_tacrifle_marksman" },
};
constexpr int kWeaponTargetCount = static_cast<int>(sizeof(kWeaponTargets) / sizeof(kWeaponTargets[0]));

struct RpmPreset {
    const char* name;
    int rpmLabel;
    float delaySec; // <= 0 means use original (~0.19s / ~316 RPM)
};

constexpr RpmPreset kPresets[] = {
    { "316 RPM (Stock)",  316, -1.0f   },
    { "500 RPM",          500, 0.1200f },
    { "650 RPM (Battle)", 650, 0.0923f },
    { "700 RPM (Carbine)",700, 0.0857f },
    { "800 RPM",          800, 0.0750f },
    { "750 RPM",          750, 0.0800f },
};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

// Controller bitmasks in VhPad (normalized by ViceHook across Xbox XInput & PS DualSense/DS4)
constexpr WORD kPadBtnLeftThumb = 0x0040u;   // XINPUT_GAMEPAD_LEFT_THUMB  (LS / PS L3)
constexpr WORD kPadBtnRightThumb = 0x0080u;  // XINPUT_GAMEPAD_RIGHT_THUMB (RS / PS R3)
constexpr uint32_t kL3ChordWaitMs = 120u;    // Wait briefly so L3+R3 Dead Eye doesn't flip mode
constexpr uint32_t kR3CooldownMs = 200u;     // Guard after R3 press/release (zoom/Dead Eye)
constexpr uint32_t kToggleDebounceMs = 220u; // Prevent rapid accidental double-toggles
constexpr uint32_t kBannerDurationMs = 2200u;

struct PcKeyPreset {
    const char* name;
    int vk;
};

constexpr PcKeyPreset kPcKeyPresets[] = {
    { "B",            'B' },
    { "V",            'V' },
    { "C",            'C' },
    { "Mouse4 (X1)",  VK_XBUTTON1 },
    { "Mouse5 (X2)",  VK_XBUTTON2 },
    { "Middle Mouse", VK_MBUTTON },
    { "Left Ctrl",    VK_LCONTROL },
    { "Off",          0 },
};
constexpr int kPcKeyPresetCount = static_cast<int>(sizeof(kPcKeyPresets) / sizeof(kPcKeyPresets[0]));

enum NotifyStyle : int {
    NOTIFY_TOAST = 0,
    NOTIFY_GAME_HUD = 1,
    NOTIFY_BANNER = 2,
    NOTIFY_BANNER_AND_TOAST = 3,
    kNotifyStyleCount = 4
};

constexpr uint32_t kBlockedGameStates =
    VH_STATE_LOADING | VH_STATE_FADED_OUT | VH_STATE_FADING | VH_STATE_MAP |
    VH_STATE_PAUSE_MENU | VH_STATE_PAUSED | VH_STATE_SWITCHING |
    VH_STATE_CUTSCENE | VH_STATE_DEAD | VH_STATE_SHOP_MENU |
    VH_STATE_PHONE | VH_STATE_MENU | VH_STATE_NOT_READY;

using FnKeyIsDown = BOOL (*)(int vk);
using FnGameState = uint32_t (*)(uint32_t* known);
using FnHudNotice = int (*)(int kind, const char* text, float seconds);
using FnHudNoticeClear = void (*)(int kind, int id);
using FnPedAmmo = int (*)(Ped ped, VhAmmo* out, int cap);
using FnInputClaim = int (*)(HMODULE module, const char* owner, const int* keys, int count, const char* label);
using FnInputRelease = void (*)(int id);

using FnGetWeaponInfo = void* (__fastcall*)(uint32_t weaponHash);
using FnGetControlGraphTimings = void* (__fastcall*)(uint32_t timingsHash);
using FnTimingMapLookup = void* (__fastcall*)(void* timingsObj, uint32_t keyHash);

struct PatchedFlagsTarget {
    void* ptr;
    uint32_t hash20;
    uint8_t origByte0;
    uint8_t origByte4;
};

constexpr int kMaxFlagTargets = 16;

HMODULE g_module = nullptr;
wchar_t g_iniPath[MAX_PATH] = {};

// Config state
bool g_enabled = true;
int g_rpmPreset = 2;           // Default: 650 RPM (Battle Rifle)
float g_customDelaySec = 0.0f; // > 0.01 overrides preset in INI
bool g_notify = true;
int g_notifyStyle = NOTIFY_TOAST;
bool g_aimToggleEnabled = true;
bool g_requireM306 = true;
bool g_pcRequireAim = true;
int g_pcKeyPreset = 0;         // Default: 'B'
int g_pcCustomVk = 0;          // Optional raw VK hex/int override in INI

// ViceMenu handles
int g_menuPage = 0;
int g_itemToggle = -1;
int g_itemRpm = -1;
int g_itemAimToggle = -1;
int g_itemPcKey = -1;
int g_itemPcRequireAim = -1;
int g_itemNotifyStyle = -1;
int g_itemRequireM306 = -1;

// Optional ViceHook runtime APIs (for compatibility across 0.12+ .. 0.33+)
bool g_vhApisResolved = false;
FnKeyIsDown g_fnKeyIsDown = nullptr;
FnGameState g_fnGameState = nullptr;
FnHudNotice g_fnHudNotice = nullptr;
FnHudNoticeClear g_fnHudNoticeClear = nullptr;
FnPedAmmo g_fnPedAmmo = nullptr;
FnInputClaim g_fnInputClaim = nullptr;
FnInputRelease g_fnInputRelease = nullptr;

// Input / fire-mode toggle tracking
std::atomic<int> g_watchedPcVk{ 'B' };
std::atomic<bool> g_pcKeyHandlerEdge{ false };
int g_inputClaimId = 0;
bool g_prevL3Down = false;
bool g_prevR3Down = false;
bool g_prevPcKeyDown = false;
bool g_l3Pending = false;
bool g_l3TriggerConsumed = false;
ULONGLONG g_l3StartMs = 0;
ULONGLONG g_r3CooldownUntilMs = 0;
ULONGLONG g_lastToggleMs = 0;
bool g_weaponProbeLogged = false;

// Notification overlay / HUD tracking
int g_lastHudNoticeId = 0;
ULONGLONG g_bannerStartMs = 0;
ULONGLONG g_bannerUntilMs = 0;
bool g_bannerAuto = true;
char g_bannerText[128] = {};
char g_bannerHint[64] = {};

// Resolved engine pointers & saved originals
FnGetWeaponInfo g_fnGetWeaponInfo = nullptr;
FnGetControlGraphTimings g_fnGetTimings = nullptr;
FnTimingMapLookup g_fnTimingMapLookup = nullptr;
bool g_patternsFailedLogged = false;

bool g_lookupLogged[kWeaponTargetCount] = {};
bool g_lookupNullLogged[kWeaponTargetCount] = {};
int g_nullTicks[kWeaponTargetCount] = {};

PatchedFlagsTarget g_targets[kMaxFlagTargets] = {};
int g_targetCount = 0;
bool g_noTargetsWarned = false;

void* g_lastDelayAddr = nullptr;
bool g_hasOrigDelay = false;
float g_origDelaySec = 0.19f;

bool g_notifiedActive = false;

void logf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logLine(buf);
}

bool isKnownM306Hash(uint32_t h) {
    return h == kHashSpecM306 || h == kHashSpecM306Tmr || h == kHashInfoM306;
}

void initIniPath() {
    wchar_t modPath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(g_module, modPath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        g_iniPath[0] = L'\0';
        return;
    }
    wchar_t* slash = std::wcsrchr(modPath, L'\\');
    if (slash) {
        *(slash + 1) = L'\0';
        std::swprintf(g_iniPath, MAX_PATH, L"%lsM306FullAuto.ini", modPath);
    }
}

void resolveOptionalViceHookApis() {
    if (g_vhApisResolved) return;
    g_vhApisResolved = true;
    HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
    if (!vh) return;
    g_fnKeyIsDown = reinterpret_cast<FnKeyIsDown>(GetProcAddress(vh, "keyIsDown"));
    g_fnGameState = reinterpret_cast<FnGameState>(GetProcAddress(vh, "gameState"));
    g_fnHudNotice = reinterpret_cast<FnHudNotice>(GetProcAddress(vh, "hudNotice"));
    g_fnHudNoticeClear = reinterpret_cast<FnHudNoticeClear>(GetProcAddress(vh, "hudNoticeClear"));
    g_fnPedAmmo = reinterpret_cast<FnPedAmmo>(GetProcAddress(vh, "pedAmmo"));
    g_fnInputClaim = reinterpret_cast<FnInputClaim>(GetProcAddress(vh, "inputClaim"));
    g_fnInputRelease = reinterpret_cast<FnInputRelease>(GetProcAddress(vh, "inputRelease"));
}

int activePcToggleVk() {
    if (g_pcCustomVk > 0 && g_pcCustomVk <= 254) {
        return g_pcCustomVk;
    }
    if (g_pcKeyPreset >= 0 && g_pcKeyPreset < kPcKeyPresetCount) {
        return kPcKeyPresets[g_pcKeyPreset].vk;
    }
    return 'B';
}

const char* activePcKeyLabel() {
    if (g_pcCustomVk > 0 && g_pcCustomVk <= 254) {
        return "Custom Key";
    }
    if (g_pcKeyPreset >= 0 && g_pcKeyPreset < kPcKeyPresetCount) {
        return kPcKeyPresets[g_pcKeyPreset].name;
    }
    return "B";
}

void refreshInputClaim() {
    resolveOptionalViceHookApis();
    if (g_inputClaimId > 0 && g_fnInputRelease) {
        g_fnInputRelease(g_inputClaimId);
        g_inputClaimId = 0;
    }
    const int vk = activePcToggleVk();
    g_watchedPcVk.store(vk, std::memory_order_relaxed);
    if (!g_aimToggleEnabled || vk <= 0 || !g_fnInputClaim) {
        return;
    }
    const int claimVk = (vk == VK_LCONTROL || vk == VK_RCONTROL) ? VK_CONTROL : vk;
    if (g_pcRequireAim) {
        const int keys[2] = { VK_RBUTTON, claimVk };
        g_inputClaimId = g_fnInputClaim(g_module, "M306FullAuto", keys, 2, "M306 Firing Mode (Aim+Key)");
    } else {
        const int keys[1] = { claimVk };
        g_inputClaimId = g_fnInputClaim(g_module, "M306FullAuto", keys, 1, "M306 Firing Mode");
    }
}

void loadIni() {
    if (g_iniPath[0] == L'\0') return;
    g_enabled = GetPrivateProfileIntW(L"M306FullAuto", L"Enabled", 1, g_iniPath) != 0;
    int preset = static_cast<int>(GetPrivateProfileIntW(L"M306FullAuto", L"RpmPreset", 2, g_iniPath));
    if (preset < 0 || preset >= kPresetCount) preset = 2;
    g_rpmPreset = preset;
    g_notify = GetPrivateProfileIntW(L"M306FullAuto", L"Notify", 1, g_iniPath) != 0;

    int nStyle = static_cast<int>(GetPrivateProfileIntW(L"M306FullAuto", L"NotifyStyle", 0, g_iniPath));
    if (nStyle < 0 || nStyle >= kNotifyStyleCount) nStyle = 0;
    g_notifyStyle = nStyle;

    g_aimToggleEnabled = GetPrivateProfileIntW(L"M306FullAuto", L"AimToggle", 1, g_iniPath) != 0;
    g_requireM306 = GetPrivateProfileIntW(L"M306FullAuto", L"RequireM306Equipped", 1, g_iniPath) != 0;
    g_pcRequireAim = GetPrivateProfileIntW(L"M306FullAuto", L"PcRequireAim", 1, g_iniPath) != 0;

    int keyPreset = static_cast<int>(GetPrivateProfileIntW(L"M306FullAuto", L"PcKeyPreset", 0, g_iniPath));
    if (keyPreset < 0 || keyPreset >= kPcKeyPresetCount) keyPreset = 0;
    g_pcKeyPreset = keyPreset;

    wchar_t customKeyBuf[32] = {};
    GetPrivateProfileStringW(L"M306FullAuto", L"PcCustomKey", L"0", customKeyBuf, 32, g_iniPath);
    long parsedVk = std::wcstol(customKeyBuf, nullptr, 0);
    g_pcCustomVk = (parsedVk > 0 && parsedVk <= 254) ? static_cast<int>(parsedVk) : 0;

    wchar_t delayBuf[64] = {};
    GetPrivateProfileStringW(L"M306FullAuto", L"CustomShotDelaySec", L"0.0", delayBuf, 64, g_iniPath);
    double parsed = std::wcstod(delayBuf, nullptr);
    if (std::isfinite(parsed) && parsed >= 0.01 && parsed <= 5.0) {
        g_customDelaySec = static_cast<float>(parsed);
    } else {
        g_customDelaySec = 0.0f;
    }
    g_watchedPcVk.store(activePcToggleVk(), std::memory_order_relaxed);
}

void saveIni() {
    if (g_iniPath[0] == L'\0') return;
    WritePrivateProfileStringW(L"M306FullAuto", L"Enabled", g_enabled ? L"1" : L"0", g_iniPath);
    wchar_t num[32];
    std::swprintf(num, 32, L"%d", g_rpmPreset);
    WritePrivateProfileStringW(L"M306FullAuto", L"RpmPreset", num, g_iniPath);
    if (g_customDelaySec <= 0.01f) {
        WritePrivateProfileStringW(L"M306FullAuto", L"CustomShotDelaySec", L"0.0", g_iniPath);
    }
    WritePrivateProfileStringW(L"M306FullAuto", L"Notify", g_notify ? L"1" : L"0", g_iniPath);
    std::swprintf(num, 32, L"%d", g_notifyStyle);
    WritePrivateProfileStringW(L"M306FullAuto", L"NotifyStyle", num, g_iniPath);
    WritePrivateProfileStringW(L"M306FullAuto", L"AimToggle", g_aimToggleEnabled ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"M306FullAuto", L"RequireM306Equipped", g_requireM306 ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"M306FullAuto", L"PcRequireAim", g_pcRequireAim ? L"1" : L"0", g_iniPath);
    std::swprintf(num, 32, L"%d", g_pcKeyPreset);
    WritePrivateProfileStringW(L"M306FullAuto", L"PcKeyPreset", num, g_iniPath);
}

bool resolveEngineFunctions() {
    if (g_fnGetWeaponInfo && g_fnTimingMapLookup && g_fnGetTimings) {
        return true;
    }

    int count = 0;
    void* getInfoPtr = patternFind(kSigGetWeaponInfo, &count);
    if (!getInfoPtr || count != 1) {
        if (!g_patternsFailedLogged) {
            logf("[M306FullAuto] ERROR: GetWeaponInfo signature failed (ptr=%p, count=%d, gameVer=%u)",
                 getInfoPtr, count, getGameVersion());
            g_patternsFailedLogged = true;
        }
        return false;
    }

    count = 0;
    uintptr_t callsite = reinterpret_cast<uintptr_t>(patternFind(kSigTimingCallsite, &count));
    if (!callsite || count != 1) {
        if (!g_patternsFailedLogged) {
            logf("[M306FullAuto] ERROR: TimingCallsite signature failed (ptr=%p, count=%d)",
                 reinterpret_cast<void*>(callsite), count);
            g_patternsFailedLogged = true;
        }
        return false;
    }

    uint8_t callBytes[5] = {};
    if (!memRead(reinterpret_cast<const void*>(callsite + 9), callBytes, sizeof(callBytes)) || callBytes[0] != 0xE8) {
        if (!g_patternsFailedLogged) {
            logf("[M306FullAuto] ERROR: Expected CALL rel32 at timing callsite+9");
            g_patternsFailedLogged = true;
        }
        return false;
    }
    int32_t rel1 = 0;
    std::memcpy(&rel1, callBytes + 1, sizeof(rel1));
    uintptr_t lookupAddr = (callsite + 14) + static_cast<int64_t>(rel1);

    uint8_t prologLookup[4] = {};
    if (!memRead(reinterpret_cast<const void*>(lookupAddr), prologLookup, sizeof(prologLookup)) ||
        prologLookup[0] != 0x56 || prologLookup[1] != 0x57 || prologLookup[2] != 0x53 || prologLookup[3] != 0x48) {
        if (!g_patternsFailedLogged) {
            logf("[M306FullAuto] ERROR: Unexpected TimingMapLookup prologue at %p", reinterpret_cast<void*>(lookupAddr));
            g_patternsFailedLogged = true;
        }
        return false;
    }

    uintptr_t getTimingsAddr = 0;
    uint8_t lookupWindow[0x90] = {};
    if (memRead(reinterpret_cast<const void*>(lookupAddr), lookupWindow, sizeof(lookupWindow))) {
        if (lookupWindow[0x6B] == 0xE8) {
            int32_t rel2 = 0;
            std::memcpy(&rel2, lookupWindow + 0x6C, sizeof(rel2));
            getTimingsAddr = (lookupAddr + 0x6B + 5) + static_cast<int64_t>(rel2);
        } else {
            for (size_t i = 0x50; i + 12 < sizeof(lookupWindow); ++i) {
                if (lookupWindow[i] == 0x8B && lookupWindow[i + 1] == 0x48 && lookupWindow[i + 2] == 0x0C &&
                    lookupWindow[i + 3] == 0x85 && lookupWindow[i + 4] == 0xC9 && lookupWindow[i + 5] == 0x74 &&
                    lookupWindow[i + 7] == 0xE8) {
                    int32_t rel2 = 0;
                    std::memcpy(&rel2, lookupWindow + i + 8, sizeof(rel2));
                    getTimingsAddr = (lookupAddr + i + 7 + 5) + static_cast<int64_t>(rel2);
                    break;
                }
            }
        }
    }

    uint8_t prologTimings[4] = {};
    if (!getTimingsAddr ||
        !memRead(reinterpret_cast<const void*>(getTimingsAddr), prologTimings, sizeof(prologTimings)) ||
        prologTimings[0] != 0x56 || prologTimings[1] != 0x48 || prologTimings[2] != 0x8B || prologTimings[3] != 0x05) {
        if (!g_patternsFailedLogged) {
            logf("[M306FullAuto] ERROR: Could not resolve GetWeaponControlGraphTimings (addr=%p)",
                 reinterpret_cast<void*>(getTimingsAddr));
            g_patternsFailedLogged = true;
        }
        return false;
    }

    g_fnGetWeaponInfo = reinterpret_cast<FnGetWeaponInfo>(getInfoPtr);
    g_fnTimingMapLookup = reinterpret_cast<FnTimingMapLookup>(lookupAddr);
    g_fnGetTimings = reinterpret_cast<FnGetControlGraphTimings>(getTimingsAddr);

    logf("[M306FullAuto] Resolved engine helpers: GetWeaponInfo=%p TimingMapLookup=%p GetTimings=%p (build=%u)",
         getInfoPtr, reinterpret_cast<void*>(lookupAddr), reinterpret_cast<void*>(getTimingsAddr), getGameVersion());
    return true;
}

float desiredDelaySec() {
    if (!g_enabled) {
        return g_origDelaySec;
    }
    if (g_customDelaySec > 0.01f && g_customDelaySec <= 5.0f) {
        return g_customDelaySec;
    }
    if (g_rpmPreset <= 0 || g_rpmPreset >= kPresetCount || kPresets[g_rpmPreset].delaySec <= 0.0f) {
        return g_origDelaySec;
    }
    return kPresets[g_rpmPreset].delaySec;
}

void* resolveShotDelayPtr() {
    if (!g_fnGetTimings || !g_fnTimingMapLookup) return nullptr;

    void* timingsObj = g_fnGetTimings(kTimingsM306);
    if (!timingsObj) return nullptr;

    uint32_t hashCheck = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(timingsObj) + 8, &hashCheck, sizeof(hashCheck)) ||
        hashCheck != kTimingsM306) {
        return nullptr;
    }

    void* timingVal = g_fnTimingMapLookup(timingsObj, kTimingKeyShotDelay);
    if (!timingVal) return nullptr;

    uintptr_t defaultEntry = 0;
    if (!memRead(reinterpret_cast<const uint8_t*>(timingVal) + 8, &defaultEntry, sizeof(defaultEntry)) ||
        defaultEntry == 0) {
        return nullptr;
    }

    return reinterpret_cast<void*>(defaultEntry + 4);
}

int findOrAddFlagTarget(void* ptr, uint32_t hash20, uint8_t curByte0, uint8_t curByte4) {
    for (int i = 0; i < g_targetCount; ++i) {
        if (g_targets[i].ptr == ptr) {
            return i;
        }
    }
    if (g_targetCount >= kMaxFlagTargets) {
        return -1;
    }
    int idx = g_targetCount++;
    g_targets[idx].ptr = ptr;
    g_targets[idx].hash20 = hash20;
    g_targets[idx].origByte0 = curByte0;
    g_targets[idx].origByte4 = curByte4;
    return idx;
}

void discoverWeaponTargets() {
    if (!g_fnGetWeaponInfo) return;

    for (int i = 0; i < kWeaponTargetCount; ++i) {
        const uint32_t qHash = kWeaponTargets[i].hash;
        void* obj = g_fnGetWeaponInfo(qHash);
        if (!obj) {
            ++g_nullTicks[i];
            if (!g_lookupNullLogged[i] && g_nullTicks[i] >= 10) {
                logf("[M306FullAuto] Lookup %s (0x%08X) -> NULL", kWeaponTargets[i].label, qHash);
                g_lookupNullLogged[i] = true;
            }
            continue;
        }

        uint32_t h08 = 0, h20 = 0, h24 = 0;
        uintptr_t p28 = 0;
        uint8_t b74 = 0, b78 = 0;
        const auto* base = reinterpret_cast<const uint8_t*>(obj);
        bool okRead = memRead(base + 0x08, &h08, 4) &&
                      memRead(base + kOffsetInfoNameHash, &h20, 4) &&
                      memRead(base + 0x24, &h24, 4) &&
                      memRead(base + kOffsetInfoParentPtr, &p28, sizeof(p28)) &&
                      memRead(base + kOffsetInfoFlagsByte0, &b74, 1) &&
                      memRead(base + kOffsetInfoFlagsByte4, &b78, 1);

        if (!okRead) {
            if (!g_lookupLogged[i]) {
                logf("[M306FullAuto] Lookup %s (0x%08X) -> %p (memRead failed)",
                     kWeaponTargets[i].label, qHash, obj);
                g_lookupLogged[i] = true;
            }
            continue;
        }

        uint32_t subH20 = 0;
        uint8_t subB74 = 0, subB78 = 0;
        bool subReadable = false;
        if (p28 >= 0x10000) {
            const auto* sub = reinterpret_cast<const uint8_t*>(p28);
            subReadable = memRead(sub + kOffsetInfoNameHash, &subH20, 4) &&
                          memRead(sub + kOffsetInfoFlagsByte0, &subB74, 1) &&
                          memRead(sub + kOffsetInfoFlagsByte4, &subB78, 1);
        }

        if (!g_lookupLogged[i]) {
            logf("[M306FullAuto] Lookup %s (0x%08X) -> ptr=%p [0x08]=0x%08X [0x20]=0x%08X [0x24]=0x%08X [0x28]=%p [0x74]=0x%02X [0x78]=0x%02X (sub20=0x%08X sub74=0x%02X sub78=0x%02X)",
                 kWeaponTargets[i].label, qHash, obj, h08, h20, h24,
                 reinterpret_cast<void*>(p28), b74, b78, subH20, subB74, subB78);
            g_lookupLogged[i] = true;
        }

        if (isKnownM306Hash(h20)) {
            findOrAddFlagTarget(obj, h20, b74, b78);
        }
        if (subReadable && isKnownM306Hash(subH20)) {
            findOrAddFlagTarget(reinterpret_cast<void*>(p28), subH20, subB74, subB78);
        }
    }
}

bool applyWeaponFlags(bool logAction) {
    discoverWeaponTargets();

    if (g_targetCount == 0) {
        if (logAction && !g_noTargetsWarned && g_lookupNullLogged[0]) {
            logf("[M306FullAuto] WARNING: No M306 CWeaponInfo targets resolved yet.");
            g_noTargetsWarned = true;
        }
        return false;
    }

    bool anyOk = false;
    for (int i = 0; i < g_targetCount; ++i) {
        PatchedFlagsTarget& t = g_targets[i];
        auto* pByte0 = reinterpret_cast<uint8_t*>(t.ptr) + kOffsetInfoFlagsByte0;
        auto* pByte4 = reinterpret_cast<uint8_t*>(t.ptr) + kOffsetInfoFlagsByte4;

        uint8_t curByte0 = 0, curByte4 = 0;
        if (!memRead(pByte0, &curByte0, 1) || !memRead(pByte4, &curByte4, 1)) {
            continue;
        }

        const uint8_t wantByte0 = g_enabled ? static_cast<uint8_t>(t.origByte0 | kFlagBitAutomatic) : t.origByte0;
        const uint8_t wantByte4 = g_enabled ? static_cast<uint8_t>(t.origByte4 & ~kFlagBitSemiAuto) : t.origByte4;

        if (curByte0 == wantByte0 && curByte4 == wantByte4) {
            anyOk = true;
            continue;
        }

        BOOL ok0 = (curByte0 == wantByte0) ? TRUE : memWrite(pByte0, &wantByte0, 1);
        BOOL ok4 = (curByte4 == wantByte4) ? TRUE : memWrite(pByte4, &wantByte4, 1);
        if (!ok0 || !ok4) {
            if (logAction) {
                MEMORY_BASIC_INFORMATION mbi{};
                VirtualQuery(pByte0, &mbi, sizeof(mbi));
                logf("[M306FullAuto] ERROR: memWrite failed on CWeaponInfo=%p (hash=0x%08X ok0=%d ok4=%d protect=0x%lX)",
                     t.ptr, t.hash20, ok0, ok4, static_cast<unsigned long>(mbi.Protect));
            }
            continue;
        }

        anyOk = true;
        if (logAction) {
            logf("[M306FullAuto] CWeaponInfo=%p (hash=0x%08X) flags updated: +0x74 0x%02X->0x%02X, +0x78 0x%02X->0x%02X (enabled=%d)",
                 t.ptr, t.hash20, curByte0, wantByte0, curByte4, wantByte4, g_enabled ? 1 : 0);
        }
    }
    return anyOk;
}

bool applyFireRate(bool logAction) {
    void* delayAddr = resolveShotDelayPtr();
    if (!delayAddr) return false;

    float curDelay = 0.0f;
    if (!memRead(delayAddr, &curDelay, sizeof(curDelay)) || !std::isfinite(curDelay) ||
        curDelay < 0.01f || curDelay > 5.0f) {
        return false;
    }

    if (!g_hasOrigDelay || g_lastDelayAddr != delayAddr) {
        g_lastDelayAddr = delayAddr;
        g_origDelaySec = curDelay;
        g_hasOrigDelay = true;
    }

    const float wantDelay = desiredDelaySec();
    if (std::fabs(curDelay - wantDelay) < 0.0001f) {
        return true;
    }

    if (!memWrite(delayAddr, &wantDelay, sizeof(wantDelay))) {
        if (logAction) {
            MEMORY_BASIC_INFORMATION mbi{};
            VirtualQuery(delayAddr, &mbi, sizeof(mbi));
            logf("[M306FullAuto] ERROR: memWrite failed on shotDelay=%p (protect=0x%lX)",
                 delayAddr, static_cast<unsigned long>(mbi.Protect));
        }
        return false;
    }

    if (logAction) {
        logf("[M306FullAuto] ShotDelay=%p updated: %.4fs -> %.4fs (~%d RPM)",
             delayAddr, curDelay, wantDelay, static_cast<int>(60.0f / wantDelay + 0.5f));
    }
    return true;
}

void applyAll(bool logAction) {
    if (!resolveEngineFunctions()) return;
    bool flagsOk = applyWeaponFlags(logAction);
    bool rateOk = applyFireRate(logAction);

    if (flagsOk && g_enabled && !g_notifiedActive) {
        g_notifiedActive = true;
        if (g_notify) {
            char msg[128];
            const float d = desiredDelaySec();
            const int rpm = d > 0.005f ? static_cast<int>(60.0f / d + 0.5f) : 316;
            if (!rateOk) {
                std::snprintf(msg, sizeof(msg), "Hillinger M306: Full-Auto Active");
            } else {
                std::snprintf(msg, sizeof(msg), "Hillinger M306: Full-Auto Active (%d RPM)", rpm);
            }
            showNotification(msg);
        }
    }
}

void onKeyEvent(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/, BOOL /*isExtended*/,
                BOOL /*isWithAlt*/, BOOL wasDownBefore, BOOL isUpNow) {
    if (isUpNow || wasDownBefore) return;
    const int watched = g_watchedPcVk.load(std::memory_order_relaxed);
    if (watched > 0 &&
        (static_cast<int>(key) == watched ||
         (watched == VK_LCONTROL && static_cast<int>(key) == VK_CONTROL))) {
        g_pcKeyHandlerEdge.store(true, std::memory_order_relaxed);
    }
}

bool safeKeyIsDown(int vk) {
    if (vk <= 0 || vk > 254) return false;
    resolveOptionalViceHookApis();
    if (g_fnKeyIsDown) {
        return g_fnKeyIsDown(vk) != FALSE;
    }
    if (!gameInView()) return false;
    using FnGetAsyncKeyState = SHORT (WINAPI*)(int);
    static const FnGetAsyncKeyState fnAsync = []() -> FnGetAsyncKeyState {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        return u32 ? reinterpret_cast<FnGetAsyncKeyState>(GetProcAddress(u32, "GetAsyncKeyState")) : nullptr;
    }();
    return fnAsync ? ((fnAsync(vk) & 0x8000) != 0) : false;
}

int currentDisplayRpm() {
    float d = g_customDelaySec;
    if (d <= 0.01f || d > 5.0f) {
        if (g_rpmPreset > 0 && g_rpmPreset < kPresetCount && kPresets[g_rpmPreset].delaySec > 0.0f) {
            d = kPresets[g_rpmPreset].delaySec;
        } else {
            d = g_origDelaySec > 0.01f ? g_origDelaySec : 0.19f;
        }
    }
    return d > 0.005f ? static_cast<int>(60.0f / d + 0.5f) : 316;
}

const char* currentPlatformHint() {
    const int padKind = getPadKind();
    if (padKind == VH_PAD_PLAYSTATION) return "PS L2+L3";
    if (padKind == VH_PAD_XBOX) return "Xbox LT+LS";
    if (padKind == VH_PAD_OTHER) return "Pad Aim+L3";
    return activePcKeyLabel();
}

void triggerModeBanner(bool isAuto, const char* msg, const char* hint) {
    const ULONGLONG now = GetTickCount64();
    g_bannerStartMs = now;
    g_bannerUntilMs = now + kBannerDurationMs;
    g_bannerAuto = isAuto;
    std::snprintf(g_bannerText, sizeof(g_bannerText), "%s", msg);
    std::snprintf(g_bannerHint, sizeof(g_bannerHint), "%s", hint ? hint : "");
}

void renderModeBannerFrame() {
    const ULONGLONG now = GetTickCount64();
    if (now >= g_bannerUntilMs || g_bannerText[0] == '\0') return;
    if (!gameInView()) return;

    const ULONGLONG remaining = g_bannerUntilMs - now;
    float alpha = 1.0f;
    if (remaining < 450u) {
        alpha = static_cast<float>(remaining) / 450.0f;
    }
    const uint32_t bgAlpha = static_cast<uint32_t>(alpha * 218.0f) & 0xFFu;
    const uint32_t fgAlpha = static_cast<uint32_t>(alpha * 255.0f) & 0xFFu;
    const uint32_t subAlpha = static_cast<uint32_t>(alpha * 185.0f) & 0xFFu;

    const uint32_t accentRgb = g_bannerAuto ? 0xF59E0B00u : 0x38BDF800u;
    const uint32_t bgRgba = 0x0E121800u | bgAlpha;
    const uint32_t accentRgba = accentRgb | fgAlpha;
    const uint32_t textRgba = 0xFFFFFF00u | fgAlpha;
    const uint32_t hintRgba = 0xCBD5E100u | subAlpha;

    const float textW = getTextWidth(g_bannerText, 0.021f);
    const float w = (textW > 0.02f ? textW : 0.20f) + 0.045f;
    const float h = 0.056f;
    const float x = 0.5f - (w * 0.5f);
    const float y = 0.80f;

    drawRect(x, y, w, h, bgRgba);
    drawRect(x, y, 0.0045f, h, accentRgba);
    drawText(g_bannerText, 0.5f, y + 0.008f, 0.021f, textRgba, 1);

    if (g_bannerHint[0] != '\0') {
        char sub[96];
        std::snprintf(sub, sizeof(sub), "Toggle: %s  |  PC: %s",
                      currentPlatformHint(), activePcKeyLabel());
        drawText(sub, 0.5f, y + 0.034f, 0.014f, hintRgba, 1);
    }
}

void notifyFireModeChanged(const char* sourceHint) {
    if (!g_notify) return;

    char msg[128];
    if (g_enabled) {
        std::snprintf(msg, sizeof(msg), "Hillinger M306: FULL-AUTO (%d RPM)", currentDisplayRpm());
    } else {
        std::snprintf(msg, sizeof(msg), "Hillinger M306: SINGLE (Semi-Auto)");
    }

    if (g_notifyStyle == NOTIFY_TOAST || g_notifyStyle == NOTIFY_BANNER_AND_TOAST) {
        showNotification(msg);
    }
    if (g_notifyStyle == NOTIFY_GAME_HUD) {
        resolveOptionalViceHookApis();
        if (g_fnHudNotice) {
            if (g_fnHudNoticeClear && g_lastHudNoticeId > 0) {
                g_fnHudNoticeClear(VH_NOTICE_TOAST, g_lastHudNoticeId);
            }
            g_lastHudNoticeId = g_fnHudNotice(VH_NOTICE_TOAST, msg, 2.5f);
            if (g_lastHudNoticeId <= 0) {
                showNotification(msg);
            }
        } else {
            showNotification(msg);
        }
    }
    if (g_notifyStyle == NOTIFY_BANNER || g_notifyStyle == NOTIFY_BANNER_AND_TOAST) {
        char bannerLine[128];
        if (g_enabled) {
            std::snprintf(bannerLine, sizeof(bannerLine), "M306 TMR  |  FULL-AUTO (%d RPM)", currentDisplayRpm());
        } else {
            std::snprintf(bannerLine, sizeof(bannerLine), "M306 TMR  |  SINGLE (SEMI-AUTO)");
        }
        triggerModeBanner(g_enabled, bannerLine, sourceHint);
    }
}

bool isGameplayInputReady() {
    if (!gameInView()) return false;
    resolveOptionalViceHookApis();
    if (g_fnGameState) {
        if ((g_fnGameState(nullptr) & kBlockedGameStates) != 0) {
            return false;
        }
    }
    const int playerIdx = PLAYER::GET_PLAYER_INDEX();
    if (!PLAYER::IS_PLAYER_PLAYING(playerIdx) || PLAYER::IS_PLAYER_DEAD(playerIdx)) {
        return false;
    }
    return true;
}

bool isHoldingM306(Ped me) {
    if (!me.valid()) return false;

    const Hash heldHash = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(me);
    if (isKnownM306Hash(heldHash)) {
        return true;
    }

    alignas(16) uint32_t curBuf0[4] = {};
    const BOOL ok0 = WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(curBuf0), 0, FALSE);
    const uint32_t cur0 = curBuf0[0];
    if (isKnownM306Hash(cur0)) {
        return true;
    }

    alignas(16) uint32_t curBuf1[4] = {};
    BOOL ok1 = FALSE;
    uint32_t cur1 = 0;
    if (!ok0 && cur0 == 0) {
        ok1 = WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(curBuf1), 1, FALSE);
        cur1 = curBuf1[0];
        if (isKnownM306Hash(cur1)) {
            return true;
        }
    }

    const Entity wepEnt = WEAPON::GET_CURRENT_PED_WEAPON_ENTITY_INDEX(me, 0);
    if (!g_weaponProbeLogged && (heldHash != 0 || cur0 != 0 || cur1 != 0 || wepEnt.valid())) {
        g_weaponProbeLogged = true;
        logf("[M306FullAuto] Weapon check sample: held=0x%08X cur0=%d:0x%08X cur1=%d:0x%08X wepEntValid=%d",
             heldHash, ok0 ? 1 : 0, cur0, ok1 ? 1 : 0, cur1, wepEnt.valid() ? 1 : 0);
    }

    const Hash unarmedHash = WEAPON::_GET_DEFAULT_UNARMED_WEAPON_HASH(me);
    auto isOtherWeapon = [&](uint32_t h) {
        return h != 0 && h != unarmedHash && h != 0xA2719263u && !isKnownM306Hash(h);
    };
    if (isOtherWeapon(heldHash) || isOtherWeapon(cur0) || isOtherWeapon(cur1)) {
        return false;
    }

    if (!wepEnt.valid()) {
        return false;
    }

    // Fallback when hash natives returned 0 despite an active weapon entity in hand:
    // verify via ViceHook pedAmmo record if available.
    resolveOptionalViceHookApis();
    if (g_fnPedAmmo) {
        VhAmmo ammo[16] = {};
        const int count = g_fnPedAmmo(me, ammo, 16);
        for (int i = 0; i < count && i < 16; ++i) {
            if (isKnownM306Hash(ammo[i].weapon)) {
                return true;
            }
        }
        if (count > 0) {
            return false;
        }
    }
    return false;
}

bool isPlayerAiming(Ped me, bool inVehicle, const VhPad* pad, bool hasPad) {
    const int playerIdx = PLAYER::GET_PLAYER_INDEX();
    if (PLAYER::IS_PLAYER_FREE_AIMING(playerIdx) ||
        CAM::IS_AIM_CAM_ACTIVE() ||
        CAM::IS_FIRST_PERSON_AIM_CAM_ACTIVE() ||
        PED::IS_PED_AIMING_FROM_COVER(me) != 0) {
        return true;
    }
    if (!inVehicle) {
        if (hasPad && pad && pad->leftTrigger >= 64) {
            return true;
        }
        if (safeKeyIsDown(VK_RBUTTON)) {
            return true;
        }
    }
    return false;
}

void applyFiringModeToggle(const char* sourceLabel) {
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastToggleMs < kToggleDebounceMs) return;
    g_lastToggleMs = now;

    g_enabled = !g_enabled;
    g_notifiedActive = true;
    if (g_menuPage > 0 && g_itemToggle >= 0) {
        menuItemSet(g_menuPage, g_itemToggle, g_enabled ? 1 : 0);
    }
    saveIni();
    applyAll(true);
    notifyFireModeChanged(sourceLabel);

    logf("[M306FullAuto] Firing mode switched via %s -> %s",
         sourceLabel, g_enabled ? "FULL-AUTO" : "SINGLE (Semi-Auto)");
}

void resetInputTrackers() {
    g_l3Pending = false;
    g_l3TriggerConsumed = false;
    g_prevL3Down = false;
    g_prevR3Down = false;
    g_prevPcKeyDown = false;
    g_pcKeyHandlerEdge.store(false, std::memory_order_relaxed);
}

void pollFireModeToggleFrame() {
    renderModeBannerFrame();

    if (!g_aimToggleEnabled) {
        resetInputTrackers();
        return;
    }

    if (!isGameplayInputReady()) {
        resetInputTrackers();
        return;
    }

    const Ped me = PLAYER::PLAYER_PED_ID();
    if (!me.valid()) {
        resetInputTrackers();
        return;
    }

    const bool hasM306 = g_requireM306 ? isHoldingM306(me) : true;
    const bool inVehicle = PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) != FALSE;

    VhPad pad = {};
    const bool hasPad = getPadState(&pad) != FALSE;
    const bool aiming = isPlayerAiming(me, inVehicle, &pad, hasPad);
    const ULONGLONG now = GetTickCount64();

    // 1. Controller path: Xbox (XInput) & PlayStation (SDL3 / DualSense / DualShock 4)
    if (hasPad) {
        const bool l3Down = (pad.buttons & kPadBtnLeftThumb) != 0;
        const bool r3Down = (pad.buttons & kPadBtnRightThumb) != 0;

        if (r3Down) {
            // R3 pressed (Zoom/Scope or L3+R3 Dead Eye): suppress fire-mode toggle cleanly
            g_r3CooldownUntilMs = now + kR3CooldownMs;
            if (g_l3Pending) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
            }
        } else if (g_prevR3Down) {
            g_r3CooldownUntilMs = now + kR3CooldownMs;
        }

        const bool r3Blocked = r3Down || now < g_r3CooldownUntilMs;

        if (l3Down && !g_prevL3Down) {
            // Rising edge on L3 / LS
            g_l3TriggerConsumed = false;
            if (aiming && hasM306 && !r3Blocked) {
                g_l3Pending = true;
                g_l3StartMs = now;
            }
        } else if (l3Down && g_l3Pending) {
            if (r3Blocked || !hasM306) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
            } else if ((now - g_l3StartMs) >= kL3ChordWaitMs) {
                g_l3Pending = false;
                g_l3TriggerConsumed = true;
                if (aiming) {
                    applyFiringModeToggle(getPadKind() == VH_PAD_PLAYSTATION ? "PS Aim+L3" :
                                          (getPadKind() == VH_PAD_XBOX ? "Xbox Aim+LS" : "Pad Aim+L3"));
                }
            }
        } else if (!l3Down && g_prevL3Down) {
            // Quick tap released before 120ms without R3 -> instant toggle on release!
            if (g_l3Pending && !g_l3TriggerConsumed && !r3Blocked && aiming && hasM306) {
                g_l3Pending = false;
                applyFiringModeToggle(getPadKind() == VH_PAD_PLAYSTATION ? "PS Aim+L3" :
                                      (getPadKind() == VH_PAD_XBOX ? "Xbox Aim+LS" : "Pad Aim+L3"));
            }
            g_l3Pending = false;
            g_l3TriggerConsumed = false;
        }

        g_prevL3Down = l3Down;
        g_prevR3Down = r3Down;
    } else {
        g_prevL3Down = false;
        g_prevR3Down = false;
        g_l3Pending = false;
        g_l3TriggerConsumed = false;
    }

    // 2. PC Keyboard & Mouse path (configurable hotkey, default RMB + B)
    const int pcVk = activePcToggleVk();
    const bool handlerEdge = g_pcKeyHandlerEdge.exchange(false, std::memory_order_relaxed);
    const bool pcDown = (pcVk > 0) && safeKeyIsDown(pcVk);
    const bool pollEdge = pcDown && !g_prevPcKeyDown;
    g_prevPcKeyDown = pcDown;

    if (pcVk > 0 && (handlerEdge || pollEdge)) {
        const bool aimOk = !g_pcRequireAim || aiming;
        if (aimOk && hasM306) {
            applyFiringModeToggle(g_pcRequireAim ? "PC Aim+Key" : "PC Key");
        }
    }
}

void onToggleEnabled(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_enabled = (value != 0);
    g_notifiedActive = true;
    saveIni();
    applyAll(true);
    notifyFireModeChanged("ViceMenu");
}

void onChoiceRpm(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kPresetCount) return;
    g_rpmPreset = value;
    g_customDelaySec = 0.0f;
    saveIni();
    applyAll(true);
    if (g_notify) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "M306 Fire Rate: %s", kPresets[g_rpmPreset].name);
        showNotification(msg);
    }
}

void onToggleAimShortcut(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_aimToggleEnabled = (value != 0);
    saveIni();
    refreshInputClaim();
    if (g_notify) {
        showNotification(g_aimToggleEnabled
                             ? "M306 Aim Fire-Mode Toggle: ON"
                             : "M306 Aim Fire-Mode Toggle: OFF");
    }
}

void onChoicePcKey(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kPcKeyPresetCount) return;
    g_pcKeyPreset = value;
    g_pcCustomVk = 0;
    saveIni();
    refreshInputClaim();
    if (g_notify) {
        char msg[128];
        std::snprintf(msg, sizeof(msg), "M306 PC Toggle Key: %s", kPcKeyPresets[g_pcKeyPreset].name);
        showNotification(msg);
    }
}

void onTogglePcRequireAim(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_pcRequireAim = (value != 0);
    saveIni();
    refreshInputClaim();
    if (g_notify) {
        showNotification(g_pcRequireAim
                             ? "M306 PC Mode: Aim + Key"
                             : "M306 PC Mode: Direct Key");
    }
}

void onChoiceNotifyStyle(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    if (value < 0 || value >= kNotifyStyleCount) return;
    g_notifyStyle = value;
    saveIni();
    notifyFireModeChanged("Preview");
}

void onToggleRequireM306(int /*page*/, int /*item*/, int value, void* /*ctx*/) {
    g_requireM306 = (value != 0);
    saveIni();
    if (g_notify) {
        showNotification(g_requireM306
                             ? "M306 Shortcut: Only When Holding M306"
                             : "M306 Shortcut: Any Weapon");
    }
}

void onInspectHeldWeapon(int /*page*/, int /*item*/, int /*value*/, void* /*ctx*/) {
    const Ped me = PLAYER::PLAYER_PED_ID();
    alignas(16) uint32_t wepOut[4] = {};
    BOOL ok = WEAPON::GET_CURRENT_PED_WEAPON(me, reinterpret_cast<Any>(wepOut), 0, TRUE);
    uint32_t wepHash = wepOut[0];
    if (!ok || !wepHash) {
        wepHash = WEAPON::_GET_PED_CURRENT_HELD_WEAPON(me);
    }

    void* info = (g_fnGetWeaponInfo && wepHash) ? g_fnGetWeaponInfo(wepHash) : nullptr;
    uint32_t h20 = 0, sub20 = 0;
    uintptr_t p28 = 0;
    uint8_t b74 = 0, b78 = 0, sb74 = 0, sb78 = 0;
    if (info) {
        const auto* p = reinterpret_cast<const uint8_t*>(info);
        memRead(p + kOffsetInfoNameHash, &h20, 4);
        memRead(p + kOffsetInfoParentPtr, &p28, sizeof(p28));
        memRead(p + kOffsetInfoFlagsByte0, &b74, 1);
        memRead(p + kOffsetInfoFlagsByte4, &b78, 1);
        if (p28 >= 0x10000) {
            const auto* s = reinterpret_cast<const uint8_t*>(p28);
            memRead(s + kOffsetInfoNameHash, &sub20, 4);
            memRead(s + kOffsetInfoFlagsByte0, &sb74, 1);
            memRead(s + kOffsetInfoFlagsByte4, &sb78, 1);
        }
    }

    char msg[200];
    std::snprintf(msg, sizeof(msg),
                  "Held=0x%08X info=%p [0x20]=0x%08X 74=0x%02X 78=0x%02X | sub20=0x%08X s74=0x%02X s78=0x%02X",
                  wepHash, info, h20, b74, b78, sub20, sb74, sb78);
    logf("[M306FullAuto] Inspect: %s", msg);
    showNotification(msg);
}

void setupMenu() {
    g_menuPage = menuPageAdd(g_module, "M306 TMR Full-Auto");
    if (g_menuPage <= 0) return;

    VhMenuItem toggleItem{};
    toggleItem.size = sizeof(VhMenuItem);
    toggleItem.kind = VH_ITEM_TOGGLE;
    toggleItem.label = "Full-Auto Mode";
    toggleItem.value = g_enabled ? 1 : 0;
    toggleItem.callback = onToggleEnabled;
    g_itemToggle = menuItemAdd(g_menuPage, &toggleItem);

    VhMenuItem rpmItem{};
    rpmItem.size = sizeof(VhMenuItem);
    rpmItem.kind = VH_ITEM_CHOICE;
    rpmItem.label = "Fire Rate (RPM)";
    rpmItem.options = "316 RPM (Stock)\n500 RPM\n650 RPM (Battle)\n700 RPM (Carbine)\n800 RPM\n750 RPM";
    rpmItem.value = g_rpmPreset;
    rpmItem.callback = onChoiceRpm;
    g_itemRpm = menuItemAdd(g_menuPage, &rpmItem);

    VhMenuItem aimToggleItem{};
    aimToggleItem.size = sizeof(VhMenuItem);
    aimToggleItem.kind = VH_ITEM_TOGGLE;
    aimToggleItem.label = "Aim + L3 / Key Toggle";
    aimToggleItem.value = g_aimToggleEnabled ? 1 : 0;
    aimToggleItem.callback = onToggleAimShortcut;
    g_itemAimToggle = menuItemAdd(g_menuPage, &aimToggleItem);

    VhMenuItem pcKeyItem{};
    pcKeyItem.size = sizeof(VhMenuItem);
    pcKeyItem.kind = VH_ITEM_CHOICE;
    pcKeyItem.label = "PC Toggle Key";
    pcKeyItem.options = "B\nV\nC\nMouse4 (X1)\nMouse5 (X2)\nMiddle Mouse\nLeft Ctrl\nOff";
    pcKeyItem.value = g_pcKeyPreset;
    pcKeyItem.callback = onChoicePcKey;
    g_itemPcKey = menuItemAdd(g_menuPage, &pcKeyItem);

    VhMenuItem pcAimItem{};
    pcAimItem.size = sizeof(VhMenuItem);
    pcAimItem.kind = VH_ITEM_TOGGLE;
    pcAimItem.label = "PC Require Aim (RMB)";
    pcAimItem.value = g_pcRequireAim ? 1 : 0;
    pcAimItem.callback = onTogglePcRequireAim;
    g_itemPcRequireAim = menuItemAdd(g_menuPage, &pcAimItem);

    VhMenuItem notifyStyleItem{};
    notifyStyleItem.size = sizeof(VhMenuItem);
    notifyStyleItem.kind = VH_ITEM_CHOICE;
    notifyStyleItem.label = "Notification Style";
    notifyStyleItem.options = "Corner Toast\nGame HUD Toast\nHUD Banner\nBanner + Toast";
    notifyStyleItem.value = g_notifyStyle;
    notifyStyleItem.callback = onChoiceNotifyStyle;
    g_itemNotifyStyle = menuItemAdd(g_menuPage, &notifyStyleItem);

    VhMenuItem reqM306Item{};
    reqM306Item.size = sizeof(VhMenuItem);
    reqM306Item.kind = VH_ITEM_TOGGLE;
    reqM306Item.label = "Only When Holding M306";
    reqM306Item.value = g_requireM306 ? 1 : 0;
    reqM306Item.callback = onToggleRequireM306;
    g_itemRequireM306 = menuItemAdd(g_menuPage, &reqM306Item);

    VhMenuItem inspectItem{};
    inspectItem.size = sizeof(VhMenuItem);
    inspectItem.kind = VH_ITEM_ACTION;
    inspectItem.label = "Inspect Held Weapon (Log)";
    inspectItem.callback = onInspectHeldWeapon;
    menuItemAdd(g_menuPage, &inspectItem);

    VhMenuItem infoCtrl{};
    infoCtrl.size = sizeof(VhMenuItem);
    infoCtrl.kind = VH_ITEM_INFO;
    infoCtrl.label = "Pad: LT/L2+L3 | PC: RMB+B (L3+R3=DeadEye)";
    menuItemAdd(g_menuPage, &infoCtrl);

    VhMenuItem infoWeapon{};
    infoWeapon.size = sizeof(VhMenuItem);
    infoWeapon.kind = VH_ITEM_INFO;
    infoWeapon.label = "Target: Hillinger M306 / TMR";
    menuItemAdd(g_menuPage, &infoWeapon);
}

void onUnload() {
    if (g_inputClaimId > 0 && g_fnInputRelease) {
        g_fnInputRelease(g_inputClaimId);
        g_inputClaimId = 0;
    }
    if (g_fnHudNoticeClear && g_lastHudNoticeId > 0) {
        g_fnHudNoticeClear(VH_NOTICE_TOAST, g_lastHudNoticeId);
        g_lastHudNoticeId = 0;
    }
    for (int i = 0; i < g_targetCount; ++i) {
        auto* pByte0 = reinterpret_cast<uint8_t*>(g_targets[i].ptr) + kOffsetInfoFlagsByte0;
        auto* pByte4 = reinterpret_cast<uint8_t*>(g_targets[i].ptr) + kOffsetInfoFlagsByte4;
        memWrite(pByte0, &g_targets[i].origByte0, 1);
        memWrite(pByte4, &g_targets[i].origByte4, 1);
    }
    if (g_hasOrigDelay && g_lastDelayAddr) {
        memWrite(g_lastDelayAddr, &g_origDelaySec, sizeof(g_origDelaySec));
    }
    logf("[M306FullAuto] Restored original M306 flags & timing on unload (targets=%d).", g_targetCount);
}

void scriptMain() {
    initIniPath();
    loadIni();
    resolveOptionalViceHookApis();
    setupMenu();
    refreshInputClaim();
    logf("[M306FullAuto] Script started (enabled=%d preset=%d customDelay=%.4f aimToggle=%d pcKey=%d reqM306=%d notifyStyle=%d)",
         g_enabled ? 1 : 0, g_rpmPreset, g_customDelaySec,
         g_aimToggleEnabled ? 1 : 0, activePcToggleVk(), g_requireM306 ? 1 : 0, g_notifyStyle);

    ULONGLONG lastApplyMs = 0;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (lastApplyMs == 0 || (now - lastApplyMs) >= 500u) {
            applyAll(true);
            lastApplyMs = now;
        }
        pollFireModeToggleFrame();
        WAIT(0);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        g_module = module;
        scriptRegister(module, scriptMain);
        keyboardHandlerRegister(onKeyEvent);
        unloadHandlerRegister(module, onUnload);
    } else if (reason == DLL_PROCESS_DETACH) {
        keyboardHandlerUnregister(onKeyEvent);
        scriptUnregister(module);
    }
    return TRUE;
}
