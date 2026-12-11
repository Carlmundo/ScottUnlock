#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include "winmm_exports.h"
#include "Ultrawide.h"

// PE metadata from the supported Steam executable identified in README.md.
static constexpr unsigned SupportedTimestamp = 0x6392F9B7u;
static constexpr unsigned SupportedImageSize = 0x1AD2C000u;
extern "C" { FARPROC winmmFunctions[WinmmExportCount]{}; }

// All engine addresses are RVAs for this executable.
// Input is polled inside the original menu-phase update, using its active object.
static HMODULE realWinmm;
static INIT_ONCE winmmOnce = INIT_ONCE_STATIC_INIT;
static uintptr_t gameBase;
using PhaseUpdateFn = uintptr_t (*)(uintptr_t, uint32_t);
static PhaseUpdateFn originalUpdate;
static bool buttonHeld[XUSER_MAX_COUNT];
static bool keyboardHeld;
static bool disabled;
using BootMenuUpdateFn = void (*)(uintptr_t);
static BootMenuUpdateFn originalBootMenuUpdate;
static bool skipIntroDisabled;
using GetStateFn = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);
static GetStateFn getControllerState;
using LevelCameraUpdateFn = void (*)(uintptr_t, uint32_t);
using LevelCameraDeactivateFn = void (*)(uintptr_t);
using ViewRenderFn = void (*)(uintptr_t, uintptr_t, uint32_t);
using DrawSpritesFn = void (*)(uintptr_t, uintptr_t);
static LevelCameraUpdateFn originalLevelCameraUpdate;
static LevelCameraDeactivateFn originalLevelCameraDeactivate;
static ViewRenderFn originalViewRender;
static DrawSpritesFn originalDrawSprites;
static std::atomic<uintptr_t> levelCameraHandle{};
static std::atomic<bool> ultrawideDisabled{};

