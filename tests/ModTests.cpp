#include "../ScottUnlock.cpp"
#include <array>
#include <cassert>
#include <sstream>

static float testAspect;
static float renderedLeft;
static float renderedRight;
static bool raiseRenderException;
static bool deactivated;
static bool raiseSpriteException;
static bool relayCalled;

static void TestRelayTarget(uintptr_t first, uintptr_t second) {
    assert(first == 123 && second == 321);
    relayCalled = true;
}

static float TestViewportAspect(const float*) { return testAspect; }
static void TestLevelCameraUpdate(uintptr_t, uint32_t) {}
static void TestLevelCameraDeactivate(uintptr_t) { deactivated = true; }

static void TestViewRender(uintptr_t view, uintptr_t list, uint32_t flags) {
    assert(list == 123 && flags == 0x0c);
    const uintptr_t camera = Read<uintptr_t>(Read<uintptr_t>(view + 0x68) + 8);
    renderedLeft = Read<float>(camera + 0xe0);
    renderedRight = Read<float>(camera + 0xe4);
    if (raiseRenderException) RaiseException(0xe0000001, 0, 0, nullptr);
}

static void TestDrawSprites(uintptr_t renderer, uintptr_t catalog) {
    assert(catalog == 321);
    renderedLeft = Read<float>(renderer + 0x1f4);
    renderedRight = Read<float>(renderer + 0x1fc);
    if (raiseSpriteException) RaiseException(0xe0000002, 0, 0, nullptr);
}

static void CheckSpriteException(uintptr_t renderer) {
    __try {
        DrawSpritesHook(renderer, 321);
        assert(false);
    } __except (GetExceptionCode() == 0xe0000002 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    }
}

static void CheckRenderException(uintptr_t view) {
    __try {
        ViewRenderHook(view, 123, 0x0c);
        assert(false);
    } __except (GetExceptionCode() == 0xe0000001 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    }
}

int main() {
    void* relay = AllocateCallRelay(reinterpret_cast<uintptr_t>(TestRelayTarget),
        reinterpret_cast<void*>(TestRelayTarget));
    assert(relay);
    const auto distance = reinterpret_cast<intptr_t>(relay) - reinterpret_cast<intptr_t>(TestRelayTarget);
    assert(distance >= INT32_MIN && distance <= INT32_MAX);
    MEMORY_BASIC_INFORMATION region{};
    assert(VirtualQuery(relay, &region, sizeof(region)) == sizeof(region));
    assert(region.Protect == PAGE_EXECUTE_READ);
    reinterpret_cast<DrawSpritesFn>(relay)(123, 321);
    assert(relayCalled);
    assert(VirtualFree(relay, 0, MEM_RELEASE));

    // The feature can run by itself, and missing/invalid settings stay off.
    std::istringstream ini("\xEF\xBB\xBF# settings\nUltraWide = 1\nDebug = 0\n");
    const auto settings = ReadSettings(ini);
    assert(settings.ultrawide && !settings.debug && !settings.skipIntro && !settings.mrChau);
    std::istringstream invalid("UltraWide = true\n");
    assert(!ReadSettings(invalid).ultrawide);
    std::istringstream disabledIni("UltraWide = 0\n");
    assert(!ReadSettings(disabledIni).ultrawide);
    std::istringstream missingIni("Debug = 1\n");
    assert(!ReadSettings(missingIni).ultrawide);

    // Point the engine aspect-ratio call at a stub; no game process is needed.
    gameBase = reinterpret_cast<uintptr_t>(TestViewportAspect) - 0x13ea640;
    originalLevelCameraUpdate = TestLevelCameraUpdate;
    originalLevelCameraDeactivate = TestLevelCameraDeactivate;
    originalViewRender = TestViewRender;
    originalDrawSprites = TestDrawSprites;
    alignas(16) std::array<unsigned char, 0x100> camera{};
    alignas(16) std::array<unsigned char, 0x100> view{};
    alignas(16) std::array<unsigned char, 0xc0> level{};
    alignas(16) std::array<unsigned char, 0x220> renderer{};
    uintptr_t handle[2] = {0, reinterpret_cast<uintptr_t>(camera.data())};
    *reinterpret_cast<uintptr_t*>(camera.data()) = gameBase + 0x1c4d608;
    auto bounds = reinterpret_cast<float*>(camera.data() + 0xe0);
    bounds[0] = 0.0f; bounds[1] = 384.0f; bounds[2] = 0.0f; bounds[3] = 216.0f;
    *reinterpret_cast<uintptr_t*>(view.data() + 0x68) = reinterpret_cast<uintptr_t>(handle);
    *reinterpret_cast<uint32_t*>(view.data() + 0xe0) = 3;
    *reinterpret_cast<uintptr_t*>(level.data() + 0x90) = reinterpret_cast<uintptr_t>(handle);
    const auto viewAddress = reinterpret_cast<uintptr_t>(view.data());
    const auto levelAddress = reinterpret_cast<uintptr_t>(level.data());
    const auto rendererAddress = reinterpret_cast<uintptr_t>(renderer.data());
    uintptr_t levelHandle[2] = {0, levelAddress};
    *reinterpret_cast<uintptr_t*>(renderer.data() + 0xe0) = reinterpret_cast<uintptr_t>(levelHandle);
    *reinterpret_cast<float*>(renderer.data() + 0x1f4) = 100.0f;
    *reinterpret_cast<float*>(renderer.data() + 0x1f8) = 216.0f;
    *reinterpret_cast<float*>(renderer.data() + 0x1fc) = 484.0f;
    *reinterpret_cast<float*>(renderer.data() + 0x200) = 0.0f;

    testAspect = 3440.0f / 1440.0f;
    ViewRenderHook(viewAddress, 123, 0x0c);
    assert(renderedLeft == 0.0f && renderedRight == 384.0f); // Unrelated view.
    LevelCameraUpdateHook(levelAddress, 1);
    ViewRenderHook(viewAddress, 123, 0x0c);
    assert(std::fabs(renderedLeft + 66.0f) < 0.001f);
    assert(std::fabs(renderedRight - 450.0f) < 0.001f);
    assert(bounds[0] == 0.0f && bounds[1] == 384.0f); // Restored after rendering.
    DrawSpritesHook(rendererAddress, 321);
    assert(std::fabs(renderedLeft - 34.0f) < 0.001f);
    assert(std::fabs(renderedRight - 550.0f) < 0.001f);
    assert(Read<float>(rendererAddress + 0x1f4) == 100.0f);
    assert(Read<float>(rendererAddress + 0x1fc) == 484.0f);
    raiseSpriteException = true;
    CheckSpriteException(rendererAddress);
    assert(Read<float>(rendererAddress + 0x1f4) == 100.0f);
    assert(Read<float>(rendererAddress + 0x1fc) == 484.0f);
    raiseSpriteException = false;

    raiseRenderException = true;
    CheckRenderException(viewAddress);
    assert(bounds[0] == 0.0f && bounds[1] == 384.0f); // Restored on engine exceptions too.
    raiseRenderException = false;
    testAspect = 16.0f / 9.0f;
    ViewRenderHook(viewAddress, 123, 0x0c);
    assert(renderedLeft == 0.0f && renderedRight == 384.0f);

    LevelCameraDeactivateHook(levelAddress);
    assert(deactivated && levelCameraHandle.load() == 0);
    testAspect = 32.0f / 9.0f;
    ViewRenderHook(viewAddress, 123, 0x0c);
    assert(renderedLeft == 0.0f && renderedRight == 384.0f); // No stale level camera.
}