static HMODULE LoadSystemLibrary(const wchar_t* name) {
    wchar_t path[MAX_PATH];
    const UINT length = GetSystemDirectoryW(path, MAX_PATH);
    if (!length || length >= MAX_PATH) return nullptr;
    if (wcscat_s(path, L"\\") || wcscat_s(path, name)) return nullptr;
    return LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

static BOOL CALLBACK ResolveWinmm(PINIT_ONCE, PVOID, PVOID*) {
    realWinmm = LoadSystemLibrary(L"winmm.dll");
    if (!realWinmm) return FALSE;
    for (size_t i = 0; i < WinmmExportCount; ++i) {
        const auto& entry = WinmmExports[i];
        winmmFunctions[i] = GetProcAddress(realWinmm,
            entry.name ? entry.name : MAKEINTRESOURCEA(entry.ordinal));
        if (!winmmFunctions[i]) return FALSE;
    }
    return TRUE;
}

extern "C" FARPROC ResolveWinmmExport(unsigned index) {
    if (index >= WinmmExportCount ||
        !InitOnceExecuteOnce(&winmmOnce, ResolveWinmm, nullptr, nullptr)) {
        // Returning to a caller with a fabricated multimedia result is unsafe.
        RaiseFailFastException(nullptr, nullptr, 0);
    }
    return winmmFunctions[index];
}

template<typename T>
static T Read(uintptr_t address) {
    return *reinterpret_cast<const T*>(address);
}

static void LevelCameraUpdateHook(uintptr_t camera, uint32_t flags) {
    originalLevelCameraUpdate(camera, flags);
    if ((flags & 3) == 0 || ultrawideDisabled.load()) return;
    __try {
        // LevelCamera's strong dependency identifies the gameplay camera. Other
        // orthographic cameras belong to menus, overlays and secondary views.
        levelCameraHandle.store(Read<uintptr_t>(camera + 0x90));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ultrawideDisabled.store(true);
    }
}

static void LevelCameraDeactivateHook(uintptr_t camera) {
    __try {
        uintptr_t expected = Read<uintptr_t>(camera + 0x90);
        levelCameraHandle.compare_exchange_strong(expected, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ultrawideDisabled.store(true);
    }
    originalLevelCameraDeactivate(camera);
}

static void ViewRenderHook(uintptr_t view, uintptr_t renderList, uint32_t flags) {
    uintptr_t camera = 0;
    float originalLeft = 0.0f;
    float originalRight = 0.0f;
    bool widened = false;
    if ((flags & 0x0c) != 0 && !ultrawideDisabled.load()) {
        __try {
            const uintptr_t handle = Read<uintptr_t>(view + 0x68);
            if (handle && handle == levelCameraHandle.load()) {
                camera = Read<uintptr_t>(handle + 8);
                if (camera && Read<uintptr_t>(camera) == gameBase + 0x1c4d608 &&
                    Read<uint32_t>(view + 0xe0) == 3) {
                    // Use the engine's current viewport/render-target dimensions,
                    // so resolution changes do not need a restart or a fixed ratio.
                    using ViewportAspectFn = float (*)(const float*);
                    const auto viewportAspect = reinterpret_cast<ViewportAspectFn>(gameBase + 0x13ea640);
                    const float aspect = viewportAspect(reinterpret_cast<const float*>(view + 0xd0));
                    originalLeft = Read<float>(camera + 0xe0);
                    originalRight = Read<float>(camera + 0xe4);
                    float left = originalLeft;
                    float right = originalRight;
                    widened = WidenCamera(aspect, Read<float>(camera + 0xe8),
                        Read<float>(camera + 0xec), left, right);
                    if (widened) {
                        *reinterpret_cast<float*>(camera + 0xe0) = left;
                        *reinterpret_cast<float*>(camera + 0xe4) = right;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ultrawideDisabled.store(true);
        }
    }
    // Keep the original camera bounds outside rendering: camera tracking,
    // encounter triggers and gameplay continue to use the authored 16:9 view.
    __try {
        originalViewRender(view, renderList, flags);
    } __finally {
        if (widened) {
            *reinterpret_cast<float*>(camera + 0xe0) = originalLeft;
            *reinterpret_cast<float*>(camera + 0xe4) = originalRight;
        }
    }
}

static void DrawSpritesHook(uintptr_t renderer, uintptr_t catalog) {
    float originalLeft = 0.0f;
    float originalRight = 0.0f;
    bool widened = false;
    if (!ultrawideDisabled.load()) {
        __try {
            const uintptr_t levelHandle = Read<uintptr_t>(renderer + 0xe0);
            const uintptr_t level = levelHandle ? Read<uintptr_t>(levelHandle + 8) : 0;
            const uintptr_t cameraHandle = levelCameraHandle.load();
            if (level && cameraHandle && Read<uintptr_t>(level + 0x90) == cameraHandle) {
                using ViewportAspectFn = float (*)(const float*);
                const auto viewportAspect = reinterpret_cast<ViewportAspectFn>(gameBase + 0x13ea640);
                const float viewport[] = {0.0f, 1.0f, 0.0f, 1.0f};
                originalLeft = Read<float>(renderer + 0x1f4);
                originalRight = Read<float>(renderer + 0x1fc);
                float left = originalLeft;
                float right = originalRight;
                widened = WidenCamera(viewportAspect(viewport), Read<float>(renderer + 0x200),
                    Read<float>(renderer + 0x1f8), left, right);
                if (widened) {
                    *reinterpret_cast<float*>(renderer + 0x1f4) = left;
                    *reinterpret_cast<float*>(renderer + 0x1fc) = right;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ultrawideDisabled.store(true);
        }
    }
    __try {
        originalDrawSprites(renderer, catalog);
    } __finally {
        if (widened) {
            *reinterpret_cast<float*>(renderer + 0x1f4) = originalLeft;
            *reinterpret_cast<float*>(renderer + 0x1fc) = originalRight;
        }
    }
}

static void* AllocateCallRelay(uintptr_t callEnd, void* destination) {
    // A nearby tail-jump relay lets us redirect one relative CALL without
    // relocating engine instructions or changing the function's unwind data.
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const uintptr_t granularity = info.dwAllocationGranularity;
    constexpr uintptr_t reach = INT32_MAX;
    const uintptr_t minimum = callEnd > reach ? callEnd - reach : 0;
    const uintptr_t maximum = callEnd + reach;
    uintptr_t address = (minimum + granularity - 1) & ~(granularity - 1);
    while (address < maximum) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region))) break;
        const uintptr_t end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
        if (region.State == MEM_FREE && end - address >= granularity) {
            auto relay = static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(address),
                granularity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
            if (relay) {
                const unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
                memcpy(relay, jump, sizeof(jump));
                memcpy(relay + sizeof(jump), &destination, sizeof(destination));
                DWORD ignored;
                if (VirtualProtect(relay, granularity, PAGE_EXECUTE_READ, &ignored)) {
                    FlushInstructionCache(GetCurrentProcess(), relay, 14);
                    return relay;
                }
                VirtualFree(relay, 0, MEM_RELEASE);
                return nullptr;
            }
            address += granularity;
        } else {
            address = (end + granularity - 1) & ~(granularity - 1);
        }
    }
    return nullptr;
}

static void InstallUltrawide() {
    // Validate the slots and draw call before installing any part of the feature.
    struct Hook {
        uintptr_t slot;
        uintptr_t original;
        void* replacement;
    };
    const Hook hooks[] = {
        {0x1c0c148 + 13 * sizeof(void*), 0x1259710, reinterpret_cast<void*>(LevelCameraUpdateHook)},
        {0x1c0c148 + 7 * sizeof(void*), 0x1259a70, reinterpret_cast<void*>(LevelCameraDeactivateHook)},
        {0x1c4f550 + 14 * sizeof(void*), 0x13e9940, reinterpret_cast<void*>(ViewRenderHook)},
    };
    for (const auto& hook : hooks) {
        if (Read<uintptr_t>(gameBase + hook.slot) != gameBase + hook.original) return;
    }
    constexpr uintptr_t drawCall = 0x11f2057;
    constexpr int32_t originalDisplacement = static_cast<int32_t>(0x188600 - (drawCall + 5));
    if (Read<uint8_t>(gameBase + drawCall) != 0xe8 ||
        Read<int32_t>(gameBase + drawCall + 1) != originalDisplacement) return;
    void* relay = AllocateCallRelay(gameBase + drawCall + 5, reinterpret_cast<void*>(DrawSpritesHook));
    if (!relay) return;
    originalLevelCameraUpdate = reinterpret_cast<LevelCameraUpdateFn>(gameBase + 0x1259710);
    originalLevelCameraDeactivate = reinterpret_cast<LevelCameraDeactivateFn>(gameBase + 0x1259a70);
    originalViewRender = reinterpret_cast<ViewRenderFn>(gameBase + 0x13e9940);
    originalDrawSprites = reinterpret_cast<DrawSpritesFn>(gameBase + 0x188600);
    for (const auto& hook : hooks) {
        auto slot = reinterpret_cast<void* volatile*>(gameBase + hook.slot);
        DWORD protection;
        if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), PAGE_READWRITE, &protection)) {
            ultrawideDisabled.store(true);
            VirtualFree(relay, 0, MEM_RELEASE);
            return;
        }
        void* expected = reinterpret_cast<void*>(gameBase + hook.original);
        const bool installed = InterlockedCompareExchangePointer(slot, hook.replacement, expected) == expected;
        DWORD ignored;
        const bool restored = VirtualProtect(const_cast<void**>(slot), sizeof(void*), protection, &ignored) != FALSE;
        if (!installed || !restored) {
            ultrawideDisabled.store(true);
            VirtualFree(relay, 0, MEM_RELEASE);
            return;
        }
    }
    // The CALL's four-byte displacement is aligned, so other threads cannot
    // observe a partially written target. Preserve the original CALL opcode.
    auto operand = reinterpret_cast<volatile LONG*>(gameBase + drawCall + 1);
    const LONG displacement = static_cast<LONG>(reinterpret_cast<uintptr_t>(relay) -
        (gameBase + drawCall + 5));
    DWORD protection;
    if (!VirtualProtect(const_cast<LONG*>(operand), sizeof(LONG), PAGE_EXECUTE_READWRITE, &protection)) {
        ultrawideDisabled.store(true);
        VirtualFree(relay, 0, MEM_RELEASE);
        return;
    }
    const bool installed = InterlockedCompareExchange(operand, displacement, originalDisplacement) == originalDisplacement;
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(gameBase + drawCall), 5);
    DWORD ignored;
    const bool restored = VirtualProtect(const_cast<LONG*>(operand), sizeof(LONG), protection, &ignored) != FALSE;
    if (!installed) VirtualFree(relay, 0, MEM_RELEASE);
    if (!installed || !restored) ultrawideDisabled.store(true);
}

static void OpenDebugMenu(uintptr_t phase, DWORD controller) {
    using InternNameFn = uint32_t (*)(const char*);
    const auto internName = reinterpret_cast<InternNameFn>(gameBase + 0x1471cb0);
    const uint32_t name = internName("DebugMenuMovie");
    if (Read<uint32_t>(phase + 0xa0) == name) return;
    using PushMenuFn = bool (*)(uintptr_t, const uint32_t*, DWORD, unsigned);
    const auto pushMenu = reinterpret_cast<PushMenuFn>(gameBase + 0x123ecf0);
    pushMenu(phase, &name, controller, 0);
}

static void PollInput(uintptr_t phase) {
    if (disabled) return;
    DWORD foregroundProcess = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foregroundProcess);
    if (foregroundProcess != GetCurrentProcessId()) {
        // Require a released button when returning to the game.
        for (bool& held : buttonHeld) held = true;
        keyboardHeld = true;
        return;
    }
    __try {
        const bool keyboardPressed = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
            (GetAsyncKeyState('D') & 0x8000) != 0;
        const bool keyboardClicked = keyboardPressed && !keyboardHeld;
        keyboardHeld = keyboardPressed;
        if (keyboardClicked) OpenDebugMenu(phase, 0); // Player 1 uses slot zero.
        for (DWORD index = 0; index < XUSER_MAX_COUNT; ++index) {
            XINPUT_STATE state{};
            const bool pressed = getControllerState(index, &state) == ERROR_SUCCESS &&
                (state.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
            const bool clicked = pressed && !buttonHeld[index];
            buttonHeld[index] = pressed;
            if (clicked) OpenDebugMenu(phase, index);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        disabled = true;
    }
}

static uintptr_t PhaseUpdateHook(uintptr_t phase, uint32_t flags) {
    const uintptr_t result = originalUpdate(phase, flags);
    if ((flags & 3) != 0) PollInput(phase);
    return result;
}

static void BootMenuUpdateHook(uintptr_t menu) {
    if (!skipIntroDisabled) {
        __try {
            if ((Read<uint8_t>(menu + 0x38) & 1) != 0) {
                const uintptr_t handle = Read<uintptr_t>(menu + 0x78);
                const uintptr_t phase = handle ? Read<uintptr_t>(handle + 8) : 0;
                if (phase) {
                    using FindMovieFn = uintptr_t (*)(uintptr_t, const uint32_t*);
                    const auto findMovie = reinterpret_cast<FindMovieFn>(gameBase + 0x123e7d0);
                    const uintptr_t movie = findMovie(phase,
                        reinterpret_cast<const uint32_t*>(phase + 0xa0));
                    if (movie) {
                        // FlashMenuBootup checks the movie's Finished flag, then
                        // advances to TitleScreen when its remaining sequence is empty.
                        *reinterpret_cast<uintptr_t*>(menu + 0x158) = 0;
                        *reinterpret_cast<uint8_t*>(movie + 0x270) = 1;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            skipIntroDisabled = true;
        }
    }
    originalBootMenuUpdate(menu);
}

static void InstallSkipIntro() {
    const unsigned char signature[] = {0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0xf6, 0x41, 0x38, 0x01};
    if (memcmp(reinterpret_cast<void*>(gameBase + 0x123bed0),
               signature, sizeof(signature)) != 0) return;
    auto slot = reinterpret_cast<void* volatile*>(gameBase + 0x1bfbf40 + 12 * sizeof(void*));
    originalBootMenuUpdate = reinterpret_cast<BootMenuUpdateFn>(gameBase + 0x123bed0);
    DWORD protection;
    if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), PAGE_READWRITE, &protection)) return;
    InterlockedCompareExchangePointer(slot, reinterpret_cast<void*>(BootMenuUpdateHook),
        reinterpret_cast<void*>(originalBootMenuUpdate));
    DWORD ignored;
    if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), protection, &ignored)) {
        skipIntroDisabled = true;
    }
}

static uintptr_t MrChauStateHook(uintptr_t) {
    __try {
        const uintptr_t networkPhase = Read<uintptr_t>(gameBase + 0x22f9548);
        if (!networkPhase || Read<uint8_t>(networkPhase + 0xe0) == 0) {
            // Select the existing Chau-spawn state instead of the eligibility/RNG
            // state. The game still places the icon and handles the fight itself.
            return gameBase + 0x11bd0b0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Fall back to the original state if the network state cannot be read.
    }
    return gameBase + 0x11bcc00;
}

static void InstallMrChau() {
    const unsigned char signature[] = {0x48, 0x8d, 0x05, 0xb9, 0xa7, 0x04, 0x01, 0xc3};
    if (memcmp(reinterpret_cast<void*>(gameBase + 0x172440),
               signature, sizeof(signature)) != 0) return;
    auto slot = reinterpret_cast<void* volatile*>(gameBase + 0x1c1e090 + 22 * sizeof(void*));
    DWORD protection;
    if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), PAGE_READWRITE, &protection)) return;
    InterlockedCompareExchangePointer(slot, reinterpret_cast<void*>(MrChauStateHook),
        reinterpret_cast<void*>(gameBase + 0x172440));
    DWORD ignored;
    VirtualProtect(const_cast<void**>(slot), sizeof(void*), protection, &ignored);
}

static bool MatchesExecutable() {
    const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(gameBase);
    const auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(gameBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.TimeDateStamp != SupportedTimestamp ||
        nt->OptionalHeader.SizeOfImage != SupportedImageSize) return false;
    const unsigned char pushSignature[] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18};
    return memcmp(reinterpret_cast<void*>(gameBase + 0x123ecf0),
                  pushSignature, sizeof(pushSignature)) == 0;
}

static std::string_view TrimIniWhitespace(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

struct Settings {
    bool debug = false;
    bool skipIntro = false;
    bool mrChau = false;
    bool ultrawide = false;
};

static Settings ReadSettings(std::istream& ini) {
    Settings settings;
    if (ini.peek() == 0xEF) {
        char bom[3];
        if (!ini.read(bom, sizeof(bom)) || std::memcmp(bom, "\xEF\xBB\xBF", 3) != 0) return settings;
    }
    std::string line;
    while (std::getline(ini, line)) {
        const auto entry = TrimIniWhitespace(line);
        if (entry.empty() || entry.front() == ';' || entry.front() == '#') continue;
        if (entry.front() == '[') break; // Settings are top-level entries.
        const auto equals = entry.find('=');
        if (equals == entry.npos) continue;
        const auto key = TrimIniWhitespace(entry.substr(0, equals));
        const bool enabled = TrimIniWhitespace(entry.substr(equals + 1)) == "1";
        if (key == "Debug") settings.debug = enabled;
        else if (key == "SkipIntro") settings.skipIntro = enabled;
        else if (key == "MrChau") settings.mrChau = enabled;
        else if (key == "UltraWide") settings.ultrawide = enabled;
    }
    return settings;
}

static Settings LoadSettings(HMODULE instance) {
    wchar_t dllPath[MAX_PATH];
    const DWORD length = GetModuleFileNameW(instance, dllPath, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    const auto directory = std::filesystem::path(dllPath).parent_path();
    std::ifstream ini(directory / L"ScottUnlock.ini");
    return ReadSettings(ini);
}

static DWORD WINAPI StartMod(void* module) {
    const auto settings = LoadSettings(static_cast<HMODULE>(module));
    if (!settings.debug && !settings.skipIntro && !settings.mrChau && !settings.ultrawide) return 0;
    gameBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!MatchesExecutable()) return 0;
    if (settings.skipIntro) InstallSkipIntro();
    if (settings.mrChau) InstallMrChau();
    if (settings.ultrawide) InstallUltrawide();
    if (!settings.debug) return 0;
    const auto inputLibrary = LoadSystemLibrary(L"xinput1_4.dll");
    getControllerState = inputLibrary
        ? reinterpret_cast<GetStateFn>(GetProcAddress(inputLibrary, "XInputGetState")) : nullptr;
    if (!getControllerState) return 0;
    auto slot = reinterpret_cast<void* volatile*>(gameBase + 0x1c29c30 + 13 * sizeof(void*));
    originalUpdate = reinterpret_cast<PhaseUpdateFn>(gameBase + 0x123f280);
    DWORD protection;
    if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), PAGE_READWRITE, &protection)) {
        return 0;
    }
    void* expected = reinterpret_cast<void*>(originalUpdate);
    InterlockedCompareExchangePointer(slot,
        reinterpret_cast<void*>(PhaseUpdateHook), expected);
    DWORD ignored;
    if (!VirtualProtect(const_cast<void**>(slot), sizeof(void*), protection, &ignored)) {
        disabled = true;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t executable[MAX_PATH]{};
        if (!GetModuleFileNameW(nullptr, executable, MAX_PATH)) return TRUE;
        const wchar_t* filename = wcsrchr(executable, L'\\');
        if (!filename || _wcsicmp(filename + 1, L"Scott.exe")) return TRUE;
        // The worker starts after loader initialization. DllMain never waits for it.
        HANDLE worker = CreateThread(nullptr, 0, StartMod, instance, 0, nullptr);
        if (worker) CloseHandle(worker);
    }
    return TRUE;
}
