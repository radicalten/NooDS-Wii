/*
    Copyright (C) 2026 radicalten

    This file is part of NooDS-Wii.

    NooDS-Wii is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS-Wii is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS-Wii. If not, see <https://www.gnu.org/licenses/>.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <fat.h>
#include <malloc.h>
#include <time.h>
#include <stdarg.h>
#include <new>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>
#include <array>
#include <string>
#include <algorithm>

#include "wii_video.h"
#include "wii_audio.h"
#include "core.h"

#include "settings.h"

#include "console_ui.h"
#include "mic.h"
#include "overlay.h"
#if NOODS_LIBWIIINPUT
#include <input_wii.h>
#endif
#if NOODS_LIBWIIUPDATE
#include <wiiupdate.h>
#endif

// Browser build: ignore test-harness autoboot files and ROM fallbacks on SD.
// Regular regression builds leave this off so G2/G3 continue to auto-run.
#ifndef NOODS_FORCE_BROWSER
#define NOODS_FORCE_BROWSER 0
#endif
#ifndef NOODS_LIBWIIINPUT
#define NOODS_LIBWIIINPUT 0   // quatric/libwiiinput instead of the in-tree WPAD/PAD polling
#endif
#ifndef NOODS_LIBWIIUPDATE
#define NOODS_LIBWIIUPDATE 0  // quatric/libwiiupdate GitHub update check
#endif
#ifndef NOODS_UPDATE_OWNER
#define NOODS_UPDATE_OWNER "quatric"
#endif
#ifndef NOODS_UPDATE_REPO
#define NOODS_UPDATE_REPO "NooDS-Wii"
#endif
#ifndef NOODS_APP_VERSION
#define NOODS_APP_VERSION "0.0.0"
#endif
#ifndef NOODS_G2_SCRIPTED_INPUT
#define NOODS_G2_SCRIPTED_INPUT 0
#endif
#ifndef NOODS_FULL_RAM_DUMP
#define NOODS_FULL_RAM_DUMP 0
#endif
#ifndef NOODS_TEST_FAST
#define NOODS_TEST_FAST 0
#endif

#include "wii_os.h"

#define EMULATION_STACK_SIZE (256 * 1024)
#define AUDIO_STACK_SIZE     (64 * 1024)

static u8 *mem2_free_ptr = nullptr;
static u8 *mem2_max_limit = nullptr;

static KThread emulatorThread;
static KThread audioThread;
static u8 *emulatorThreadStack = nullptr;
static u8 *audioThreadStack = nullptr;

static KThread *g_emulatorThreadHandle = nullptr;

void InitializeMem2Arena()
{
    // libogc2 lets malloc/memalign/free use MEM1 and MEM2 (_sbrk_r)
    // while leaving Arena2Hi available for WPAD_Init() Bluetooth HCI & USBStorage.
}

#if NOODS_MODEL_COUNTERS
namespace ModelCounters {
struct Region {
    const char *name;
    const void *start;
    uint32_t size;
    const void *caller;
};
static Region s_regions[192];
static unsigned s_regionCount;

void noteRegion(const char *name, const void *start, size_t size, const void *caller)
{
    if (s_regionCount < 192) s_regions[s_regionCount++] = {name, start, (uint32_t)size, caller};
}

void printRegions(FILE *f)
{
    for (unsigned i = 0; i < s_regionCount; i++)
        fprintf(f, "MODEL_REGION name=%s start=%08X size=%u caller=%08X\n", s_regions[i].name,
                (unsigned)(uintptr_t)s_regions[i].start, (unsigned)s_regions[i].size,
                (unsigned)(uintptr_t)s_regions[i].caller);
}
} // namespace ModelCounters
#endif

void *Noods_MEM2_Alloc(size_t size)
{
    if (size == 0) return nullptr;
    void *const block = memalign(32, (size + 31u) & ~31u);
#if NOODS_MODEL_COUNTERS
    if (size >= 16384) ModelCounters::noteRegion("alloc", block, size, __builtin_return_address(0));
#endif
    return block;
}

void Noods_MEM2_Free(void *ptr)
{
    free(ptr);
}

// libogc2 hands all of MEM1 to malloc before main when this is 1 or more, which leaves nothing for
// the shared JIT arena. Start at 0, then main sets it to 1: malloc then takes MEM1 as it needs it
// and moves on to MEM2.
extern "C" {
u32 MALLOC_MEM2 = 0;
}

#if NOODS_ALLOC_TRACE
extern "C" void *__real_malloc(size_t);
extern "C" void *__real_memalign(size_t, size_t);
struct AllocRec {
    uint32_t size;
    uint32_t caller;
};
__attribute__((used)) AllocRec g_allocRec[96];
__attribute__((used)) volatile uint32_t g_allocRecN;
static inline void allocNote(size_t n, void *caller)
{
    if (n >= 65536u && g_allocRecN < 96u) {
        g_allocRec[g_allocRecN].size = (uint32_t)n;
        g_allocRec[g_allocRecN].caller = (uint32_t)(uintptr_t)caller;
        g_allocRecN = g_allocRecN + 1;
    }
}
extern "C" void *__wrap_malloc(size_t n)
{
    allocNote(n, __builtin_return_address(0));
    return __real_malloc(n);
}
extern "C" void *__wrap_memalign(size_t a, size_t n)
{
    allocNote(n, __builtin_return_address(0));
    return __real_memalign(a, n);
}
#endif
__attribute__((used)) volatile uint32_t g_ms[10];
static void msMark(int i)
{
    struct mallinfo mi = mallinfo();
    g_ms[i] = (uint32_t)((uintptr_t)SYS_GetArena2Hi() - (uintptr_t)SYS_GetArena2Lo());
    g_ms[i + 5] = (uint32_t)mi.fordblks;
}
__attribute__((used)) volatile uint32_t g_setGx3D, g_setThr3D, g_setHi3D;
volatile uint32_t g_a2Hi, g_a2Lo, g_a1Hi, g_a1Lo, g_heapUsed, g_heapArena, g_heapFree, g_a2Free;
char g_oomWhat[48];
volatile uint32_t g_oomReq;
volatile uint32_t g_oomA1;
volatile uint32_t g_oomA2;
[[noreturn]] void Noods_FatalOom(const char *what, size_t reqBytes)
{
    if (what) {
        strncpy(g_oomWhat, what, sizeof(g_oomWhat) - 1);
    }
    g_oomReq = (uint32_t)reqBytes;
    g_oomA1 = (uint32_t)((uintptr_t)SYS_GetArena1Hi() - (uintptr_t)SYS_GetArena1Lo());
    g_oomA2 = (uint32_t)((uintptr_t)SYS_GetArena2Hi() - (uintptr_t)SYS_GetArena2Lo());
    const uintptr_t a1lo = (uintptr_t)SYS_GetArena1Lo();
    const uintptr_t a1hi = (uintptr_t)SYS_GetArena1Hi();
    const uintptr_t a2lo = (uintptr_t)SYS_GetArena2Lo();
    const uintptr_t a2hi = (uintptr_t)SYS_GetArena2Hi();
    const size_t a1Free = (a1hi > a1lo) ? (size_t)(a1hi - a1lo) : 0u;
    const size_t a2Free = (a2hi > a2lo) ? (size_t)(a2hi - a2lo) : 0u;
    SYS_Report("[NOODS FATAL OOM] alloc=%s req=%u bytes a1free=%u a2free=%u (a1=%p..%p a2=%p..%p)\n",
               what ? what : "unknown", (unsigned)reqBytes, (unsigned)a1Free, (unsigned)a2Free, (void *)a1lo,
               (void *)a1hi, (void *)a2lo, (void *)a2hi);
    VIDEO_Init();
    GXRModeObj *rm = VIDEO_GetPreferredMode(nullptr);
    void *xfb = rm ? MEM_K0_TO_K1(SYS_AllocateFramebuffer(rm)) : nullptr;
    if (xfb) {
        console_init(xfb, 20, 20, rm->fbWidth, rm->xfbHeight, rm->fbWidth * VI_DISPLAY_PIX_SZ);
        VIDEO_Configure(rm);
        VIDEO_SetNextFramebuffer(xfb);
        VIDEO_SetBlack(FALSE);
        VIDEO_Flush();
        VIDEO_WaitVSync();
        printf("\n\n  NooDS-Wii FATAL OUT OF MEMORY\n");
        printf("  Allocation : %s (%u bytes)\n", what ? what : "unknown", (unsigned)reqBytes);
        printf("  MEM1 free  : %u bytes (%u KiB)\n", (unsigned)a1Free, (unsigned)(a1Free >> 10));
        printf("  MEM2 free  : %u bytes (%u KiB)\n", (unsigned)a2Free, (unsigned)(a2Free >> 10));
        printf("\n  Halted cleanly. Press POWER/RESET to exit.\n");
    }
    while (true) {
        VIDEO_WaitVSync();
    }
}

static Core *ndsCore = nullptr;
#if NOODS_G2_SCRIPTED_INPUT
// Read by the Dolphin harness profiler (guest PC samples)
__attribute__((used)) volatile uint32_t *g_harnessArm9Pc = nullptr;
__attribute__((used)) volatile uint32_t *g_harnessArm7Pc = nullptr;
#endif
static bool romLoaded = false;

static uint32_t *frontBuffer = nullptr;
static uint32_t *backBuffer = nullptr;
static volatile bool frontIs565 = false, backIs565 = false; // v1.112: buffer holds GX RGB565 textures
static Gpu::Direct3DInfo frontDirect3D = {}, backDirect3D = {};
static Gpu::DirectM5Info frontDirectM5 = {}, backDirectM5 = {};
static uint32_t *emuBuffer = nullptr; // v1.110: the emulator thread draws here, then swaps with backBuffer

// Optional cumulative renderer profiler counters (ticks), populated only by PROFILE=1 builds.
volatile uint64_t g_v180Profile[24] = {};

static volatile bool newFrameReady = false;
static volatile bool runEmulatorThread = true;
static volatile bool runAudioThread = true;

static uint32_t *topScreenBuffer = nullptr;
static uint32_t *bottomScreenBuffer = nullptr;

float g_cursorX = 320.0f;
float g_cursorY = 240.0f;
bool g_cursorShow = false;
static bool g_stickCursorOn = false;
static bool g_humanInputSeen = false;
static bool g_cursorNeedsCenter = true;

struct BrowserItem {
    std::string name;
    bool isDirectory;
};

static std::string currentDir = NOODS_FORCE_BROWSER ? "sd:/" : "sd:/noods/";
static std::vector<BrowserItem> dirContents;
static int selectedItemIndex = 0;
static int displayOffset = 0;
static bool showFileBrowser = true;
static std::string romToLoadPath = "";
static std::string g_lastLoadedName = "";
static std::string g_browserNotice = "";
static volatile bool triggerRomLoad = false;
static volatile bool triggerRomUnload = false;
static volatile bool romLoading = false;
static volatile bool g_needBrowserRefresh = false;
static volatile bool g_audioBusy = false;

static int scrollHoldTimer = 0;
static const int SCROLL_DELAY_INITIAL = 18;
static const int SCROLL_DELAY_REPEATED = 3;
static const int BROWSER_VISIBLE = 12; // game list rows on screen (menu rows 2-13)

static void UpdateFileBrowser(const std::string &path);

static void FocusBrowserOnLastGame()
{
    if (g_lastLoadedName.empty() || dirContents.empty()) return;
    for (int i = 0; i < (int)dirContents.size(); i++) {
        if (!dirContents[i].isDirectory && dirContents[i].name == g_lastLoadedName) {
            selectedItemIndex = i;
            displayOffset = std::max(0, std::min((int)dirContents.size() - BROWSER_VISIBLE, i - BROWSER_VISIBLE / 2));
            if (selectedItemIndex < displayOffset) displayOffset = selectedItemIndex;
            if (selectedItemIndex >= displayOffset + BROWSER_VISIBLE)
                displayOffset = selectedItemIndex - (BROWSER_VISIBLE - 1);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Settings menu state
// ---------------------------------------------------------------------------
static bool showSettingsMenu = false;
static volatile bool frameskipUserSet = false;
static int settingsMenuIndex = 0;

static int s_quitGameSentinel = 0;
static int s_quitToHomeSentinel = 0;
#if NOODS_LIBWIIOSK
static int s_nicknameSentinel = 0;
#endif
static int s_hideTopMenu = 0;

struct SettingsEntry {
    const char *label;
    int *value;
    int maxValue;
    const char *const *names;
    int nameCount;
};

static const char *const s_toggleNames[] = {"Off", "On"};
static const char *const s_frameskipNames[] = {"None", "1", "2", "3",  "4",  "5",  "6",
                                               "7",    "8", "9", "10", "15", "20", "30"};
static const char *const s_layoutNames[] = {"Stacked",    "Side by Side", "Hybrid Upper", "Hybrid Lower",
                                            "Upper Only", "Lower Only",   "Upper+Corner", "Lower+Corner"};
static const char *const s_rotateNames[] = {"None", "Right", "Upside Down", "Left"};
static const char *const s_cornerNames[] = {"Bottom Right", "Bottom Left", "Top Right", "Top Left"};
static const char *const s_videoModeNames[] = {"Auto", "240p"};
static const char *const s_cornerSizeNames[] = {"0.50x", "0.75x", "1.00x"};
static const char *const s_sizeNames[] = {"Auto",  "0.50x", "0.75x", "1.00x", "1.25x",
                                          "1.50x", "1.75x", "2.00x", "2.50x", "Off"};
static const char *const s_gapNames[] = {"0px", "2px", "8px", "16px", "32px"};
static const char *const s_filterNames[] = {"Sharp", "Smooth"};

// Entries with no value start a tab and name it; the cursor steps over them.
static const SettingsEntry s_settingsTable[] = {
    {"GAME", nullptr, 0, nullptr, 0},
    {"Quit Game", &s_quitGameSentinel, 1, nullptr, 0},
    {"Quit to Wii Menu", &s_quitToHomeSentinel, 1, nullptr, 0},
#if NOODS_LIBWIIOSK
    {"DS Nickname", &s_nicknameSentinel, 1, nullptr, 0},
#endif
    {"Stylus Edge Clamp", &Settings::stylusEdgeClamp, 2, s_toggleNames, 2},
    {"SCREEN", nullptr, 0, nullptr, 0},
    {"Screen Layout", &Settings::screenLayout, 8, s_layoutNames, 8},
    {"Screen Rotation", &Settings::screenRotate, 4, s_rotateNames, 4},
    {"Corner", &Settings::cornerPos, 4, s_cornerNames, 4},
    {"Corner Size", &Settings::cornerSize, 3, s_cornerSizeNames, 3},
    {"Swap Screens", &Settings::screenSwap, 2, s_toggleNames, 2},
    {"Swap Button", &Settings::swapButton, 2, s_toggleNames, 2},
    {"Screen 1 Size", &Settings::screen1Size, 10, s_sizeNames, 10},
    {"Screen 2 Size", &Settings::screen2Size, 10, s_sizeNames, 10},
    {"Screen Gap", &Settings::wiiScreenGap, 5, s_gapNames, 5},
    {"Screen Filter", &Settings::screenFilter, 2, s_filterNames, 2},
    {"Overlay", &Settings::screenOverlay, 2, s_toggleNames, 2},
    {"VIDEO", nullptr, 0, nullptr, 0},
    {"Video Mode", &Settings::videoMode, 2, s_videoModeNames, 2},
    {"Hide Status Line", &s_hideTopMenu, 2, s_toggleNames, 2},
    {"EMU", nullptr, 0, nullptr, 0},
    {"ARM JIT", &Settings::armJit, 2, s_toggleNames, 2},
    // v1p171: relaxed GBA timing. Off by default; on trades cycle-exactness
    // (and mGBA suite accuracy) for roughly 2x speed in GBA games.
    {"Fast GBA Timing", &Settings::gbaFastTiming, 2, s_toggleNames, 2},
    {"Skip Frames", &Settings::frameskip, Settings::FRAMESKIP_COUNT, s_frameskipNames, Settings::FRAMESKIP_COUNT},
    {"FPS Limiter", &Settings::fpsLimiter, 2, s_toggleNames, 2},
    {"Direct Boot", &Settings::directBoot, 2, s_toggleNames, 2},
    {"AUDIO", nullptr, 0, nullptr, 0},
    {"Audio Emulation", &Settings::emulateAudio, 2, s_toggleNames, 2},
    {"16-bit Output", &Settings::audio16Bit, 2, s_toggleNames, 2},
    {"Mono Audio", &Settings::monoAudio, 2, s_toggleNames, 2},
#if NOODS_MIC
    {"Microphone", &Settings::microphone, 2, s_toggleNames, 2},
#endif
};

static const int s_settingsCount = (int)(sizeof(s_settingsTable) / sizeof(s_settingsTable[0]));

static const int SETTINGS_VISIBLE = 10; // menu rows 3-12
static const int SETTINGS_MAX_TABS = 8;
// The five tab names fill row 1 edge to edge, so a new tab needs a short name.

// One line under the list saying what the selected setting does (32 characters at most).
static const char *SettingsHelp(const SettingsEntry &e)
{
    const int *v = e.value;
    if (v == &s_quitGameSentinel) return "Leave the game for the game list";
    if (v == &s_quitToHomeSentinel) return "Close NooDS, back to Wii Menu";
#if NOODS_LIBWIIOSK
    if (v == &s_nicknameSentinel) return "Your name, from the next game on";
#endif
    if (v == &Settings::screenOverlay) return "Uses sd:/noods/overlay.png";
    if (v == &Settings::microphone) return "Wii Speak or USB, for DS mic";
    if (v == &Settings::screenLayout) return "How the two screens are arranged";
    if (v == &Settings::screenRotate) return "Turn both screens for tall games";
    if (v == &Settings::cornerPos) return "Where the small screen sits";
    if (v == &Settings::cornerSize) return "How big the small screen is";
    if (v == &Settings::screenSwap) return "Put the other screen first";
    if (v == &Settings::swapButton) return "ZR or GC Z swaps one-screen view";
    if (v == &Settings::screen1Size) return "Size of screen 1";
    if (v == &Settings::screen2Size) return "Size of screen 2";
    if (v == &Settings::wiiScreenGap) return "Space between the two screens";
    if (v == &Settings::screenFilter) return "Sharp pixels or smoothed";
    if (v == &Settings::videoMode) return "240p: no flicker on a CRT";
    if (v == &s_hideTopMenu) return "Hide this menu's info line";
    if (v == &Settings::stylusEdgeClamp) return "Held touch stays at screen edge";
    if (v == &Settings::armJit) return "Faster; off if a game misbehaves";
    if (v == &Settings::gbaFastTiming) return "GBA games faster, less exact";
    if (v == &Settings::frameskip) return "Skip drawing frames for speed";
    if (v == &Settings::fpsLimiter) return "Hold games to their real speed";
    if (v == &Settings::directBoot) return "Skip the DS firmware at start";
    if (v == &Settings::emulateAudio) return "Sound on or off (off is faster)";
    if (v == &Settings::audio16Bit) return "16-bit sound output";
    if (v == &Settings::monoAudio) return "Same sound in both speakers";
    return "";
}

// Settings that do nothing in the current layout are shown greyed out.
static bool SettingsEntryDim(const SettingsEntry &e)
{
    if (e.value == &s_quitGameSentinel) return !romLoaded;
    if (Overlay_Active() &&
        (e.value == &Settings::screenLayout || e.value == &Settings::screenRotate || e.value == &Settings::cornerPos ||
         e.value == &Settings::cornerSize || e.value == &Settings::swapButton || e.value == &Settings::screen1Size ||
         e.value == &Settings::screen2Size || e.value == &Settings::wiiScreenGap))
        return true;
    if (e.value == &Settings::cornerPos || e.value == &Settings::cornerSize) return Settings::screenLayout < 6;
    if (e.value == &Settings::swapButton) return Settings::screenLayout < 4;
    return false;
}

static std::string SettingsEntryValue(const SettingsEntry &e)
{
    if (!e.value) return "";
    if (e.value == &s_quitGameSentinel || e.value == &s_quitToHomeSentinel) return "";
#if NOODS_LIBWIIOSK
    if (e.value == &s_nicknameSentinel) return Settings::nickname.empty() ? "Default" : Settings::nickname;
#endif
    if (e.value == &Settings::screenOverlay && *e.value && !Overlay_Active()) return "No picture";
#if NOODS_MIC
    if (e.value == &Settings::microphone) return Mic::status();
#endif
    if (e.value == &Settings::frameskip) {
        int idx = Settings::frameskipToIndex(*e.value);
        return s_frameskipNames[idx];
    }
    if (e.value == &Settings::screenFilter) return (*e.value != 0) ? "Smooth" : "Sharp";
    int v = *e.value;
    if (e.names && v >= 0 && v < e.nameCount) return e.names[v];
    return std::to_string(v);
}

static int NextSelectableSettings(int start, int dir)
{
    int idx = start;
    for (int tries = 0; tries < s_settingsCount; tries++) {
        idx += dir;
        if (idx < 0) idx = s_settingsCount - 1;
        if (idx >= s_settingsCount) idx = 0;
        if (s_settingsTable[idx].value) break; // headings can't be selected
    }
    return idx;
}

// Which tab an entry is on: the number of headings at or above it, less one.
static int SettingsTabOf(int idx)
{
    int tab = -1;
    for (int i = 0; i <= idx && i < s_settingsCount; i++)
        if (!s_settingsTable[i].value) tab++;
    return tab < 0 ? 0 : tab;
}

static int SettingsTabCount()
{
    int n = 0;
    for (int i = 0; i < s_settingsCount; i++)
        if (!s_settingsTable[i].value) n++;
    return n;
}

// The heading that starts a tab.
static int SettingsTabHeading(int tab)
{
    for (int i = 0, t = -1; i < s_settingsCount; i++)
        if (!s_settingsTable[i].value && ++t == tab) return i;
    return 0;
}

static int SettingsIndexOf(const int *value)
{
    for (int i = 0; i < s_settingsCount; i++)
        if (s_settingsTable[i].value == value) return i;
    return NextSelectableSettings(0, +1);
}

// Each tab keeps its own place, so going back to a tab lands where you left it.
static int s_settingsTabCursor[SETTINGS_MAX_TABS] = {-1, -1, -1, -1, -1, -1, -1, -1};

static void SwitchSettingsTab(int dir)
{
    const int count = SettingsTabCount();
    if (count <= 1) return;
    int tab = (SettingsTabOf(settingsMenuIndex) + dir) % count;
    if (tab < 0) tab += count;
    const int saved = (tab < SETTINGS_MAX_TABS) ? s_settingsTabCursor[tab] : -1;
    if (saved >= 0 && saved < s_settingsCount && SettingsTabOf(saved) == tab && s_settingsTable[saved].value)
        settingsMenuIndex = saved;
    else
        settingsMenuIndex = NextSelectableSettings(SettingsTabHeading(tab), +1);
}

static void OpenSettingsMenu()
{
    s_hideTopMenu = 0;
    Wii_MenuSetEnabled(true, false);
    showSettingsMenu = true;
    if (settingsMenuIndex < 0 || settingsMenuIndex >= s_settingsCount || !s_settingsTable[settingsMenuIndex].value)
        settingsMenuIndex = SettingsIndexOf(romLoaded ? &s_quitGameSentinel : &s_quitToHomeSentinel);
}

static void StepSettingsEntry(int idx, int dir)
{
    const SettingsEntry &e = s_settingsTable[idx];
    if (!e.value || e.value == &s_quitGameSentinel || e.value == &s_quitToHomeSentinel) return;
#if NOODS_LIBWIIOSK
    if (e.value == &s_nicknameSentinel) return;
#endif
    if (e.value == &s_hideTopMenu) {
        s_hideTopMenu = (s_hideTopMenu == 0) ? 1 : 0;
        if (s_hideTopMenu != 0) {
            Settings::save();
            showSettingsMenu = false;
            Wii_MenuSetEnabled(false, false);
        } else {
            Wii_MenuSetEnabled(true, false);
        }
        return;
    }
    if (e.value == &Settings::frameskip) {
        Settings::stepFrameskip(dir);
        frameskipUserSet = true;
        return;
    }
    if (e.value == &Settings::screenFilter) {
        *e.value = (*e.value != 0) ? 0 : 2;
        return;
    }
    int v = (*e.value + dir) % e.maxValue;
    if (v < 0) v += e.maxValue;
    *e.value = v;
    if (e.value == &Settings::emulateAudio && Settings::emulateAudio && ndsCore) {
        ndsCore->spu.wakeSpuSchedule();
    }
    if (e.value == &Settings::screenOverlay && Settings::screenOverlay) Overlay_Load();
    if (e.value == &Settings::microphone) {
        if (Settings::microphone)
            Mic::open();
        else
            Mic::close();
    }
}

#define NDS_KEY_A      0
#define NDS_KEY_B      1
#define NDS_KEY_SELECT 2
#define NDS_KEY_START  3
#define NDS_KEY_RIGHT  4
#define NDS_KEY_LEFT   5
#define NDS_KEY_UP     6
#define NDS_KEY_DOWN   7
#define NDS_KEY_R      8
#define NDS_KEY_L      9
#define NDS_KEY_X      10
#define NDS_KEY_Y      11

static volatile uint16_t g_ndsButtons = 0;
static volatile bool g_ndsTouching = false;
static volatile int16_t g_ndsTouchX = 0;
static volatile int16_t g_ndsTouchY = 0;

struct PerformanceState {
    uint32_t renderFrameCount;
    float fps;
    time_t startTime;
};
static PerformanceState perf = {};

// Presentation-side timing for the test harness (not guest CPU emulation time).
static uint64_t videoRenderTicks = 0, videoFlushTicks = 0, videoVsyncTicks = 0;
static uint32_t videoLoopCount = 0;
static uint32_t framesProduced = 0, framesOverwritten = 0;

#define AUDIO_SPU_FRAMES WIIAUD_MAX_SPU_FRAMES
#define AUDIO_DMA_RING   4 // [0]=streaming DMA, [1]=AI shadow reg, [2..3]=CPU write slots

// Staging slot [0] holds the previous slice's final stereo sample for C0
// boundary continuity; slots [1..n] hold the n freshly drained SPU samples.
alignas(32) static uint32_t s_spuStaging[AUDIO_SPU_FRAMES + 1];
alignas(32) static int16_t s_audioBufs[AUDIO_DMA_RING][WIIAUD_FRAMES_PER_BUF * 2];
alignas(32) static int16_t s_audioSilence[WIIAUD_FRAMES_PER_BUF * 2];

static volatile uint32_t s_dmaWr = 0;
static volatile uint32_t s_dmaRd = 0;
static uint32_t s_prevSample = 0;
static bool s_audioPrimed = false;
static lwpq_t s_audioQueue = LWP_TQUEUE_NULL;

// Resamples `nIntervals` intervals across `pts[0..nIntervals]` into `nDst`
// big-endian 16-bit stereo frames in `dst`, guaranteeing exact sample
// continuity at both slice boundaries even when FPS fluctuates below 60 Hz.
static void ResampleContinuous(const uint32_t *pts, int nIntervals, int16_t *dst, int nDst, bool mono)
{
    const int32_t step = (int32_t)(((int64_t)nIntervals << 16) / nDst);
    int32_t pos = step; // start one step past pts[0] so dst[nDst-1] lands on pts[nIntervals]

    for (int i = 0; i < nDst; i++) {
        int idx0 = pos >> 16;
        if (idx0 >= nIntervals) idx0 = nIntervals - 1;
        const int idx1 = idx0 + 1;
        const int32_t frac = pos & 0xFFFF;

        const int16_t l0 = (int16_t)(pts[idx0] & 0xFFFF);
        const int16_t r0 = (int16_t)((pts[idx0] >> 16) & 0xFFFF);
        const int16_t l1 = (int16_t)(pts[idx1] & 0xFFFF);
        const int16_t r1 = (int16_t)((pts[idx1] >> 16) & 0xFFFF);

        const int16_t outL = (int16_t)(l0 + (((int32_t)(l1 - l0) * frac) >> 16));
        const int16_t outR = (int16_t)(r0 + (((int32_t)(r1 - r0) * frac) >> 16));

        if (mono) {
            const int16_t m = (int16_t)(((int32_t)outL + (int32_t)outR) >> 1);
            dst[i * 2 + 0] = m;
            dst[i * 2 + 1] = m;
        } else {
            // GameCube/Wii Flipper/Hollywood hardware AI DMA stereo order is [Right, Left]
            dst[i * 2 + 0] = outR;
            dst[i * 2 + 1] = outL;
        }
        pos += step;
    }
}

volatile bool g_wiiAudioHardwareActive = false;
// Slices played from a short ring (stretched, slight pitch drop) vs. flat holds.
static volatile uint32_t g_audStretchSlices = 0, g_audHoldSlices = 0;
#ifndef NOODS_AUDIO_STRETCH_MIN
#define NOODS_AUDIO_STRETCH_MIN 256 // fewest SPU samples worth stretching over one slice (0 = off)
#endif
// Below real time, leave this many samples in the ring after each slice so the next slice has something
// to stretch. Taking everything (the frame's batch of ~546 samples arrives every 23 ms at 72% speed, a
// slice is due every 21 ms) left every few slices with nothing: a flat hold slice, heard as buzzing.
#ifndef NOODS_AUDIO_STRETCH_RESERVE
#define NOODS_AUDIO_STRETCH_RESERVE 300
#endif

static void AudioDmaCallback(void)
{
    g_wiiAudioHardwareActive = true;
    const int16_t *nextBuf = s_audioSilence;
    const uint32_t rd = s_dmaRd;
    if ((uint32_t)(s_dmaWr - rd) > 0) {
        nextBuf = s_audioBufs[rd & (AUDIO_DMA_RING - 1)];
        s_dmaRd = rd + 1;
    }
    AUDIO_InitDMA((u32)nextBuf, WIIAUD_BUF_BYTES_STEREO);
    LWP_ThreadBroadcast(s_audioQueue);
}

static sptr AudioThreadMain(void * /*arg*/)
{
    while (runAudioThread) {
        {
            PPCIrqState st = PPCIrqLockByMsr();
            while ((uint32_t)(s_dmaWr - s_dmaRd) >= 2 && runAudioThread)
                LWP_ThreadSleep(s_audioQueue);
            PPCIrqUnlockByMsr(st);
        }
        if (!runAudioThread) break;

        int16_t *dst = s_audioBufs[s_dmaWr & (AUDIO_DMA_RING - 1)];
        int pulled = 0;
        const bool mono = (Settings::monoAudio != 0);
        const bool activeGameAudio =
            Settings::emulateAudio && romLoaded && !showSettingsMenu && !triggerRomLoad && !triggerRomUnload;

        if (activeGameAudio) {
            g_audioBusy = true;
            PPCCompilerBarrier();
            Core *c = ndsCore;
            if (romLoaded && c) {
                // Always wait until a full 699-sample 32,768 Hz grain is ready in the
                // 4096-sample ring buffer so every slice resamples at exact 1.000x native
                // pitch (32,768 Hz -> 48,000 Hz) even when frame rate drops below 60 FPS,
                // never pitch-shifting game audio downward into slow-motion.
                const int reserve = NOODS_AUDIO_STRETCH_MIN > 0 ? NOODS_AUDIO_STRETCH_RESERVE : 0;
                const int minReq = s_audioPrimed ? WIIAUD_NDS_FRAMES + reserve : (WIIAUD_NDS_FRAMES + 350);
                uint32_t rem = 0;
                pulled = c->spu.drainSamples(&s_spuStaging[1], WIIAUD_NDS_FRAMES, &rem, minReq);
                if (pulled > 0) {
                    s_audioPrimed = true;
                    if (rem > 1400 && pulled == WIIAUD_NDS_FRAMES) {
                        int extra = c->spu.drainSamples(&s_spuStaging[1 + pulled],
                                                        WIIAUD_MAX_SPU_FRAMES - WIIAUD_NDS_FRAMES, nullptr, 1);
                        pulled += extra;
                    }
                } else if (s_audioPrimed && NOODS_AUDIO_STRETCH_MIN > 0) {
                    // Emulator is running below real time: instead of a flat hold slice (a dropout every
                    // grain, heard as buzzing), spread whatever the ring holds across this slice. The
                    // game plays slower, so its audio plays slower with it (pitch follows speed).
                    // Take what is there less the reserve, but at least NOODS_AUDIO_STRETCH_MIN.
                    auto stretchPull = [&]() -> int {
                        uint32_t avail = 0;
                        c->spu.drainSamples(nullptr, 0, &avail);
                        if (avail < (uint32_t)NOODS_AUDIO_STRETCH_MIN) return 0;
                        int n = (int)avail - reserve;
                        if (n < NOODS_AUDIO_STRETCH_MIN) n = NOODS_AUDIO_STRETCH_MIN;
                        if (n > WIIAUD_NDS_FRAMES) n = WIIAUD_NDS_FRAMES;
                        return c->spu.drainSamples(&s_spuStaging[1], n, &rem, n);
                    };
                    pulled = stretchPull();
                    // Samples arrive in per-frame batches; if this slice woke just before the next batch,
                    // wait briefly while a queued slice still covers the output (about 21 ms of slack).
                    for (int w = 0; pulled == 0 && w < 12 && (uint32_t)(s_dmaWr - s_dmaRd) >= 1; w++) {
                        KThreadSleepUs(1000);
                        pulled = stretchPull();
                    }
                    if (pulled > 0) g_audStretchSlices = g_audStretchSlices + 1;
                }
            }
            PPCCompilerBarrier();
            g_audioBusy = false;
        } else {
            s_audioPrimed = false;
        }

        if (pulled > 0) {
            s_spuStaging[0] = s_prevSample;
            ResampleContinuous(s_spuStaging, pulled, dst, WIIAUD_FRAMES_PER_BUF, mono);
            s_prevSample = s_spuStaging[pulled];
        } else if (activeGameAudio) {
            g_audHoldSlices = g_audHoldSlices + 1;
            // Sub-60 FPS hold: hold the last output sample flat (0 Hz DC, zero step click
            // entering AND exiting the hold slice) while the next 699-sample grain finishes.
            int16_t holdL = (int16_t)(s_prevSample & 0xFFFF);
            int16_t holdR = (int16_t)((s_prevSample >> 16) & 0xFFFF);
            if (mono) {
                const int16_t m = (int16_t)(((int32_t)holdL + (int32_t)holdR) >> 1);
                holdL = holdR = m;
            }
            for (int i = 0; i < WIIAUD_FRAMES_PER_BUF; i++) {
                dst[i * 2 + 0] = holdR;
                dst[i * 2 + 1] = holdL;
            }
        } else if (s_prevSample != 0) {
            // Smoothly ramp residual DC level back to 0 across one slice when pausing/muting.
            int32_t curL = (int16_t)(s_prevSample & 0xFFFF);
            int32_t curR = (int16_t)((s_prevSample >> 16) & 0xFFFF);
            if (mono) {
                curL = curR = (curL + curR) >> 1;
            }
            for (int i = 0; i < WIIAUD_FRAMES_PER_BUF; i++) {
                curL = (curL * 250) >> 8;
                curR = (curR * 250) >> 8;
                dst[i * 2 + 0] = (int16_t)curR;
                dst[i * 2 + 1] = (int16_t)curL;
            }
            s_prevSample = 0;
        } else {
            memset(dst, 0, WIIAUD_BUF_BYTES_STEREO);
        }

        DCFlushRange(dst, WIIAUD_BUF_BYTES_STEREO);
        PPCCompilerBarrier();
        s_dmaWr = s_dmaWr + 1;
    }

    KThreadExit(0);
    return 0;
}

static void InitializeAudio()
{
    memset(s_audioBufs, 0, sizeof(s_audioBufs));
    memset(s_audioSilence, 0, sizeof(s_audioSilence));
    DCFlushRange(s_audioBufs, sizeof(s_audioBufs));
    DCFlushRange(s_audioSilence, sizeof(s_audioSilence));

    if (s_audioQueue == LWP_TQUEUE_NULL) LWP_InitQueue(&s_audioQueue);
    s_dmaWr = 0;
    s_dmaRd = 0;
    s_prevSample = 0;

    // Reset DSP from any prior loader / Homebrew Channel microcode task, then
    // drive Wii Flipper/Hollywood hardware AI DMA directly at 48,000 Hz stereo
    // 16-bit big-endian (zero custom DSP microcode dependency or voice race).
    DSP_Init();
    AUDIO_Init(nullptr);
    AUDIO_StopDMA();
    AUDIO_SetDSPSampleRate(AI_SAMPLERATE_48KHZ);
    AUDIO_RegisterDMACallback(AudioDmaCallback);
    AUDIO_InitDMA((u32)s_audioSilence, WIIAUD_BUF_BYTES_STEREO);
    AUDIO_StartDMA();
}

static void ShutdownAudio()
{
    AUDIO_StopDMA();
    AUDIO_RegisterDMACallback(nullptr);
    PPCIrqState st = PPCIrqLockByMsr();
    runAudioThread = false;
    s_dmaWr = 0;
    s_dmaRd = 0;
    LWP_ThreadBroadcast(s_audioQueue);
    PPCIrqUnlockByMsr(st);
    KThreadJoin(&audioThread);
}

static void InitializeSettings()
{
    Settings::directBoot = 1;
    Settings::bios9Path = "sd:/noods/bios/bios9.bin";
    Settings::bios7Path = "sd:/noods/bios/bios7.bin";
    Settings::firmwarePath = "sd:/noods/bios/firmware.bin";
    Settings::gbaBiosPath = "sd:/noods/bios/gba_bios.bin";
    Settings::sdImagePath = "";
    Settings::basePath = "sd:/";
    Settings::fpsLimiter = 1;
    Settings::frameskip = 0; // DS default; regression tests also pin this to zero.
#if NOODS_TEST_FAST
    Settings::fpsLimiter = 0; // Uncap host presentation; emulated timing is unchanged.
    Settings::frameskip = 0;
#endif
    Settings::threaded2D = 0;
    Settings::threaded3D = 0;
    Settings::highRes3D = 0;
    Settings::screenGhost = 0;
    Settings::emulateAudio = 1;
    Settings::audio16Bit = 1;
    Settings::monoAudio = 0;
    Settings::savesFolder = 1;
    Settings::statesFolder = 1;
    Settings::cheatsFolder = 1;
    Settings::screenFilter = 0;
    Settings::screenLayout = 0;
    Settings::screenRotate = 0;
    Settings::cornerPos = 0;
    Settings::cornerSize = 1;
    Settings::screen1Size = 0;
    Settings::screen2Size = 0;
    Settings::screenSwap = 0;
    Settings::swapButton = 1;
    Settings::videoMode = 0;
    Settings::wiiScreenGap = 1;
    Settings::armJit = 1;
    Settings::gbaFastTiming = 0; // v1p171: cycle-exact unless the user opts in
    Settings::arm7Hle = 0;
    Settings::dsiMode = 0;
}

static bool CompareBrowserItems(const BrowserItem &a, const BrowserItem &b)
{
    if (a.isDirectory && !b.isDirectory) return true;
    if (!a.isDirectory && b.isDirectory) return false;
    return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
}

static void UpdateFileBrowser(const std::string &path)
{
    dirContents.clear();
    selectedItemIndex = 0;
    displayOffset = 0;

    std::string activePath = path;
    if (!activePath.empty() && activePath.back() != '/') activePath += '/';

    DIR *dir = opendir(activePath.c_str());
    if (!dir && activePath != "sd:/") {
        currentDir = "sd:/";
        activePath = "sd:/";
        dir = opendir(activePath.c_str());
    }
    if (!dir) return;

    if (activePath != "sd:/" && activePath != "sd:") {
        BrowserItem parent;
        parent.name = "..";
        parent.isDirectory = true;
        dirContents.push_back(parent);
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        if (strncmp(entry->d_name, "._", 2) == 0) continue;

        BrowserItem item;
        item.name = entry->d_name;

        std::string fullPath = activePath + item.name;
        struct stat st;
        bool isDir = false;
        if (stat(fullPath.c_str(), &st) == 0)
            isDir = S_ISDIR(st.st_mode);
        else
            isDir = (entry->d_type == DT_DIR);
        item.isDirectory = isDir;

        if (!item.isDirectory) {
            size_t extPos = item.name.find_last_of('.');
            if (extPos == std::string::npos) continue;
            std::string ext = item.name.substr(extPos);
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            if (ext != ".nds" && ext != ".srl" && ext != ".gba" && ext != ".agb") continue;
        }

        dirContents.push_back(item);
    }
    closedir(dir);

    size_t sortStart = (activePath != "sd:/" && activePath != "sd:") ? 1 : 0;
    std::sort(dirContents.begin() + sortStart, dirContents.end(), CompareBrowserItems);

    selectedItemIndex = (dirContents.size() > 1 && dirContents[0].name == "..") ? 1 : 0;
    displayOffset = 0;
}

// Allocate in MEM2 after the shared JIT arena so MEM1 stays free for the JIT code pool.
static uint32_t *tempBuffer = nullptr;
static uint32_t *g_lastFrame = tempBuffer;
static bool g_lastFrameIsTex = false; // v1.112: last frame went out as textures; harness re-derives it // most recent
                                      // finished frame (test harness reads it)

#if NOODS_JIT
#include "arm_jit.h"
#endif

struct NoodsTestHarness {
    static uint32_t maxFrames;
    static std::vector<uint32_t> checkpoints;
#if NOODS_G2_SCRIPTED_INPUT
    static void exportPcPointers(Core *core)
    {
        g_harnessArm9Pc = &core->interpreter[0].registersUsr[15];
        g_harnessArm7Pc = &core->interpreter[1].registersUsr[15];
    }
    static int16_t g_touchX[4], g_touchY[4];
    static std::vector<std::array<int32_t, 3>> g_taps; // harness: TAPS=frame:x:y,... (each held 6 frames)
    static uint32_t g_touchFrom[4], g_touchTo[4];
#endif
    static uint32_t poolLimitWords;

    // HID4_SET=<hex> in the script: turns on bits of the CPU's HID4 for a real-Wii A/B.
    // libogc leaves the L2 at 32-byte fetches with no miss-under-miss; 20000000 is 64-byte
    // fetch mode (L2FM), 00200000 miss-under-miss (L2MUM), 04000000 a second castout buffer.
    static void setHid4Bits(uint32_t bits)
    {
#ifdef GEKKO
        const PPCIrqState state = PPCIrqLockByMsr();
        uint32_t hid4;
        __asm__ volatile("mfspr %0, 1011" : "=r"(hid4));
        const uint32_t before = hid4;
        hid4 |= bits;
        __asm__ volatile("mtspr 1011, %0\n\tisync" : : "r"(hid4));
        PPCIrqUnlockByMsr(state);
        SYS_Report("[NOODS] HID4 %08X -> %08X\n", (unsigned)before, (unsigned)hid4);
#else
        (void)bits;
#endif
    }
    static bool noCkptHash;
#if NOODS_G2_SCRIPTED_INPUT
    // Explicit test-build-only input windows; never compiled into the browser DOL.
    static uint32_t inputAFrom, inputATo, inputA2From, inputA2To;
    static uint32_t inputRightFrom, inputRightTo;
    static uint32_t inputRight2From, inputRight2To, inputRight3From, inputRight3To;
    static uint32_t inputStartFrom, inputStartTo, inputStart2From, inputStart2To;
    static uint32_t inputStart3From, inputStart3To;
    static uint32_t inputStartRepeatFrom, inputStartRepeatTo;
    static uint32_t inputTouchRepeatFrom, inputTouchRepeatTo;
    static uint32_t inputARepeatFrom, inputARepeatTo, inputARepeatLen, inputARepeatPeriod;
    static uint32_t inputARepeat2From, inputARepeat2To, inputARepeat3From, inputARepeat3To, inputARepeat3Period,
        inputARepeat3Len, inputBRepeat3; // window 3 has its own period/length; B at half period when set
    static uint32_t inputUpFrom, inputUpTo, inputUp2From, inputUp2To;
    static uint32_t vramDumpFrom, vramDumpTo;
#endif
    static uint32_t currentFrame;
    static uint64_t startTick;
    static uint64_t accumFrameUs;
#if NOODS_MODEL_COUNTERS
    static constexpr uint32_t MODEL_FRAMES = 2400;
    static ModelCounters::Totals modelCore;
    static uint32_t modelPerFrame[MODEL_FRAMES][ModelCounters::COUNT];

    // Call right after runCore(), before onFrameEnd() counts the frame.
    static void modelFrameDone(const ModelCounters::Snapshot &start)
    {
        ModelCounters::Snapshot end;
        ModelCounters::read(end);
        for (unsigned i = 0; i < ModelCounters::COUNT; i++) {
            const uint32_t delta = end.value[i] - start.value[i];
            modelCore.value[i] += delta;
            if (currentFrame < MODEL_FRAMES) modelPerFrame[currentFrame][i] = delta;
        }
    }
#endif

    static uint64_t fnv1a64(const void *data, size_t len, uint64_t h = 14695981039346656037ULL)
    {
        const uint8_t *p = (const uint8_t *)data;
        for (size_t i = 0; i < len; i++) {
            h ^= (uint64_t)p[i];
            h *= 1099511628211ULL;
        }
        return h;
    }

    static std::string trimLine(const std::string &s)
    {
        size_t a = 0;
        while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
            a++;
        size_t b = s.size();
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
            b--;
        return s.substr(a, b - a);
    }

    static bool fileExists(const char *path)
    {
        if (FILE *f = fopen(path, "rb")) {
            fclose(f);
            return true;
        }
        return false;
    }

    static void tryAutoboot()
    {
        maxFrames = 0;
        checkpoints.clear();
        poolLimitWords = 0;
        noCkptHash = false;
#if NOODS_G2_SCRIPTED_INPUT
        inputAFrom = inputATo = inputA2From = inputA2To = 0;
        inputRightFrom = inputRightTo = inputRight2From = inputRight2To = 0;
        inputRight3From = inputRight3To = 0;
        inputStartFrom = inputStartTo = inputStart2From = inputStart2To = 0;
        inputStart3From = inputStart3To = 0;
        inputStartRepeatFrom = inputStartRepeatTo = 0;
        inputTouchRepeatFrom = inputTouchRepeatTo = 0;
        inputARepeatFrom = inputARepeatTo = 0;
        inputARepeat2From = inputARepeat2To = inputARepeat3From = inputARepeat3To = 0;
        inputARepeat3Period = 40;
        inputBRepeat3 = 0;
        inputARepeat3Len = 3;
        inputARepeatLen = 2;
        inputARepeatPeriod = 16;
        inputUpFrom = inputUpTo = inputUp2From = inputUp2To = 0;
        vramDumpFrom = vramDumpTo = 0;
#endif
        currentFrame = 0;
        accumFrameUs = 0;

        int testFpsLimiter = 1; // validation uses normal pacing unless explicitly benchmarking
        int testFrameskip = 0;  // FRAMESKIP= in autoboot.txt (harness only)
        std::string chosen;
#ifndef NOODS_BENCH_HW
#define NOODS_BENCH_HW 0
#endif
#if NOODS_BENCH_HW
        const char *abFiles[] = {"sd:/noods-wii/autoboot.txt", "sd:/autoboot.txt", "sd:/noods/autoboot.txt"};
#else
        const char *abFiles[] = {"sd:/autoboot.txt", "sd:/noods/autoboot.txt"};
#endif
        for (const char *ab : abFiles) {
            if (FILE *f = fopen(ab, "rb")) {
                char lineBuf[256];
                bool firstLine = true;
                while (fgets(lineBuf, sizeof(lineBuf), f)) {
                    std::string line = trimLine(lineBuf);
                    if (line.empty() || line[0] == '#') continue;
                    if (firstLine && line.find('=') == std::string::npos) {
                        chosen = line;
                        firstLine = false;
                    } else if (line.rfind("FPS_LIMITER=", 0) == 0) {
                        testFpsLimiter = strtoul(line.c_str() + 12, nullptr, 10) ? 1 : 0;
                    } else if (line.rfind("FPS_SPIN_US=", 0) == 0) {
                        extern int g_fpsSpinUs;
                        g_fpsSpinUs = (int)strtoul(line.c_str() + 12, nullptr, 10);
                    } else if (line.rfind("MAX_FRAMES=", 0) == 0) {
                        maxFrames = (uint32_t)strtoul(line.c_str() + 11, nullptr, 10);
                    } else if (line.rfind("CHECKPOINTS=", 0) == 0) {
                        const char *p = line.c_str() + 12;
                        while (*p) {
                            char *endp = nullptr;
                            uint32_t v = (uint32_t)strtoul(p, &endp, 10);
                            if (endp == p) break;
                            if (v > 0) checkpoints.push_back(v);
                            p = (*endp == ',') ? (endp + 1) : endp;
                        }
                    } else if (line.rfind("POOL_LIMIT_WORDS=", 0) == 0) {
                        poolLimitWords = (uint32_t)strtoul(line.c_str() + 17, nullptr, 10);
                    } else if (line.rfind("NO_CKPT_HASH=", 0) == 0) {
                        noCkptHash = strtoul(line.c_str() + 13, nullptr, 10) != 0;
                    } else if (line.rfind("FRAMESKIP=", 0) == 0) {
                        testFrameskip = (int)strtoul(line.c_str() + 10, nullptr, 10);
                    } else if (line.rfind("THREADED_3D=", 0) == 0) {
                        Settings::threaded3D = (int)strtoul(line.c_str() + 12, nullptr, 10);
                    } else if (line.rfind("HID4_SET=", 0) == 0) {
                        setHid4Bits((uint32_t)strtoul(line.c_str() + 9, nullptr, 16));
                    } else if (line.rfind("EMULATE_AUDIO=", 0) == 0) {
                        Settings::emulateAudio = strtoul(line.c_str() + 14, nullptr, 10) ? 1 : 0;
                    } else if (line.rfind("ARM_JIT=", 0) == 0) {
                        Settings::armJit = strtoul(line.c_str() + 8, nullptr, 10) ? 1 : 0;
#if NOODS_G2_SCRIPTED_INPUT
                    } else if (line.rfind("INPUT_A_FROM=", 0) == 0) {
                        inputAFrom = (uint32_t)strtoul(line.c_str() + 13, nullptr, 10);
                    } else if (line.rfind("INPUT_A_TO=", 0) == 0) {
                        inputATo = (uint32_t)strtoul(line.c_str() + 11, nullptr, 10);
                    } else if (line.rfind("INPUT_A2_FROM=", 0) == 0) {
                        inputA2From = (uint32_t)strtoul(line.c_str() + 14, nullptr, 10);
                    } else if (line.rfind("INPUT_A2_TO=", 0) == 0) {
                        inputA2To = (uint32_t)strtoul(line.c_str() + 12, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT_FROM=", 0) == 0) {
                        inputRightFrom = (uint32_t)strtoul(line.c_str() + 17, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT_TO=", 0) == 0) {
                        inputRightTo = (uint32_t)strtoul(line.c_str() + 15, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT2_FROM=", 0) == 0) {
                        inputRight2From = (uint32_t)strtoul(line.c_str() + 18, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT2_TO=", 0) == 0) {
                        inputRight2To = (uint32_t)strtoul(line.c_str() + 16, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT3_FROM=", 0) == 0) {
                        inputRight3From = (uint32_t)strtoul(line.c_str() + 18, nullptr, 10);
                    } else if (line.rfind("INPUT_RIGHT3_TO=", 0) == 0) {
                        inputRight3To = (uint32_t)strtoul(line.c_str() + 16, nullptr, 10);
                    } else if (line.rfind("INPUT_START_FROM=", 0) == 0) {
                        inputStartFrom = (uint32_t)strtoul(line.c_str() + 17, nullptr, 10);
                    } else if (line.rfind("INPUT_START_TO=", 0) == 0) {
                        inputStartTo = (uint32_t)strtoul(line.c_str() + 15, nullptr, 10);
                    } else if (line.rfind("INPUT_START2_FROM=", 0) == 0) {
                        inputStart2From = (uint32_t)strtoul(line.c_str() + 18, nullptr, 10);
                    } else if (line.rfind("INPUT_START2_TO=", 0) == 0) {
                        inputStart2To = (uint32_t)strtoul(line.c_str() + 16, nullptr, 10);
                    } else if (line.rfind("INPUT_START3_FROM=", 0) == 0) {
                        inputStart3From = (uint32_t)strtoul(line.c_str() + 18, nullptr, 10);
                    } else if (line.rfind("INPUT_START3_TO=", 0) == 0) {
                        inputStart3To = (uint32_t)strtoul(line.c_str() + 16, nullptr, 10);
                    } else if (line.rfind("INPUT_START_REPEAT_FROM=", 0) == 0) {
                        inputStartRepeatFrom = (uint32_t)strtoul(line.c_str() + 24, nullptr, 10);
                    } else if (line.rfind("INPUT_START_REPEAT_TO=", 0) == 0) {
                        inputStartRepeatTo = (uint32_t)strtoul(line.c_str() + 22, nullptr, 10);
                    } else if (line.rfind("TAPS=", 0) == 0) {
                        const char *q = line.c_str() + 5;
                        while (*q) {
                            char *e;
                            int32_t fr = (int32_t)strtol(q, &e, 10);
                            if (*e != ':') break;
                            q = e + 1;
                            int32_t tx = (int32_t)strtol(q, &e, 10);
                            if (*e != ':') break;
                            q = e + 1;
                            int32_t ty = (int32_t)strtol(q, &e, 10);
                            g_taps.push_back({fr, tx, ty});
                            q = e;
                            if (*q == ',')
                                q++;
                            else
                                break;
                        }
                    } else if (line.rfind("INPUT_TOUCH0_FROM=", 0) == 0) {
                        g_touchFrom[0] = (uint32_t)atoi(line.c_str() + 18);
                    } else if (line.rfind("INPUT_TOUCH0_TO=", 0) == 0) {
                        g_touchTo[0] = (uint32_t)atoi(line.c_str() + 16);
                    } else if (line.rfind("INPUT_TOUCH0_X=", 0) == 0) {
                        g_touchX[0] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH0_Y=", 0) == 0) {
                        g_touchY[0] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH1_FROM=", 0) == 0) {
                        g_touchFrom[1] = (uint32_t)atoi(line.c_str() + 18);
                    } else if (line.rfind("INPUT_TOUCH1_TO=", 0) == 0) {
                        g_touchTo[1] = (uint32_t)atoi(line.c_str() + 16);
                    } else if (line.rfind("INPUT_TOUCH1_X=", 0) == 0) {
                        g_touchX[1] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH1_Y=", 0) == 0) {
                        g_touchY[1] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH2_FROM=", 0) == 0) {
                        g_touchFrom[2] = (uint32_t)atoi(line.c_str() + 18);
                    } else if (line.rfind("INPUT_TOUCH2_TO=", 0) == 0) {
                        g_touchTo[2] = (uint32_t)atoi(line.c_str() + 16);
                    } else if (line.rfind("INPUT_TOUCH2_X=", 0) == 0) {
                        g_touchX[2] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH2_Y=", 0) == 0) {
                        g_touchY[2] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH3_FROM=", 0) == 0) {
                        g_touchFrom[3] = (uint32_t)atoi(line.c_str() + 18);
                    } else if (line.rfind("INPUT_TOUCH3_TO=", 0) == 0) {
                        g_touchTo[3] = (uint32_t)atoi(line.c_str() + 16);
                    } else if (line.rfind("INPUT_TOUCH3_X=", 0) == 0) {
                        g_touchX[3] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH3_Y=", 0) == 0) {
                        g_touchY[3] = (int16_t)atoi(line.c_str() + 15);
                    } else if (line.rfind("INPUT_TOUCH_REPEAT_FROM=", 0) == 0) {
                        inputTouchRepeatFrom = (uint32_t)strtoul(line.c_str() + 24, nullptr, 10);
                    } else if (line.rfind("INPUT_TOUCH_REPEAT_TO=", 0) == 0) {
                        inputTouchRepeatTo = (uint32_t)strtoul(line.c_str() + 22, nullptr, 10);
                    } else if (line.rfind("INPUT_B_REPEAT3=", 0) == 0) {
                        inputBRepeat3 = (uint32_t)strtoul(line.c_str() + 16, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT3_PERIOD=", 0) == 0) {
                        inputARepeat3Period = (uint32_t)strtoul(line.c_str() + 23, nullptr, 10);
                        if (inputARepeat3Period == 0) inputARepeat3Period = 40;
                    } else if (line.rfind("INPUT_A_REPEAT3_LEN=", 0) == 0) {
                        inputARepeat3Len = (uint32_t)strtoul(line.c_str() + 20, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT3_FROM=", 0) == 0) {
                        inputARepeat3From = (uint32_t)strtoul(line.c_str() + 21, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT3_TO=", 0) == 0) {
                        inputARepeat3To = (uint32_t)strtoul(line.c_str() + 19, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT2_FROM=", 0) == 0) {
                        inputARepeat2From = (uint32_t)strtoul(line.c_str() + 21, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT2_TO=", 0) == 0) {
                        inputARepeat2To = (uint32_t)strtoul(line.c_str() + 19, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT_FROM=", 0) == 0) {
                        inputARepeatFrom = (uint32_t)strtoul(line.c_str() + 20, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT_TO=", 0) == 0) {
                        inputARepeatTo = (uint32_t)strtoul(line.c_str() + 18, nullptr, 10);
                    } else if (line.rfind("INPUT_A_REPEAT_PERIOD=", 0) == 0) {
                        inputARepeatPeriod = (uint32_t)strtoul(line.c_str() + 22, nullptr, 10);
                        if (inputARepeatPeriod == 0) inputARepeatPeriod = 16;
                    } else if (line.rfind("INPUT_A_REPEAT_LEN=", 0) == 0) {
                        inputARepeatLen = (uint32_t)strtoul(line.c_str() + 19, nullptr, 10);
                    } else if (line.rfind("INPUT_UP_FROM=", 0) == 0) {
                        inputUpFrom = (uint32_t)strtoul(line.c_str() + 14, nullptr, 10);
                    } else if (line.rfind("INPUT_UP_TO=", 0) == 0) {
                        inputUpTo = (uint32_t)strtoul(line.c_str() + 12, nullptr, 10);
                    } else if (line.rfind("INPUT_UP2_FROM=", 0) == 0) {
                        inputUp2From = (uint32_t)strtoul(line.c_str() + 15, nullptr, 10);
                    } else if (line.rfind("INPUT_UP2_TO=", 0) == 0) {
                        inputUp2To = (uint32_t)strtoul(line.c_str() + 13, nullptr, 10);
                    } else if (line.rfind("DUMP_VRAM_FROM=", 0) == 0) {
                        vramDumpFrom = (uint32_t)strtoul(line.c_str() + 15, nullptr, 10);
                    } else if (line.rfind("DUMP_VRAM_TO=", 0) == 0) {
                        vramDumpTo = (uint32_t)strtoul(line.c_str() + 13, nullptr, 10);
#endif
                    }
                }
                fclose(f);
                break;
            }
        }

        if (!chosen.empty()) {
            if (!checkpoints.empty() || maxFrames > 0) {
                Settings::fpsLimiter = testFpsLimiter;
                Settings::frameskip = testFrameskip;
#if NOODS_BENCH_HW
                mkdir("sd:/noods-wii", 0755);
                if (FILE *f = fopen("sd:/noods-wii/bench.txt", "wb")) {
                    fprintf(f, "BENCH_START rom=%s maxFrames=%u fpsLimiter=%d\n", chosen.c_str(), maxFrames,
                            testFpsLimiter);
                    fclose(f);
                }
#else
                if (FILE *f = fopen("sd:/g2_state.log", "wb"))
                    fclose(f);
                else
                    SYS_Report("[NOODS] g2_state.log: errno %d\n", errno);
#endif
            }
#if NOODS_JIT
            if (poolLimitWords > 0) {
                ArmPpcJit::setPoolLimitWords(poolLimitWords);
            }
#endif
            PPCIrqState st = PPCIrqLockByMsr();
            romToLoadPath = chosen;
            romLoaded = false;
            triggerRomLoad = true;
            showFileBrowser = false;
            PPCIrqUnlockByMsr(st);
            SYS_Report("[NOODS] AUTOBOOT path=%s maxFrames=%u poolLimitWords=%u\n", chosen.c_str(), maxFrames,
                       poolLimitWords);
        }
    }

#if NOODS_G2_SCRIPTED_INPUT
    // Screenshot at every checkpoint so one run documents the whole progression.
    static void dumpFbAtFrame(uint32_t frame)
    {
        char name[64];
        snprintf(name, sizeof(name), "sd:/fb_cp%u.bin", frame);
        if (FILE *ff = fopen(name, "wb")) {
            fwrite(g_lastFrame, sizeof(uint32_t), NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT * 2, ff);
            fclose(ff);
        }
    }
#endif

    static bool isCheckpoint(uint32_t frame)
    {
        if (maxFrames > 0 && frame == maxFrames) return true;
        for (uint32_t c : checkpoints) {
            if (c == frame) return true;
        }
        return false;
    }

    static void dumpCpuLine(FILE *f, const char *label, Interpreter &cpu)
    {
        uint32_t spsrVal = cpu.spsr ? *cpu.spsr : 0;
        fprintf(
            f,
            "%s cpsr=%08X spsr=%08X pc=%08X pipe0=%08X pipe1=%08X halted=%u ime=%u ie=%08X irf=%08X postFlg=%u cycles=%u",
            label, cpu.cpsr, spsrVal, *cpu.registers[15], cpu.pipeline[0], cpu.pipeline[1], (unsigned)cpu.halted,
            (unsigned)cpu.ime, cpu.ie, cpu.irf, (unsigned)cpu.postFlg, cpu.cycles);
        for (int r = 0; r < 16; r++) {
            fprintf(f, " r%d=%08X", r, cpu.registers[r] ? *cpu.registers[r] : cpu.registersUsr[r]);
        }
        for (int r = 0; r < 16; r++) {
            fprintf(f, " usr%d=%08X", r, cpu.registersUsr[r]);
        }
        fprintf(f, " svc13=%08X svc14=%08X irq13=%08X irq14=%08X fiq13=%08X fiq14=%08X\n", cpu.registersSvc[0],
                cpu.registersSvc[1], cpu.registersIrq[0], cpu.registersIrq[1], cpu.registersFiq[5],
                cpu.registersFiq[6]);
    }

    static void onFrameEnd(Core *core, uint64_t frameTicks)
    {
        {
            g_setGx3D = (uint32_t)Settings::gx3D;
            g_setThr3D = (uint32_t)Settings::threaded3D;
            g_setHi3D = (uint32_t)Settings::highRes3D;
            struct mallinfo mi = mallinfo();
            g_heapUsed = (uint32_t)mi.uordblks;
            g_heapArena = (uint32_t)mi.arena;
            g_heapFree = (uint32_t)mi.fordblks;
            g_a2Hi = (uint32_t)(uintptr_t)SYS_GetArena2Hi();
            g_a2Lo = (uint32_t)(uintptr_t)SYS_GetArena2Lo();
            g_a1Hi = (uint32_t)(uintptr_t)SYS_GetArena1Hi();
            g_a1Lo = (uint32_t)(uintptr_t)SYS_GetArena1Lo();
            g_a2Free = (uint32_t)((uintptr_t)SYS_GetArena2Hi() - (uintptr_t)SYS_GetArena2Lo());
        }
        currentFrame++;
#if NOODS_JIT_CHURN_STATS
        {
            extern uint32_t g_churnFrame;
            g_churnFrame = currentFrame;
        }
#endif
        if (currentFrame == 1) startTick = PPCGetTickCount();
        uint64_t frameUs = PPCTicksToUs(frameTicks);
        accumFrameUs += frameUs;

        Memory &mem = core->memory;
#if NOODS_G2_SCRIPTED_INPUT
        if (vramDumpFrom > 0 && currentFrame >= vramDumpFrom && currentFrame <= vramDumpTo) {
            if (FILE *vf = fopen("sd:/vramA_frames.bin", "ab")) {
                uint8_t frameBytes[4] = {(uint8_t)(currentFrame >> 0), (uint8_t)(currentFrame >> 8),
                                         (uint8_t)(currentFrame >> 16), (uint8_t)(currentFrame >> 24)};
                fwrite(frameBytes, 1, sizeof(frameBytes), vf);
                fwrite(mem.ram + 0x3F0400, 1, 20 * sizeof(uint32_t), vf);
                fwrite(mem.vramA, 1, sizeof(mem.vramA), vf);
                fflush(vf);
                fclose(vf);
            }
        }
#endif
        static uint32_t s_minA2Free = 0xFFFFFFFFu;
        {
            const uintptr_t a2l = (uintptr_t)SYS_GetArena2Lo(), a2h = (uintptr_t)SYS_GetArena2Hi();
            const uint32_t a2f = (a2h > a2l) ? (uint32_t)(a2h - a2l) : 0u;
            if (a2f < s_minA2Free) s_minA2Free = a2f;
        }
        if (!isCheckpoint(currentFrame)) return;

        uint64_t hRam = 0, hWram = 0, hItcm = 0, hDtcm = 0, hWram7 = 0, hPal = 0, hOam = 0, hVram = 0, hTotalMem = 0;
        uint64_t hFbTop = 0, hFbBot = 0, hFbAll = 0;
        size_t scrPixels = NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT;
        if (!noCkptHash) {
            size_t ramLen = core->gbaMode ? 0x40000 : 0x400000;
            hRam = fnv1a64(mem.ram, ramLen);
            hWram = fnv1a64(mem.wram, sizeof(mem.wram));
            hItcm = fnv1a64(mem.instrTcm, sizeof(mem.instrTcm));
            hDtcm = fnv1a64(mem.dataTcm, sizeof(mem.dataTcm));
            hWram7 = fnv1a64(mem.wram7, sizeof(mem.wram7));
            hPal = fnv1a64(mem.palette, sizeof(mem.palette));
            hOam = fnv1a64(mem.oam, sizeof(mem.oam));
            hVram = fnv1a64(mem.vramA, sizeof(mem.vramA));
            hVram = fnv1a64(mem.vramB, sizeof(mem.vramB), hVram);
            hVram = fnv1a64(mem.vramC, sizeof(mem.vramC), hVram);
            hVram = fnv1a64(mem.vramD, sizeof(mem.vramD), hVram);
            hVram = fnv1a64(mem.vramE, sizeof(mem.vramE), hVram);
            hVram = fnv1a64(mem.vramF, sizeof(mem.vramF), hVram);
            hVram = fnv1a64(mem.vramG, sizeof(mem.vramG), hVram);
            hVram = fnv1a64(mem.vramH, sizeof(mem.vramH), hVram);
            hVram = fnv1a64(mem.vramI, sizeof(mem.vramI), hVram);

            hTotalMem = hRam ^ (hWram << 1) ^ (hItcm << 2) ^ (hDtcm << 3) ^ (hWram7 << 4) ^ (hPal << 5) ^ (hOam << 6) ^
                        (hVram << 7);

            if (g_lastFrameIsTex) {
                core->gpu.peekFrame(tempBuffer);
                g_lastFrame = tempBuffer;
                g_lastFrameIsTex = false;
            }
            hFbTop = fnv1a64(g_lastFrame, scrPixels * sizeof(uint32_t));
            hFbBot = fnv1a64(g_lastFrame + scrPixels, scrPixels * sizeof(uint32_t));
            hFbAll = fnv1a64(g_lastFrame, scrPixels * 2 * sizeof(uint32_t));
        }

#if NOODS_BENCH_HW
        if (FILE *f = fopen("sd:/noods-wii/bench.txt", "ab")) {
#else
        if (FILE *f = fopen("sd:/g2_state.log", "ab")) {
#endif
            fprintf(f, "=== CHECKPOINT FRAME %u ===\n", currentFrame);
            fprintf(f, "CYCLES global=%u arm9=%u arm7=%u gbaMode=%d\n", core->globalCycles, core->interpreter[0].cycles,
                    core->interpreter[1].cycles, (int)core->gbaMode);
            core->cp15.dumpMpu(f);
            for (int e = 0; e < 2; e++) {
                Gpu2D &g = core->gpu2D[e];
                fprintf(
                    f, "GPU2D%c dispcnt=%08X bg=%04X,%04X,%04X,%04X bld=%04X alpha=%04X win=%04X,%04X bright=%04X\n",
                    'A' + e, (unsigned)g.readDispCnt(), g.readBgCnt(0), g.readBgCnt(1), g.readBgCnt(2), g.readBgCnt(3),
                    g.readBldCnt(), g.readBldAlpha(), g.readWinIn(), g.readWinOut(), g.readMasterBright());
            }
            fprintf(
                f,
                "EVENTS cp15ctrl=%u tcm=%u wramcnt=%u vram=%u tblClear=%u compiled=%u poolWrap=%u runSwitch=%u evict=%u smcDrop=%u samePc=%u why=%08X\n",
                g_evCnt[0], g_evCnt[1], g_evCnt[2], g_evCnt[3], g_evCnt[4], g_evCnt[5], g_evCnt[6], g_evCnt[7],
                g_evCnt[8], g_evCnt[9], g_evCnt[11], g_evCnt[10]);
            dumpCpuLine(f, "ARM9", core->interpreter[0]);
            dumpCpuLine(f, "ARM7", core->interpreter[1]);
#if NOODS_G2_SCRIPTED_INPUT
#if !NOODS_BENCH_HW
            if (!noCkptHash) dumpFbAtFrame(currentFrame);
#endif
            fprintf(
                f, "SCRIPT_INPUT frame=%u key=%04X ext=%04X right=%u:%u,%u:%u,%u:%u start=%u:%u,%u:%u up=%u:%u,%u:%u\n",
                currentFrame, core->input.readKeyInput(), core->input.readExtKeyIn(), inputRightFrom, inputRightTo,
                inputRight2From, inputRight2To, inputRight3From, inputRight3To, inputStartFrom, inputStartTo,
                inputStart2From, inputStart2To, inputUpFrom, inputUpTo, inputUp2From, inputUp2To);
#endif
            if (!noCkptHash) {
                fprintf(
                    f,
                    "MEM_HASH ram=%016llX wram=%016llX itcm=%016llX dtcm=%016llX wram7=%016llX pal=%016llX vram=%016llX oam=%016llX total=%016llX\n",
                    (unsigned long long)hRam, (unsigned long long)hWram, (unsigned long long)hItcm,
                    (unsigned long long)hDtcm, (unsigned long long)hWram7, (unsigned long long)hPal,
                    (unsigned long long)hVram, (unsigned long long)hOam, (unsigned long long)hTotalMem);
                fprintf(f, "FB_HASH top=%016llX bottom=%016llX combined=%016llX\n", (unsigned long long)hFbTop,
                        (unsigned long long)hFbBot, (unsigned long long)hFbAll);
            } else {
                fprintf(f, "FB_HASH skipped=1\n");
            }
            fprintf(f, "TEST_SETTINGS fps_limiter=%d frameskip=%d\n", Settings::fpsLimiter, Settings::frameskip);
            {
                extern uint32_t g_gbaAffineStats[3];
                fprintf(f, "GBA_AFFINE_VERIFY lines=%u mismatches=%u bypassed_lines=%u\n", g_gbaAffineStats[0],
                        g_gbaAffineStats[1], g_gbaAffineStats[2]);
            }
            {
                extern uint32_t g_dsObjStats[8];
                fprintf(f, "DS_OBJ four=%u eight=%u affine=%u window=%u passes=%u wrong=%u ext=%u reserved=%u\n",
                        g_dsObjStats[0], g_dsObjStats[1], g_dsObjStats[2], g_dsObjStats[3], g_dsObjStats[4],
                        g_dsObjStats[5], g_dsObjStats[6], g_dsObjStats[7]);
            }
            {
                extern uint32_t g_soloTextStats[6];
                fprintf(f, "SOLO_TEXT calls=%u four=%u eight=%u raw=%u wrong_pixels=%u wrong_raw=%u\n",
                        g_soloTextStats[0], g_soloTextStats[1], g_soloTextStats[2], g_soloTextStats[3],
                        g_soloTextStats[4], g_soloTextStats[5]);
            }
#if NOODS_OBJ_CACHE_VERIFY
            {
                extern uint32_t g_objCacheVerifyStats[4];
                fprintf(f, "OBJ_CACHE_VERIFY d3d_hits=%u d3d_mismatch=%u m5_hits=%u m5_mismatch=%u\n",
                        g_objCacheVerifyStats[0], g_objCacheVerifyStats[1], g_objCacheVerifyStats[2],
                        g_objCacheVerifyStats[3]);
            }
#endif
#if NOODS_GX_NORMAL_VERIFY
            {
                extern uint32_t g_gxNormalMathStats[4];
                fprintf(f, "GX_NORMAL_MATH eligible=%u fallback=%u checked=%u mismatch=%u\n", g_gxNormalMathStats[0],
                        g_gxNormalMathStats[1], g_gxNormalMathStats[2], g_gxNormalMathStats[3]);
            }
#endif
#if NOODS_DMA_GXFIFO_STATS
            {
                extern uint32_t g_dmaGxStats[12];
                fprintf(
                    f,
                    "DMA_GX mode7=%u units=%u eligible=%u fast=%u notfixed=%u notport=%u notword=%u checked=%u mapped_calls=%u mapped_words=%u compared=%u mismatches=%u\n",
                    g_dmaGxStats[0], g_dmaGxStats[1], g_dmaGxStats[2], g_dmaGxStats[3], g_dmaGxStats[4],
                    g_dmaGxStats[5], g_dmaGxStats[6], g_dmaGxStats[7], g_dmaGxStats[8], g_dmaGxStats[9],
                    g_dmaGxStats[10], g_dmaGxStats[11]);
            }
#endif
#if NOODS_MPU_PURE_JIT && NOODS_MPU_PATH_STATS
            {
                extern uint32_t g_mpuPureJitStats[4];
                fprintf(f, "MPU_PURE_JIT marked=%u fast=%u slow=%u blocked=%u\n", g_mpuPureJitStats[0],
                        g_mpuPureJitStats[1], g_mpuPureJitStats[2], g_mpuPureJitStats[3]);
            }
#endif
#if NOODS_MPU_CACHE_VERIFY
            {
                extern uint32_t g_mpuPageCacheStats[3];
                fprintf(f, "MPU_CACHE accesses=%u samples=%u mismatches=%u\n", g_mpuPageCacheStats[0],
                        g_mpuPageCacheStats[1], g_mpuPageCacheStats[2]);
            }
#endif
#if NOODS_MPU_PATH_STATS
            {
                extern uint32_t g_mpuPureFastStats[3];
                fprintf(f, "MPU_PURE arm=%u thumb=%u false=%u\n", g_mpuPureFastStats[0], g_mpuPureFastStats[1],
                        g_mpuPureFastStats[2]);
            }
#else
            fprintf(f, "MPU_PATH_STATS enabled=0 counters=disabled\n");
#endif
            {
                if (ndsCore) {
                    uint32_t d[10];
                    ndsCore->gpu3D.debugState(d);
                    fprintf(
                        f,
                        "GX_STATE state=%u raw_entries=%u raw_words=%u dec=%08X pipe=%u fifo=%u stat=%08X gxfifo=%08X cnt=%u head=%u\n",
                        d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8], d[9]);
                }
                extern uint32_t g_gxSpanStats[4];
                fprintf(f, "GX_SPANS polygons=%u rows=%u emitted=%u ineligible=%u\n", g_gxSpanStats[0],
                        g_gxSpanStats[1], g_gxSpanStats[2], g_gxSpanStats[3]);
            }
            {
                extern uint32_t g_gxAccuracyRoutes[5];
                fprintf(f, "GX_ACCURACY gx_frames=%u sw_fallback_frames=%u effect=%u wire_shadow=%u horizontal=%u\n",
                        g_gxAccuracyRoutes[0], g_gxAccuracyRoutes[1], g_gxAccuracyRoutes[2], g_gxAccuracyRoutes[3],
                        g_gxAccuracyRoutes[4]);
            }
            {
                extern uint32_t g_gxDeltaStats[12];
                fprintf(
                    f,
                    "GX_DELTA frames=%u corrected_px=%u critical_polys=%u skipped=%u rows=%u full=%u cached=%u misses=%u budget=%u max_polys=%u max_critical=%u max_rows=%u\n",
                    g_gxDeltaStats[0], g_gxDeltaStats[1], g_gxDeltaStats[2], g_gxDeltaStats[3], g_gxDeltaStats[4],
                    g_gxDeltaStats[5], g_gxDeltaStats[6], g_gxDeltaStats[7], g_gxDeltaStats[8], g_gxDeltaStats[9],
                    g_gxDeltaStats[10], g_gxDeltaStats[11]);
            }
#if NOODS_V161_GX_OVERLAY
            {
                extern uint32_t g_gxOverlayActive, g_gxOverlayBudgetSkip, g_gxOverlayRunCount, g_gxOverlayStats[8];
                fprintf(
                    f,
                    "GX_OVERLAY active=%u budget_skip=%u frames=%u runs=%u pixels=%u cached=%u rebuilt=%u budget=%u max_runs=%u skipped=%u queued_runs=%u\n",
                    g_gxOverlayActive, g_gxOverlayBudgetSkip, g_gxOverlayStats[0], g_gxOverlayStats[1],
                    g_gxOverlayStats[2], g_gxOverlayStats[3], g_gxOverlayStats[4], g_gxOverlayStats[5],
                    g_gxOverlayStats[6], g_gxOverlayStats[7], g_gxOverlayRunCount);
            }
#endif
            {
                extern uint32_t g_gx3dDbg[8];
                fprintf(f, "GX3D shadowPolys=%u shadowPx=%u z0=%06X id0=%02X zraw=%08X emptyFast=%u frames=%u\n",
                        g_gx3dDbg[0], g_gx3dDbg[1], g_gx3dDbg[2], g_gx3dDbg[3], g_gx3dDbg[4], g_gx3dDbg[5],
                        g_gx3dDbg[6]);
            }
            {
                extern uint32_t g_gxDirect3DStats[4];
                fprintf(f, "DIRECT_GX3D frames=%u hwShadows=%u lazyUnpacks=%u presents=%u\n", g_gxDirect3DStats[0],
                        g_gxDirect3DStats[1], g_gxDirect3DStats[2], g_gxDirect3DStats[3]);
            }
            {
                const uintptr_t a1l = (uintptr_t)SYS_GetArena1Lo(), a1h = (uintptr_t)SYS_GetArena1Hi(),
                                a2l = (uintptr_t)SYS_GetArena2Lo(), a2h = (uintptr_t)SYS_GetArena2Hi();
                fprintf(f, "MEM_HEADROOM a1free=%u a2free=%u\n", (unsigned)(a1h > a1l ? a1h - a1l : 0u),
                        (unsigned)(a2h > a2l ? a2h - a2l : 0u));
            }
            {
                extern uint32_t g_gx3dTexAllocFail;
                extern uint32_t g_gxAccuracyRoutes[5];
                extern uint32_t g_gxDirectM5Stats[5];
#if NOODS_GX_HW_TNL
                extern uint32_t g_gxHwTnlStats[8];
                const uint32_t gxFb = g_gxAccuracyRoutes[1] + g_gxDirectM5Stats[1] + g_gxHwTnlStats[1];
#else
                const uint32_t gxFb = g_gxAccuracyRoutes[1] + g_gxDirectM5Stats[1];
#endif
                fprintf(f, "DISPLAY_GATE texAllocFail=%u gxFallbacks=%u minA2Free=%u\n", (unsigned)g_gx3dTexAllocFail,
                        (unsigned)gxFb, (unsigned)s_minA2Free);
            }
            {
                extern uint32_t g_gxDirectM5Stats[5];
                fprintf(f, "DIRECT_GXM5 frames=%u fallbacks=%u bakes=%u presents=%u prioBackfills=%u\n",
                        g_gxDirectM5Stats[0], g_gxDirectM5Stats[1], g_gxDirectM5Stats[2], g_gxDirectM5Stats[3],
                        g_gxDirectM5Stats[4]);
            }
#if NOODS_GX_HW_TNL
#if defined(NOODS_HWTNL_LIST_HASH) && NOODS_HWTNL_LIST_HASH
            {
                extern uint64_t g_hwTnlListHash;
                fprintf(f, "HW_TNL_LISTS hash=%016llX\n", (unsigned long long)g_hwTnlListHash);
            }
#endif
            {
                extern uint32_t g_gxHwTnlStats[8];
                fprintf(f,
                        "HW_TNL frames=%u fallbacks=%u batches=%u verts=%u skinned=%u fbMask=%u posMtx=%u projMtx=%u\n",
                        g_gxHwTnlStats[0], g_gxHwTnlStats[1], g_gxHwTnlStats[2], g_gxHwTnlStats[3], g_gxHwTnlStats[4],
                        g_gxHwTnlStats[5], g_gxHwTnlStats[6], g_gxHwTnlStats[7]);
            }
#endif
            {
                extern uint32_t g_gxIndexedStats[8];
                fprintf(f, "GX_INDEXED fmt2=%u fmt3=%u fmt4=%u binds=%u verified=%u wrong=%u fallback=%u texels=%u\n",
                        g_gxIndexedStats[0], g_gxIndexedStats[1], g_gxIndexedStats[2], g_gxIndexedStats[3],
                        g_gxIndexedStats[4], g_gxIndexedStats[5], g_gxIndexedStats[6], g_gxIndexedStats[7]);
            }
            {
                extern uint32_t g_gx2dSelfTest[2];
                fprintf(f, "GX_2D_SELFTEST compared=%u wrong=%u\n", g_gx2dSelfTest[0], g_gx2dSelfTest[1]);
            }
#if NOODS_GX_2D_BATCH
            {
                extern uint32_t g_gx2dBatchStats[2];
                fprintf(f, "GX_2D_BATCH runs=%u quads=%u\n", g_gx2dBatchStats[0], g_gx2dBatchStats[1]);
            }
#endif
#ifdef NOODS_V180_PROFILE
            {
                extern uint32_t g_gx2dCommands[4];
                fprintf(f, "GX_2D_COMMAND tlut_uploads=%u texture_loads=%u backdrop_quads=%u tev_orders=%u\n",
                        g_gx2dCommands[0], g_gx2dCommands[1], g_gx2dCommands[2], g_gx2dCommands[3]);
            }
            {
                extern uint64_t g_gx2dTicks[8];
                fprintf(
                    f,
                    "GX_2D_US queue=%llu row_flush=%llu atlas_pack=%llu atlas_flush=%llu submit=%llu wait=%llu unpack=%llu lock=%llu\n",
                    (unsigned long long)PPCTicksToUs(g_gx2dTicks[0]), (unsigned long long)PPCTicksToUs(g_gx2dTicks[1]),
                    (unsigned long long)PPCTicksToUs(g_gx2dTicks[2]), (unsigned long long)PPCTicksToUs(g_gx2dTicks[3]),
                    (unsigned long long)PPCTicksToUs(g_gx2dTicks[4]), (unsigned long long)PPCTicksToUs(g_gx2dTicks[5]),
                    (unsigned long long)PPCTicksToUs(g_gx2dTicks[6]), (unsigned long long)PPCTicksToUs(g_gx2dTicks[7]));
            }
#endif
#if NOODS_GX_2D_BITMAP
            fprintf(f, "GX_BITMAP lines=%u compared=%u wrong=%u passes=%u\n", g_gxBitmapStats[0], g_gxBitmapStats[1],
                    g_gxBitmapStats[2], g_gxBitmapStats[3]);
#endif
            fprintf(f, "GX_2D lines=%u backgrounds=%u passes=%u compared=%u wrong=%u four=%u eight=%u allocfail=%u\n",
                    g_gx2dStats[0], g_gx2dStats[1], g_gx2dStats[2], g_gx2dStats[3], g_gx2dStats[4], g_gx2dStats[5],
                    g_gx2dStats[6], g_gx2dStats[7]);
#if NOODS_FOG_BLEND_VERIFY
            {
                extern uint64_t g_fogBlendVerify[4];
                fprintf(f, "FOG_BLEND_VERIFY compared=%llu zero=%llu alpha_only=%llu mismatches=%llu\n",
                        (unsigned long long)g_fogBlendVerify[0], (unsigned long long)g_fogBlendVerify[1],
                        (unsigned long long)g_fogBlendVerify[2], (unsigned long long)g_fogBlendVerify[3]);
            }
#endif
#if NOODS_FOG_VERIFY
            {
                extern uint64_t g_fogVerify[2];
                fprintf(f, "FOG_VERIFY compared=%llu mismatches=%llu\n", (unsigned long long)g_fogVerify[0],
                        (unsigned long long)g_fogVerify[1]);
            }
#endif
#if NOODS_TEX5_VERIFY
            {
                extern uint64_t g_tex5Verify[2];
                fprintf(f, "TEX5_VERIFY compared=%llu mismatches=%llu\n", (unsigned long long)g_tex5Verify[0],
                        (unsigned long long)g_tex5Verify[1]);
            }
#endif
            fprintf(f, "AUDIO stretch_slices=%u hold_slices=%u\n", (unsigned)g_audStretchSlices,
                    (unsigned)g_audHoldSlices);
            fprintf(f, "PERF frame=%u accum_us=%llu avg_frame_us=%llu\n", currentFrame,
                    (unsigned long long)accumFrameUs, (unsigned long long)(accumFrameUs / currentFrame));
            // Rendered FPS and emulated FPS are different when frameskip is nonzero.
            // Sample the UI's rendered-frame counter separately from Core::fps.
            PPCIrqState frameLock = PPCIrqLockByMsr();
            uint32_t rendered = perf.renderFrameCount;
            PPCIrqUnlockByMsr(frameLock);
            fprintf(
                f,
                "DISPLAY frames=%u rendered=%u produced=%u overwritten=%u core_fps=%d skip=%d elapsed_us=%llu loops=%u render_us=%llu flush_us=%llu vsync_us=%llu\n",
                currentFrame, rendered, framesProduced, framesOverwritten, core->fps, Settings::frameskip,
                (unsigned long long)PPCTicksToUs(PPCGetTickCount() - startTick), videoLoopCount,
                (unsigned long long)PPCTicksToUs(videoRenderTicks), (unsigned long long)PPCTicksToUs(videoFlushTicks),
                (unsigned long long)PPCTicksToUs(videoVsyncTicks));
            Wii_VideoDumpTiming(f);
#if NOODS_JIT
            ArmPpcJit::dumpStats(f);
#if NOODS_GBA_ISLAND_STATS
            {
                extern void dumpGbaIslandStats(FILE *);
                dumpGbaIslandStats(f);
            }
#if NOODS_GBA_THUMB_ISLAND
            {
                extern void dumpGbaThumbIslandStats(FILE *);
                dumpGbaThumbIslandStats(f);
            }
#endif
#endif
#else
            fprintf(f, "JIT_STATS enabled=0\n");
#endif
#if NOODS_CMD_PROFILE
            {
                extern uint32_t g_cmdTicks[128], g_cmdCnt[128], g_nrm[16];
                fprintf(
                    f,
                    "NRM hit=%u fast=%u slow=%u fastIdxSet=%u dirNotSmall=%u lights0..4=%u,%u,%u,%u,%u flags(sp/dif)=%u,%u,%u,%u\n",
                    g_nrm[0], g_nrm[1], g_nrm[2], g_nrm[3], g_nrm[4], g_nrm[6], g_nrm[7], g_nrm[8], g_nrm[9], g_nrm[10],
                    g_nrm[11], g_nrm[12], g_nrm[13], g_nrm[14]);
                for (int i = 0; i < 128; i++)
                    if (g_cmdCnt[i])
                        fprintf(f, "CMDPROF id=%02X count=%u us=%llu\n", i, g_cmdCnt[i],
                                (unsigned long long)PPCTicksToUs(g_cmdTicks[i]));
            }
#endif
#if NOODS_CMD_PROFILE
            {
                extern uint32_t g_p2d[12], g_p2dN[12];
                for (int i = 0; i < 12; i++)
                    if (g_p2dN[i])
                        fprintf(f, "P2D id=%d count=%u us=%llu\n", i, g_p2dN[i],
                                (unsigned long long)PPCTicksToUs(g_p2d[i]));
            }
#endif
#if NOODS_CMD_PROFILE
            {
                struct HostTimeEnt {
                    uint32_t pc, n;
                    uint64_t t;
                };
                extern HostTimeEnt g_hostTime[8192];
                for (int i = 0; i < 8192; i++)
                    if (g_hostTime[i].pc)
                        fprintf(f, "HT %08X %u %llu\n", g_hostTime[i].pc, g_hostTime[i].n,
                                (unsigned long long)g_hostTime[i].t);
            }
#endif
#if NOODS_CMD_PROFILE
            {
                struct PcSample {
                    uint32_t pc, n;
                };
                extern PcSample g_pcSamples[4096];
                for (int i = 0; i < 4096; i++)
                    if (g_pcSamples[i].pc) fprintf(f, "PCS %08X %u\n", g_pcSamples[i].pc, g_pcSamples[i].n);
            }
#endif
#if NOODS_NDS_TASK_PROFILE
            Interpreter::dumpNdsTaskProfile(f);
#endif
#if NOODS_MODEL_COUNTERS
            ModelCounters::print(f, "MODEL_CORE c=", modelCore);
            Interpreter::dumpModelCounters(f);
            ModelCounters::dumpHistogram(currentFrame);
            ModelCounters::printRegions(f);
            if (ndsCore) {
                // clang-format off
#define NOODS_REGION(member)                                                                                           \
    fprintf(f, "MODEL_REGION name=core." #member " start=%08X size=%u caller=0\n",                                     \
            (unsigned)(uintptr_t)&ndsCore->member, (unsigned)sizeof(ndsCore->member));
                NOODS_REGION(memory)
                NOODS_REGION(gpu)
                NOODS_REGION(gpu2D)
                NOODS_REGION(gpu3D)
                NOODS_REGION(gpu3DRenderer)
                NOODS_REGION(spu)
                NOODS_REGION(interpreter)
                NOODS_REGION(cartridgeNds)
                NOODS_REGION(wifi)
                NOODS_REGION(cp15)
                NOODS_REGION(dma)
                NOODS_REGION(timers)
                NOODS_REGION(events)
                NOODS_REGION(tasks)
#undef NOODS_REGION
                // clang-format on
            }
#endif
#ifdef NOODS_V180_PROFILE
            fprintf(
                f,
                "PROFILE us 2d=%llu gba2d=%llu 3d=%llu scan1=%llu finish=%llu polygon=%llu edge=%llu clear=%llu calls poly=%llu linear=%llu dda=%llu fallback=%llu 2d=%llu gba=%llu 3d=%llu\n",
                (unsigned long long)PPCTicksToUs(g_v180Profile[0]), (unsigned long long)PPCTicksToUs(g_v180Profile[1]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[2]), (unsigned long long)PPCTicksToUs(g_v180Profile[3]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[4]), (unsigned long long)PPCTicksToUs(g_v180Profile[5]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[6]), (unsigned long long)PPCTicksToUs(g_v180Profile[7]),
                (unsigned long long)g_v180Profile[8], (unsigned long long)g_v180Profile[9],
                (unsigned long long)g_v180Profile[10], (unsigned long long)g_v180Profile[11],
                (unsigned long long)g_v180Profile[12], (unsigned long long)g_v180Profile[13],
                (unsigned long long)g_v180Profile[14]);
            fprintf(
                f,
                "GBA2D_PROFILE us affine=%llu objects=%llu text=%llu window=%llu objectList=%llu bitmap=%llu blend=%llu\n",
                (unsigned long long)PPCTicksToUs(g_v180Profile[16]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[17]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[18]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[19]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[20]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[21]),
                (unsigned long long)PPCTicksToUs(g_v180Profile[22]));
#endif
            fflush(f);
            fclose(f);
        }

        if (maxFrames > 0 && currentFrame == maxFrames) {
            mem.syncMgbaLogToSd(false);
#if !NOODS_BENCH_HW
            if (FILE *mf = fopen("sd:/mem_dump.bin", "wb")) {
                fwrite(mem.wram, 1, sizeof(mem.wram), mf);
                fwrite(mem.instrTcm, 1, sizeof(mem.instrTcm), mf);
                fwrite(mem.dataTcm, 1, sizeof(mem.dataTcm), mf);
                fwrite(mem.wram7, 1, sizeof(mem.wram7), mf);
                fwrite(mem.palette, 1, sizeof(mem.palette), mf);
                fwrite(mem.oam, 1, sizeof(mem.oam), mf);
                fwrite(mem.ram, 1, (NOODS_FULL_RAM_DUMP || !core->gbaMode) ? 0x400000 : 0x40000, mf);
                fflush(mf);
                fclose(mf);
            }
            if (FILE *ff = fopen("sd:/fb_dump.bin", "wb")) {
                fwrite(g_lastFrame, sizeof(uint32_t), scrPixels * 2, ff);
                fflush(ff);
                fclose(ff);
            }
#endif
#if NOODS_JIT_CHURN_STATS
            if (FILE *cf = fopen("sd:/jit_compiles.bin", "wb")) {
                extern void churnDumpLog(FILE *);
                churnDumpLog(cf);
                fclose(cf);
            }
            {
                FILE *pf = fopen("sd:/jit_pool.bin", "wb");
                FILE *tf = fopen("sd:/jit_table.bin", "wb");
                if (pf && tf) ArmPpcJit::churnDumpPool(pf, tf);
                if (pf) fclose(pf);
                if (tf) fclose(tf);
            }
#endif
#if NOODS_MODEL_COUNTERS
            if (FILE *cf = fopen("sd:/model_frames.bin", "wb")) {
                fwrite(modelPerFrame, sizeof(modelPerFrame[0]), std::min(currentFrame, MODEL_FRAMES), cf);
                fclose(cf);
            }
#endif
            fatUnmount("sd");
            fatInitDefault();
        }

        SYS_Report("[NOODS] CHECKPOINT frame=%u cyc=%u mem=%016llX fb=%016llX us=%llu\n", currentFrame,
                   core->globalCycles, (unsigned long long)hTotalMem, (unsigned long long)hFbAll,
                   (unsigned long long)accumFrameUs);

#if NOODS_LIBWIIUPDATE
        // Harness only: shows whether the launch check is still running, found
        // nothing, failed (no network) or is waiting on a notice.
        SYS_Report("[NOODS] UPDATE state=%d\n", (int)WIIUPDATE_State());
#endif
        if (maxFrames > 0 && currentFrame >= maxFrames) {
            SYS_Report("[NOODS] MAX_FRAMES_DONE frame=%u\n", currentFrame);
            runEmulatorThread = false;
        }
    }
};

#if NOODS_G2_SCRIPTED_INPUT
std::vector<std::array<int32_t, 3>> NoodsTestHarness::g_taps;
int16_t NoodsTestHarness::g_touchX[4] = {128, 128, 128, 128};
int16_t NoodsTestHarness::g_touchY[4] = {96, 96, 96, 96};
uint32_t NoodsTestHarness::g_touchFrom[4] = {};
uint32_t NoodsTestHarness::g_touchTo[4] = {};
#endif
uint32_t NoodsTestHarness::maxFrames = 0;
std::vector<uint32_t> NoodsTestHarness::checkpoints;
uint32_t NoodsTestHarness::poolLimitWords = 0;
bool NoodsTestHarness::noCkptHash = false;
#if NOODS_G2_SCRIPTED_INPUT
uint32_t NoodsTestHarness::inputAFrom = 0, NoodsTestHarness::inputATo = 0;
uint32_t NoodsTestHarness::inputA2From = 0, NoodsTestHarness::inputA2To = 0;
uint32_t NoodsTestHarness::inputRightFrom = 0, NoodsTestHarness::inputRightTo = 0;
uint32_t NoodsTestHarness::inputRight2From = 0, NoodsTestHarness::inputRight2To = 0;
uint32_t NoodsTestHarness::inputRight3From = 0, NoodsTestHarness::inputRight3To = 0;
uint32_t NoodsTestHarness::inputStartFrom = 0, NoodsTestHarness::inputStartTo = 0;
uint32_t NoodsTestHarness::inputStart2From = 0, NoodsTestHarness::inputStart2To = 0;
uint32_t NoodsTestHarness::inputStart3From = 0, NoodsTestHarness::inputStart3To = 0;
uint32_t NoodsTestHarness::inputStartRepeatFrom = 0, NoodsTestHarness::inputStartRepeatTo = 0;
uint32_t NoodsTestHarness::inputTouchRepeatFrom = 0, NoodsTestHarness::inputTouchRepeatTo = 0;
uint32_t NoodsTestHarness::inputARepeat2From = 0, NoodsTestHarness::inputARepeat2To = 0,
         NoodsTestHarness::inputARepeat3From = 0, NoodsTestHarness::inputARepeat3To = 0,
         NoodsTestHarness::inputARepeat3Period = 40, NoodsTestHarness::inputARepeat3Len = 3,
         NoodsTestHarness::inputBRepeat3 = 0;
uint32_t NoodsTestHarness::inputARepeatFrom = 0, NoodsTestHarness::inputARepeatTo = 0,
         NoodsTestHarness::inputARepeatLen = 2, NoodsTestHarness::inputARepeatPeriod = 16;
uint32_t NoodsTestHarness::inputUpFrom = 0, NoodsTestHarness::inputUpTo = 0;
uint32_t NoodsTestHarness::inputUp2From = 0, NoodsTestHarness::inputUp2To = 0;
uint32_t NoodsTestHarness::vramDumpFrom = 0, NoodsTestHarness::vramDumpTo = 0;
#endif
uint32_t NoodsTestHarness::currentFrame = 0;
uint64_t NoodsTestHarness::startTick = 0;
uint64_t NoodsTestHarness::accumFrameUs = 0;
#if NOODS_MODEL_COUNTERS
ModelCounters::Totals NoodsTestHarness::modelCore;
uint32_t NoodsTestHarness::modelPerFrame[NoodsTestHarness::MODEL_FRAMES][ModelCounters::COUNT];
#endif

// Extern declaration kept in sync with wii_video.cpp cursor globals.
float g_wiiCursorMirrorUnused = 0.0f;

static void StopAndDeleteCore()
{
    {
        PPCIrqState st = PPCIrqLockByMsr();
        romLoaded = false;
        newFrameReady = false;
        PPCIrqUnlockByMsr(st);
    }
    PPCCompilerBarrier();
    while (g_audioBusy)
        KThreadSleepMs(1);
    memset(s_spuStaging, 0, sizeof(s_spuStaging));
    if (ndsCore) {
        ndsCore->cartridgeNds.writeSave();
        ndsCore->cartridgeGba.writeSave();
        delete ndsCore;
        ndsCore = nullptr;
        // These process-global caches otherwise retain megabytes between ROMs.
        // All renderer work has joined and GX finish operations have fenced.
        gx2dReleaseCaches();
        extern void gx3dReleaseCaches();
        gx3dReleaseCaches();
    }
}

static sptr EmulatorThreadMain(void * /*arg*/)
{
    const size_t pixelCount = NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT * 2;

    while (runEmulatorThread) {
        if (triggerRomUnload) {
            StopAndDeleteCore();
            PPCIrqState st = PPCIrqLockByMsr();
            triggerRomUnload = false;
            romLoading = false;
            PPCIrqUnlockByMsr(st);
        }

        if (triggerRomLoad) {
            std::string loadPath;
            {
                PPCIrqState st = PPCIrqLockByMsr();
                loadPath = romToLoadPath;
                triggerRomLoad = false;
                triggerRomUnload = false;
                romLoading = true;
                PPCIrqUnlockByMsr(st);
            }

            StopAndDeleteCore();

            std::string ndsRom, gbaRom;
            size_t extPos = loadPath.find_last_of('.');
            if (extPos != std::string::npos) {
                std::string ext = loadPath.substr(extPos);
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                if (ext == ".gba" || ext == ".agb")
                    gbaRom = loadPath;
                else
                    ndsRom = loadPath;
            }
            if (!ndsRom.empty()) Mic::open(); // one search per game when none is connected

            Settings::frameskip = Settings::FRAMESKIP_VALUES[Settings::frameskipToIndex(Settings::frameskip)];

            const char *errMsg = nullptr;
            try {
                ndsCore = new Core(ndsRom, gbaRom);
#if NOODS_G2_SCRIPTED_INPUT
                NoodsTestHarness::exportPcPointers(ndsCore);
#endif
                if (!tempBuffer) {
                    const size_t n = NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT * 8u * sizeof(uint32_t);
                    tempBuffer = (uint32_t *)Noods_MEM2_Alloc(n);
                    if (!tempBuffer) {
                        delete ndsCore;
                        ndsCore = nullptr;
                        throw std::bad_alloc();
                    }
                    memset(tempBuffer, 0, n);
                    g_lastFrame = tempBuffer;
                }
#if NOODS_TEST_MEM_DIAG
                SYS_Report("[NOODS] TEST_CORE_READY\n");
#endif
                PPCIrqState st = PPCIrqLockByMsr();
                romLoaded = true;
                romLoading = false;
                PPCIrqUnlockByMsr(st);
            } catch (CoreError ce) {
#if NOODS_TEST_MEM_DIAG
                SYS_Report("[NOODS] TEST_CORE_ERROR code=%d\n", (int)ce);
#endif
                ndsCore = nullptr;
                errMsg = (ce == ERROR_BIOS)   ? "Missing BIOS file"
                         : (ce == ERROR_FIRM) ? "Missing firmware"
                                              : "Failed reading ROM";
            } catch (std::bad_alloc &) {
#if NOODS_TEST_MEM_DIAG
                SYS_Report("[NOODS] TEST_CORE_BAD_ALLOC\n");
#endif
                ndsCore = nullptr;
                errMsg = "Out of memory loading ROM";
            } catch (...) {
#if NOODS_TEST_MEM_DIAG
                SYS_Report("[NOODS] TEST_CORE_UNKNOWN_EXCEPTION\n");
#endif
                ndsCore = nullptr;
                errMsg = "Failed launching ROM";
            }

            if (errMsg) {
                PPCIrqState st = PPCIrqLockByMsr();
                romLoaded = false;
                romLoading = false;
                s_hideTopMenu = 0;
                showFileBrowser = true;
                g_needBrowserRefresh = true;
                g_browserNotice = errMsg;
                PPCIrqUnlockByMsr(st);
            }
        }

        if (romLoaded && ndsCore) {
            {
                PPCIrqState st = PPCIrqLockByMsr();
                uint16_t buttons = g_ndsButtons;
                bool touching = g_ndsTouching;
                int16_t touchX = g_ndsTouchX;
                int16_t touchY = g_ndsTouchY;
                PPCIrqUnlockByMsr(st);

#if NOODS_G2_SCRIPTED_INPUT
                uint32_t f = NoodsTestHarness::currentFrame;
                if ((NoodsTestHarness::inputAFrom && f >= NoodsTestHarness::inputAFrom &&
                     f < NoodsTestHarness::inputATo) ||
                    (NoodsTestHarness::inputA2From && f >= NoodsTestHarness::inputA2From &&
                     f < NoodsTestHarness::inputA2To) ||
                    (NoodsTestHarness::inputARepeatFrom && f >= NoodsTestHarness::inputARepeatFrom &&
                     f < NoodsTestHarness::inputARepeatTo &&
                     ((f - NoodsTestHarness::inputARepeatFrom) % NoodsTestHarness::inputARepeatPeriod) <
                         NoodsTestHarness::inputARepeatLen) ||
                    (NoodsTestHarness::inputARepeat2From && f >= NoodsTestHarness::inputARepeat2From &&
                     f < NoodsTestHarness::inputARepeat2To &&
                     ((f - NoodsTestHarness::inputARepeat2From) % NoodsTestHarness::inputARepeatPeriod) <
                         NoodsTestHarness::inputARepeatLen) ||
                    (NoodsTestHarness::inputARepeat3From && f >= NoodsTestHarness::inputARepeat3From &&
                     f < NoodsTestHarness::inputARepeat3To &&
                     ((f - NoodsTestHarness::inputARepeat3From) % NoodsTestHarness::inputARepeat3Period) <
                         NoodsTestHarness::inputARepeat3Len))
                    buttons |= (1u << NDS_KEY_A);
                if (NoodsTestHarness::inputBRepeat3 && NoodsTestHarness::inputARepeat3From &&
                    f >= NoodsTestHarness::inputARepeat3From && f < NoodsTestHarness::inputARepeat3To &&
                    ((f - NoodsTestHarness::inputARepeat3From + NoodsTestHarness::inputARepeat3Period / 2) %
                     NoodsTestHarness::inputARepeat3Period) < NoodsTestHarness::inputARepeat3Len)
                    buttons |= (1u << NDS_KEY_B);
                if ((NoodsTestHarness::inputRightFrom && f >= NoodsTestHarness::inputRightFrom &&
                     f < NoodsTestHarness::inputRightTo) ||
                    (NoodsTestHarness::inputRight2From && f >= NoodsTestHarness::inputRight2From &&
                     f < NoodsTestHarness::inputRight2To) ||
                    (NoodsTestHarness::inputRight3From && f >= NoodsTestHarness::inputRight3From &&
                     f < NoodsTestHarness::inputRight3To))
                    buttons |= (1u << NDS_KEY_RIGHT);
                if ((NoodsTestHarness::inputStartFrom && f >= NoodsTestHarness::inputStartFrom &&
                     f < NoodsTestHarness::inputStartTo) ||
                    (NoodsTestHarness::inputStart2From && f >= NoodsTestHarness::inputStart2From &&
                     f < NoodsTestHarness::inputStart2To) ||
                    (NoodsTestHarness::inputStart3From && f >= NoodsTestHarness::inputStart3From &&
                     f < NoodsTestHarness::inputStart3To) ||
                    (NoodsTestHarness::inputStartRepeatFrom && f >= NoodsTestHarness::inputStartRepeatFrom &&
                     f < NoodsTestHarness::inputStartRepeatTo &&
                     ((f - NoodsTestHarness::inputStartRepeatFrom) & 0xF) < 2))
                    buttons |= (1u << NDS_KEY_START);
                if (NoodsTestHarness::inputTouchRepeatFrom && f >= NoodsTestHarness::inputTouchRepeatFrom &&
                    f < NoodsTestHarness::inputTouchRepeatTo &&
                    ((f - NoodsTestHarness::inputTouchRepeatFrom) & 0xF) < 2) {
                    touching = true;
                    touchX = 128;
                    touchY = 96;
                }
                for (const auto &tp : NoodsTestHarness::g_taps) {
                    if ((int32_t)f >= tp[0] && (int32_t)f < tp[0] + 6) {
                        touching = true;
                        touchX = (int16_t)tp[1];
                        touchY = (int16_t)tp[2];
                    }
                }
                // Scriptable touch points: INPUT_TOUCH<n>_FROM/TO plus _X/_Y.
                for (int t = 0; t < 4; t++) {
                    uint32_t tf = NoodsTestHarness::g_touchFrom[t], tt = NoodsTestHarness::g_touchTo[t];
                    if (tf && f >= tf && f < tt) {
                        touching = true;
                        touchX = NoodsTestHarness::g_touchX[t];
                        touchY = NoodsTestHarness::g_touchY[t];
                    }
                }
                if ((NoodsTestHarness::inputUpFrom && f >= NoodsTestHarness::inputUpFrom &&
                     f < NoodsTestHarness::inputUpTo) ||
                    (NoodsTestHarness::inputUp2From && f >= NoodsTestHarness::inputUp2From &&
                     f < NoodsTestHarness::inputUp2To))
                    buttons |= (1u << NDS_KEY_UP);
#endif

                for (int bit = 0; bit < 12; bit++) {
                    if (buttons & (1 << bit))
                        ndsCore->input.pressKey(bit);
                    else
                        ndsCore->input.releaseKey(bit);
                }
                if (touching) {
                    ndsCore->spi.setTouch((int)touchX, (int)touchY);
                    ndsCore->input.pressScreen();
                } else {
                    ndsCore->spi.clearTouch();
                    ndsCore->input.releaseScreen();
                }
            }

#if NOODS_TEST_FAST
            // Keep the raster regression deterministic even if a test UI changes settings.
            Settings::frameskip = 0;
#endif
            uint64_t t0 = PPCGetTickCount();
#if NOODS_MODEL_COUNTERS
            ModelCounters::Snapshot modelFrameStart;
            ModelCounters::read(modelFrameStart);
#endif
            Mic::feed(ndsCore);
            ndsCore->runCore();
            uint64_t t1 = PPCGetTickCount();
#if NOODS_MODEL_COUNTERS
            NoodsTestHarness::modelFrameDone(modelFrameStart);
#endif

            // v1.110: a plain DS frame is produced straight into a spare buffer that is then
            // swapped with the back buffer, instead of being copied with interrupts off.
            const bool directFrame =
                emuBuffer && !ndsCore->gbaMode && !Settings::highRes3D && Settings::screenFilter != 1;
            // v1.112: in the plain case the frame is written straight into the two textures
            // the display draws (RGB565, GX tile order): top screen at the start of the
            // buffer, bottom screen at the usual offset.
            const bool texFrame = directFrame && !Settings::screenGhost && (((uintptr_t)emuBuffer) & 31) == 0;
            uint32_t *const frameTarget = directFrame ? emuBuffer : tempBuffer;
            bool gotFrame;
            Gpu::Direct3DInfo d3dInfo = {};
            Gpu::DirectM5Info dm5Info = {};
            if (texFrame) {
                struct TexSlotGen {
                    void *buf;
                    uint32_t topGen;
                    uint32_t botGen;
                    uint32_t topStrips[48];
                    uint32_t botStrips[48];
                };
                static TexSlotGen s_texSlots[3] = {};
                static Core *s_texLastCore = nullptr;
                if (s_texLastCore != ndsCore) {
                    memset(s_texSlots, 0, sizeof(s_texSlots));
                    s_texLastCore = ndsCore;
                }
                TexSlotGen *slot = nullptr;
                for (int si = 0; si < 3; si++) {
                    if (s_texSlots[si].buf == emuBuffer) {
                        slot = &s_texSlots[si];
                        break;
                    }
                }
                if (!slot) {
                    for (int si = 0; si < 3; si++) {
                        if (!s_texSlots[si].buf) {
                            slot = &s_texSlots[si];
                            slot->buf = emuBuffer;
                            break;
                        }
                    }
                    if (!slot) {
                        slot = &s_texSlots[0];
                        slot->buf = emuBuffer;
                        slot->topGen = 0;
                        slot->botGen = 0;
                    }
                }
                uint8_t *const tTop = (uint8_t *)emuBuffer;
                uint8_t *const tBot = (uint8_t *)(emuBuffer + NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT);
                bool topDirty = true, botDirty = true;
                uint32_t topRange = 48u, botRange = 48u;
                gotFrame = ndsCore->gpu.getFrameTex565(tTop, tBot, &slot->topGen, &slot->botGen, &topDirty, &botDirty,
                                                       slot->topStrips, slot->botStrips, &topRange, &botRange, &d3dInfo,
                                                       &dm5Info);
                if (gotFrame) {
                    // one bit that changes when a screen updates, so a texture cache keyed on
                    // content (Dolphin) never mistakes a new frame for the old one
                    static uint8_t gen = 0;
                    gen++;
                    if (topDirty) {
                        tTop[1] = (tTop[1] & ~1) | (gen & 1);
                        const uint32_t s0 = topRange >> 16, s1 = topRange & 0xFFFFu;
                        if (s0 > 0) DCFlushRange(tTop, 32);
                        DCFlushRange(tTop + s0 * 2048u, (s1 - s0) * 2048u);
                    }
                    if (botDirty) {
                        tBot[1] = (tBot[1] & ~1) | (gen & 1);
                        const uint32_t s0 = botRange >> 16, s1 = botRange & 0xFFFFu;
                        if (s0 > 0) DCFlushRange(tBot, 32);
                        DCFlushRange(tBot + s0 * 2048u, (s1 - s0) * 2048u);
                    }
                }
            } else {
                gotFrame = ndsCore->gpu.getFrame(frameTarget, ndsCore->gbaMode);
            }
            if (gotFrame) {
                g_lastFrame = frameTarget;
                g_lastFrameIsTex = texFrame;
                PPCIrqState st = PPCIrqLockByMsr();
                framesProduced++;
                if (newFrameReady) framesOverwritten++;
                backIs565 = texFrame;
                backDirect3D = texFrame ? d3dInfo : Gpu::Direct3DInfo{};
                backDirectM5 = texFrame ? dm5Info : Gpu::DirectM5Info{};
                if (directFrame) {
                    emuBuffer = backBuffer;
                    backBuffer = frameTarget;
                } else {
                    // GBA output is 240x160, not two 256x192 DS screens. Keep the
                    // interrupt-disabled copy limited to the pixels actually displayed.
                    size_t copyPixels = ndsCore->gbaMode ? (size_t)GBA_SCREEN_WIDTH * GBA_SCREEN_HEIGHT : pixelCount;
                    memcpy(backBuffer, tempBuffer, copyPixels * sizeof(uint32_t));
                }
                newFrameReady = true;
                PPCIrqUnlockByMsr(st);
            }

            NoodsTestHarness::onFrameEnd(ndsCore, t1 - t0);
        } else {
            KThreadSleepMs(16);
        }
    }

    KThreadExit(0);
    return 0;
}

static void InitializeNDS()
{
    const size_t bufSize = NDS_SCREEN_WIDTH * (NDS_SCREEN_HEIGHT * 2) * sizeof(uint32_t);

    frontBuffer = (uint32_t *)Noods_MEM2_Alloc(bufSize);
    if (!frontBuffer) frontBuffer = (uint32_t *)malloc(bufSize);

    backBuffer = (uint32_t *)Noods_MEM2_Alloc(bufSize);
    if (!backBuffer) backBuffer = (uint32_t *)malloc(bufSize);
    emuBuffer = (uint32_t *)Noods_MEM2_Alloc(bufSize);
    if (!emuBuffer) emuBuffer = (uint32_t *)malloc(bufSize);
    if (emuBuffer) memset(emuBuffer, 0, bufSize);

    if (!frontBuffer) Noods_FatalOom("frontBuffer", bufSize);
    if (!backBuffer) Noods_FatalOom("backBuffer", bufSize);
    if (!emuBuffer) Noods_FatalOom("emuBuffer", bufSize);
    memset(frontBuffer, 0, bufSize);
    memset(backBuffer, 0, bufSize);

    InitializeSettings();

    if (fatInitDefault()) {
        FILE *iniProbe = fopen("sd:/noods.ini", "r");
        if (iniProbe) {
            fclose(iniProbe);
            Settings::load("sd:/");
        }
        if (Settings::screenOverlay) Overlay_Load();
        UpdateFileBrowser(currentDir);
#if NOODS_FORCE_BROWSER
        SYS_Report("[NOODS] FILE_BROWSER active dir=%s\n", currentDir.c_str());
#else
        NoodsTestHarness::tryAutoboot();
#endif
    }

    const size_t sz = NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT * sizeof(uint32_t);
    topScreenBuffer = (uint32_t *)Noods_MEM2_Alloc(sz);
    if (!topScreenBuffer) topScreenBuffer = (uint32_t *)malloc(sz);

    bottomScreenBuffer = (uint32_t *)Noods_MEM2_Alloc(sz);
    if (!bottomScreenBuffer) bottomScreenBuffer = (uint32_t *)malloc(sz);

    if (topScreenBuffer && bottomScreenBuffer) {
        for (int i = 0; i < NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT; i++) {
            topScreenBuffer[i] = 0xFF0000FF;
            bottomScreenBuffer[i] = 0x0000FFFF;
        }
    }

    emulatorThreadStack = (u8 *)Noods_MEM2_Alloc(EMULATION_STACK_SIZE);
    if (!emulatorThreadStack) emulatorThreadStack = (u8 *)malloc(EMULATION_STACK_SIZE);

    audioThreadStack = (u8 *)Noods_MEM2_Alloc(AUDIO_STACK_SIZE);
    if (!audioThreadStack) audioThreadStack = (u8 *)malloc(AUDIO_STACK_SIZE);

    if (!emulatorThreadStack) Noods_FatalOom("emulatorThreadStack", EMULATION_STACK_SIZE);
    if (!audioThreadStack) Noods_FatalOom("audioThreadStack", AUDIO_STACK_SIZE);

    KThreadPrepare(&emulatorThread, EmulatorThreadMain, nullptr, emulatorThreadStack, EMULATION_STACK_SIZE, 0x50);
    g_emulatorThreadHandle = &emulatorThread;
    KThreadResume(&emulatorThread);

    InitializeAudio();
    KThreadPrepare(&audioThread, AudioThreadMain, nullptr, audioThreadStack, AUDIO_STACK_SIZE, 0x48);
    KThreadResume(&audioThread);

    perf.startTime = time(nullptr);
}

// ---------------------------------------------------------------------------
// Unified multi-port controller state (Wiimote / Nunchuk / Wii Classic &
// Classic Pro / GameCube controllers across all channels 0..3).
// ---------------------------------------------------------------------------
static void ReadJoystickAxes(const joystick_t &js, int defaultMax, float *outX, float *outY)
{
    float x = 0.0f, y = 0.0f;
    bool saneCal = (js.max.x > js.center.x) && (js.center.x > js.min.x) && (js.max.y > js.center.y) &&
                   (js.center.y > js.min.y) && isfinite(js.mag) && isfinite(js.ang);
    if (saneCal && js.mag >= 0.0f && js.mag <= 1.5f) {
        float rad = js.ang * 3.14159265f / 180.0f;
        x = js.mag * sinf(rad);
        y = js.mag * cosf(rad);
    } else if (defaultMax > 2) {
        float half = 0.5f * (float)defaultMax;
        x = ((float)js.pos.x - half) / half;
        y = ((float)js.pos.y - half) / half;
    }
    if (!isfinite(x)) x = 0.0f;
    if (!isfinite(y)) y = 0.0f;
    if (x < -1.0f) x = -1.0f;
    if (x > 1.0f) x = 1.0f;
    if (y < -1.0f) y = -1.0f;
    if (y > 1.0f) y = 1.0f;
    *outX = x;
    *outY = y;
}

struct ControllerState {
    u32 wpadHeld = 0;
    u32 wpadPressed = 0;
    u32 gcHeld = 0;
    u32 gcPressed = 0;
    bool hasNunchuk = false;
    bool hasClassic = false;
    bool classicLHeld = false;
    bool classicRHeld = false;
    bool classicLDown = false;
    bool classicRDown = false;
    bool gcAnalogLHeld = false;
    bool gcAnalogRHeld = false;
    bool gcAnalogLDown = false;
    bool gcAnalogRDown = false;
    float leftX = 0.0f;
    float leftY = 0.0f;
    float rightX = 0.0f;
    float rightY = 0.0f;
    bool irValid = false;
    float irX = 320.0f;
    float irY = 240.0f;
};

#if !NOODS_LIBWIIINPUT
static void PollControllers(ControllerState &cs)
{
    static u32 s_prevMergedHeld = 0;
    static bool s_prevClassicL = false;
    static bool s_prevClassicR = false;
    static bool s_prevGcL = false;
    static bool s_prevGcR = false;
    static s32 s_chanFmt[4] = {-1, -1, -1, -1};
    static int s_classicWarmup[4] = {0, 0, 0, 0};

    WPAD_ScanPads();
    PAD_ScanPads();

    for (int ch = 0; ch < 4; ch++) {
        WPADData *wdata = WPAD_Data(ch);

        // CRITICAL HARDWARE FIX (Wii Bluetooth + libogc 3.x):
        // Never call WPAD_SetDataFormat / WPAD_SetVRes while wiiuse_handshake is
        // still in flight (WPAD_Probe != WPAD_ERR_NONE) — doing so aborts the
        // initial status/extension handshake at hs=1 and leaves Nunchuk & Classic
        // Controller permanently dead (exp.type = 0)!
        // Once WPAD_Probe succeeds:
        //  - Wiimote, Nunchuk, Classic Controller, and Classic Controller Pro all
        //    use 6-byte Extension Data Format 1 inside WPAD_FMT_BTNS_ACC_IR (report
        //    0x37: 2B buttons + 3B accel + 10B IR + 6B extension), preserving full
        //    640x480 Wiimote IR stylus tracking simultaneously with all 16 Classic
        //    buttons & both analog sticks!
        //  - Only Wii U Pro Controller (classic.type == 2, 11-byte report, no IR
        //    camera) uses WPAD_FMT_BTNS_ACC (report 0x35).
        u32 probedExt = WPAD_EXP_NONE;
        s32 probeRes = WPAD_Probe(ch, &probedExt);
        if (probeRes == WPAD_ERR_NONE) {
            bool isWiiUPro = (probedExt == WPAD_EXP_CLASSIC && wdata && wdata->exp.classic.type == 2);
            s32 wantFmt = isWiiUPro ? WPAD_FMT_BTNS_ACC : WPAD_FMT_BTNS_ACC_IR;
            if (s_chanFmt[ch] != wantFmt) {
                if (wantFmt == WPAD_FMT_BTNS_ACC_IR) WPAD_SetVRes(ch, 640, 480);
                WPAD_SetDataFormat(ch, wantFmt);
                if (wantFmt == WPAD_FMT_BTNS_ACC_IR) WPAD_SetVRes(ch, 640, 480);
                s_chanFmt[ch] = wantFmt;
            }
        } else if (probeRes == WPAD_ERR_NO_CONTROLLER) {
            s_chanFmt[ch] = -1;
        }

        wdata = WPAD_Data(ch);
        u32 wh = WPAD_ButtonsHeld(ch);
        u32 wd = WPAD_ButtonsDown(ch);

        if (wdata) {
            if (wdata->exp.type == WPAD_EXP_CLASSIC) {
                cs.hasClassic = true;
                // Note: in libogc 3.x wiiuse, classic.btns holds ALL currently held
                // buttons (with masks 0x0001..0x8000 matching WPAD_CLASSIC_BUTTON_* >> 16).
                // Flush initial MotionPlus->Classic handover FIFO packets and ignore any
                // corrupt packet claiming opposite D-Pad directions simultaneously held.
                u32 cbtns = (u32)wdata->exp.classic.btns & 0xFEFFu;
                const u32 udMask = (WPAD_CLASSIC_BUTTON_UP | WPAD_CLASSIC_BUTTON_DOWN) >> 16;
                const u32 lrMask = (WPAD_CLASSIC_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_RIGHT) >> 16;
                bool bogusPacket = ((cbtns & udMask) == udMask) || ((cbtns & lrMask) == lrMask);
                if (s_classicWarmup[ch] < 8) {
                    s_classicWarmup[ch]++;
                } else if (!bogusPacket) {
                    wh |= cbtns << 16;
                    if (wdata->exp.classic.l_shoulder > 0.35f) cs.classicLHeld = true;
                    if (wdata->exp.classic.r_shoulder > 0.35f) cs.classicRHeld = true;

                    float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f;
                    ReadJoystickAxes(wdata->exp.classic.ljs, 63, &lx, &ly);
                    ReadJoystickAxes(wdata->exp.classic.rjs, 31, &rx, &ry);
                    if (fabsf(lx) > fabsf(cs.leftX)) cs.leftX = lx;
                    if (fabsf(ly) > fabsf(cs.leftY)) cs.leftY = ly;
                    if (fabsf(rx) > fabsf(cs.rightX)) cs.rightX = rx;
                    if (fabsf(ry) > fabsf(cs.rightY)) cs.rightY = ry;
                }
            } else {
                s_classicWarmup[ch] = 0;
                if (wdata->exp.type == WPAD_EXP_NUNCHUK) {
                    cs.hasNunchuk = true;
                    wh |= ((u32)wdata->exp.nunchuk.btns & 0x03u) << 16;
                    float nx = 0.0f, ny = 0.0f;
                    ReadJoystickAxes(wdata->exp.nunchuk.js, 255, &nx, &ny);
                    if (fabsf(nx) > fabsf(cs.leftX)) cs.leftX = nx;
                    if (fabsf(ny) > fabsf(cs.leftY)) cs.leftY = ny;
                }
            }

            if (!cs.irValid && wdata->ir.valid) {
                cs.irValid = true;
                cs.irX = wdata->ir.x;
                cs.irY = wdata->ir.y;
            }
        }

        cs.wpadHeld |= wh;
        cs.wpadPressed |= wd;

        cs.gcHeld |= PAD_ButtonsHeld(ch);
        cs.gcPressed |= PAD_ButtonsDown(ch);

        if (PAD_TriggerL(ch) > 80) cs.gcAnalogLHeld = true;
        if (PAD_TriggerR(ch) > 80) cs.gcAnalogRHeld = true;

        float gx = (float)PAD_StickX(ch) / 100.0f;
        float gy = (float)PAD_StickY(ch) / 100.0f;
        if (fabsf(gx) > fabsf(cs.leftX)) cs.leftX = gx;
        if (fabsf(gy) > fabsf(cs.leftY)) cs.leftY = gy;

        float cx = (float)PAD_SubStickX(ch) / 90.0f;
        float cy = (float)PAD_SubStickY(ch) / 90.0f;
        if (fabsf(cx) > fabsf(cs.rightX)) cs.rightX = cx;
        if (fabsf(cy) > fabsf(cs.rightY)) cs.rightY = cy;
    }

    cs.wpadPressed |= (cs.wpadHeld & ~s_prevMergedHeld);
    s_prevMergedHeld = cs.wpadHeld;

    if (cs.wpadHeld & WPAD_CLASSIC_BUTTON_FULL_L) cs.classicLHeld = true;
    if (cs.wpadHeld & WPAD_CLASSIC_BUTTON_FULL_R) cs.classicRHeld = true;
    if (cs.gcHeld & PAD_TRIGGER_L) cs.gcAnalogLHeld = true;
    if (cs.gcHeld & PAD_TRIGGER_R) cs.gcAnalogRHeld = true;

    cs.classicLDown = (cs.wpadPressed & WPAD_CLASSIC_BUTTON_FULL_L) || (cs.classicLHeld && !s_prevClassicL);
    cs.classicRDown = (cs.wpadPressed & WPAD_CLASSIC_BUTTON_FULL_R) || (cs.classicRHeld && !s_prevClassicR);
    cs.gcAnalogLDown = (cs.gcPressed & PAD_TRIGGER_L) || (cs.gcAnalogLHeld && !s_prevGcL);
    cs.gcAnalogRDown = (cs.gcPressed & PAD_TRIGGER_R) || (cs.gcAnalogRHeld && !s_prevGcR);

    s_prevClassicL = cs.classicLHeld;
    s_prevClassicR = cs.classicRHeld;
    s_prevGcL = cs.gcAnalogLHeld;
    s_prevGcR = cs.gcAnalogRHeld;
}

#endif // !NOODS_LIBWIIINPUT

#if NOODS_LIBWIIINPUT
// libwiiinput folds every controller onto WPAD_BUTTON_*, which would lose the
// Classic X/Y/ZL/ZR and GameCube Z that NooDS maps separately, so this reads
// each controller's own bits through INPUT_DeviceGet and builds the same
// ControllerState the in-tree poll produces.
static void PollControllers(ControllerState& cs) {
    static u32  s_prevMergedHeld   = 0;
    static u32  s_prevGcHeld       = 0;
    static bool s_prevClassicL     = false;
    static bool s_prevClassicR     = false;
    static bool s_prevGcL          = false;
    static bool s_prevGcR          = false;
    static int  s_classicWarmup[4] = { 0, 0, 0, 0 };
    INPUT_Update();
    // libwiiinput picks the Wii Remote data format once, in INPUT_Init, while no
    // remote is connected. On libogc 3.x that never reaches a remote connecting
    // later, so Nunchuk and Classic data would never arrive. Like the in-tree
    // poll, choose it per channel once WPAD_Probe says the handshake is over,
    // never while it is still in flight (that aborts the extension handshake).
    static s32 s_chanFmt[4] = { -1, -1, -1, -1 };
    for (int ch = 0; ch < 4; ch++) {
        u32 probedExt = WPAD_EXP_NONE;
        const s32 probeRes = WPAD_Probe(ch, &probedExt);
        if (probeRes == WPAD_ERR_NONE) {
            WPADData* pd = WPAD_Data(ch);
            const bool isWiiUPro = (probedExt == WPAD_EXP_CLASSIC && pd && pd->exp.classic.type == 2);
            const s32 wantFmt = isWiiUPro ? WPAD_FMT_BTNS_ACC : WPAD_FMT_BTNS_ACC_IR;
            if (s_chanFmt[ch] != wantFmt) {
                if (wantFmt == WPAD_FMT_BTNS_ACC_IR) WPAD_SetVRes(ch, 640, 480);
                WPAD_SetDataFormat(ch, wantFmt);
                if (wantFmt == WPAD_FMT_BTNS_ACC_IR) WPAD_SetVRes(ch, 640, 480);
                s_chanFmt[ch] = wantFmt;
            }
        } else if (probeRes == WPAD_ERR_NO_CONTROLLER) {
            s_chanFmt[ch] = -1;
        }
    }
    const int n = INPUT_DeviceCount();
    for (int i = 0; i < n; i++) {
        input_device d;
        if (!INPUT_DeviceGet(i, &d)) continue;
#ifdef NOODS_INPUT_TRACE
        {
            static u32 s_tr[4][3] = {};
            const int tp = (d.port >= 0 && d.port < 4) ? d.port : 0;
            if (s_tr[tp][0] != (u32)d.kind || s_tr[tp][1] != d.raw || s_tr[tp][2] != d.raw_ext) {
                s_tr[tp][0] = (u32)d.kind; s_tr[tp][1] = d.raw; s_tr[tp][2] = d.raw_ext;
                SYS_Report("[NOODS] INPUT_TRACE kind=%d port=%d name=%s raw=%08X ext=%08X lx=%.2f ly=%.2f\n",
                           (int)d.kind, d.port, d.name ? d.name : "?", (unsigned)d.raw, (unsigned)d.raw_ext, d.lx, d.ly);
            }
        }
#endif
        auto mergeStick = [&](float lx, float ly, float rx, float ry) {
            if (fabsf(lx) > fabsf(cs.leftX))  cs.leftX  = lx;
            if (fabsf(ly) > fabsf(cs.leftY))  cs.leftY  = ly;
            if (fabsf(rx) > fabsf(cs.rightX)) cs.rightX = rx;
            if (fabsf(ry) > fabsf(cs.rightY)) cs.rightY = ry;
        };
        switch (d.kind) {
        case INPUT_DEV_WIIMOTE: {
            const int ch = (d.port >= 0 && d.port < 4) ? d.port : 0;
            u32 wh = d.raw;
            if (d.name && strcmp(d.name, "Classic") == 0) {
                cs.hasClassic = true;
                // Same guards as the in-tree poll: drop the first packets after a
                // MotionPlus->Classic handover and any claiming opposite D-Pad keys.
                u32 cbtns = (d.raw_ext >> 16) & 0xFEFFu;
                const u32 udMask = (WPAD_CLASSIC_BUTTON_UP   | WPAD_CLASSIC_BUTTON_DOWN)  >> 16;
                const u32 lrMask = (WPAD_CLASSIC_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_RIGHT) >> 16;
                bool bogusPacket = ((cbtns & udMask) == udMask) || ((cbtns & lrMask) == lrMask);
                if (s_classicWarmup[ch] < 8) {
                    s_classicWarmup[ch]++;
                } else if (!bogusPacket) {
                    wh |= cbtns << 16;
                    if (d.lt > 0.35f) cs.classicLHeld = true;
                    if (d.rt > 0.35f) cs.classicRHeld = true;
                    mergeStick(d.lx, d.ly, d.rx, d.ry);
                }
            } else {
                s_classicWarmup[ch] = 0;
                if (d.name && strcmp(d.name, "Nunchuk") == 0) {
                    cs.hasNunchuk = true;
                    wh |= d.raw_ext & (WPAD_NUNCHUK_BUTTON_Z | WPAD_NUNCHUK_BUTTON_C);
                    mergeStick(d.lx, d.ly, 0.0f, 0.0f);
                }
            }
            cs.wpadHeld |= wh;
            if (!cs.irValid && d.pointer) {
                cs.irValid = true;
                cs.irX     = d.px;
                cs.irY     = d.py;
            }
            break;
        }
        case INPUT_DEV_PRO:  // WPAD_CLASSIC_BUTTON_* bits (libwupc builds only)
            cs.hasClassic = true;
            cs.wpadHeld  |= d.raw;
            mergeStick(d.lx, d.ly, d.rx, d.ry);
            if (d.lt > 0.35f) cs.classicLHeld = true;
            if (d.rt > 0.35f) cs.classicRHeld = true;
            break;
        case INPUT_DEV_GAMECUBE:
        case INPUT_DEV_GCADAPTER:
        case INPUT_DEV_USBPAD:  // PAD_BUTTON_* bits
            cs.gcHeld |= d.raw;
            if (d.lt > 0.32f) cs.gcAnalogLHeld = true;
            if (d.rt > 0.32f) cs.gcAnalogRHeld = true;
            mergeStick(d.lx, d.ly, d.rx, d.ry);
            break;
        default:
            break;
        }
    }
    // USB keyboard as a controller (libwiiinput's default key map).
    cs.wpadHeld |= INPUT_KeyboardPadHeld();
    cs.wpadPressed = cs.wpadHeld & ~s_prevMergedHeld;
    cs.gcPressed   = cs.gcHeld & ~s_prevGcHeld;
    s_prevMergedHeld = cs.wpadHeld;
    s_prevGcHeld     = cs.gcHeld;
    if (cs.wpadHeld & WPAD_CLASSIC_BUTTON_FULL_L) cs.classicLHeld = true;
    if (cs.wpadHeld & WPAD_CLASSIC_BUTTON_FULL_R) cs.classicRHeld = true;
    if (cs.gcHeld & PAD_TRIGGER_L) cs.gcAnalogLHeld = true;
    if (cs.gcHeld & PAD_TRIGGER_R) cs.gcAnalogRHeld = true;
    cs.classicLDown  = (cs.wpadPressed & WPAD_CLASSIC_BUTTON_FULL_L) || (cs.classicLHeld && !s_prevClassicL);
    cs.classicRDown  = (cs.wpadPressed & WPAD_CLASSIC_BUTTON_FULL_R) || (cs.classicRHeld && !s_prevClassicR);
    cs.gcAnalogLDown = (cs.gcPressed & PAD_TRIGGER_L) || (cs.gcAnalogLHeld && !s_prevGcL);
    cs.gcAnalogRDown = (cs.gcPressed & PAD_TRIGGER_R) || (cs.gcAnalogRHeld && !s_prevGcR);
    s_prevClassicL = cs.classicLHeld;
    s_prevClassicR = cs.classicRHeld;
    s_prevGcL      = cs.gcAnalogLHeld;
    s_prevGcR      = cs.gcAnalogRHeld;
}
#endif // NOODS_LIBWIIINPUT

static void ShutdownInputs()
{
    Mic::close(); // uses libwiiinput, so before it goes
#if NOODS_LIBWIIINPUT
    INPUT_Shutdown();
#endif
}

#if NOODS_LIBWIIUPDATE
static bool            g_updatePopupOpen = false;
static wiiupdate_popup g_updatePopup;
#endif

static void ReturnToFileBrowserFromGame()
{
    Settings::save();

    if (romLoaded || romLoading || triggerRomLoad) {
        {
            PPCIrqState st = PPCIrqLockByMsr();
            triggerRomLoad = false;
            triggerRomUnload = true;
            g_ndsButtons = 0;
            g_ndsTouching = false;
            PPCIrqUnlockByMsr(st);
        }

        // Wait cleanly for EmulatorThreadMain to flush save data & free Core.
        while (triggerRomUnload && runEmulatorThread)
            KThreadSleepMs(2);
    }

    const size_t bufBytes = NDS_SCREEN_WIDTH * (NDS_SCREEN_HEIGHT * 2) * sizeof(uint32_t);
    if (frontBuffer) memset(frontBuffer, 0, bufBytes);
    if (backBuffer) memset(backBuffer, 0, bufBytes);

    newFrameReady = false;
    g_stickCursorOn = false;
    g_cursorNeedsCenter = true;
    g_cursorShow = false;
    perf.fps = 0.0f;
    g_browserNotice = "";
    s_hideTopMenu = 0;
    Wii_MenuSetEnabled(true, false);
    showSettingsMenu = false;
    showFileBrowser = true;

    UpdateFileBrowser(currentDir);
    FocusBrowserOnLastGame();
}

static void QuitToWiiMenuSafely()
{
    // Safe quit to Wii Menu / Homebrew Channel — mirrors HOME button path
    Settings::save();
    runEmulatorThread = false;
    PPCCompilerBarrier();
    KThreadJoin(&emulatorThread);
    ShutdownAudio();
    StopAndDeleteCore();
    ShutdownInputs();
    exit(0);
}

static uint16_t MapInputsToNDS(const ControllerState &cs, bool gbaMode)
{
    const u32 held = cs.wpadHeld;
    const u32 gcHeld = cs.gcHeld;
    uint16_t nds = 0;

    // Wii Remote buttons
    if (held & WPAD_BUTTON_RIGHT) nds |= (1 << NDS_KEY_RIGHT);
    if (held & WPAD_BUTTON_LEFT) nds |= (1 << NDS_KEY_LEFT);
    if (held & WPAD_BUTTON_UP) nds |= (1 << NDS_KEY_UP);
    if (held & WPAD_BUTTON_DOWN) nds |= (1 << NDS_KEY_DOWN);
    if (held & WPAD_BUTTON_2) nds |= (1 << NDS_KEY_A);
    if (held & WPAD_BUTTON_1) nds |= (1 << NDS_KEY_B);
    if (held & WPAD_BUTTON_A) nds |= (1 << NDS_KEY_X);
    if (held & WPAD_BUTTON_B) nds |= (1 << NDS_KEY_Y);
    if (held & WPAD_BUTTON_PLUS) nds |= (1 << NDS_KEY_START);
    if (held & WPAD_BUTTON_MINUS) nds |= (1 << NDS_KEY_SELECT);

    // Nunchuk buttons
    if (cs.hasNunchuk) {
        if (held & WPAD_NUNCHUK_BUTTON_Z) nds |= (1 << NDS_KEY_L);
        if (held & WPAD_NUNCHUK_BUTTON_C) nds |= (1 << NDS_KEY_R);
    }

    // Wii Classic Controller / Classic Controller Pro buttons
    if (cs.hasClassic || (held & 0xFFFF0000u)) {
        if (held & WPAD_CLASSIC_BUTTON_RIGHT) nds |= (1 << NDS_KEY_RIGHT);
        if (held & WPAD_CLASSIC_BUTTON_LEFT) nds |= (1 << NDS_KEY_LEFT);
        if (held & WPAD_CLASSIC_BUTTON_UP) nds |= (1 << NDS_KEY_UP);
        if (held & WPAD_CLASSIC_BUTTON_DOWN) nds |= (1 << NDS_KEY_DOWN);
        if (held & WPAD_CLASSIC_BUTTON_A) nds |= (1 << NDS_KEY_A);
        if (held & WPAD_CLASSIC_BUTTON_B) nds |= (1 << NDS_KEY_B);
        if (held & WPAD_CLASSIC_BUTTON_X) nds |= (gbaMode ? (1 << NDS_KEY_A) : (1 << NDS_KEY_X));
        if (held & WPAD_CLASSIC_BUTTON_Y) nds |= (gbaMode ? (1 << NDS_KEY_B) : (1 << NDS_KEY_Y));
        if (held & WPAD_CLASSIC_BUTTON_PLUS) nds |= (1 << NDS_KEY_START);
        if (held & WPAD_CLASSIC_BUTTON_MINUS) nds |= (1 << NDS_KEY_SELECT);
        if (cs.classicLHeld) nds |= (1 << NDS_KEY_L);
        if (cs.classicRHeld) nds |= (1 << NDS_KEY_R);
        if (gbaMode) {
            if (held & WPAD_CLASSIC_BUTTON_ZL) nds |= (1 << NDS_KEY_L);
            if (held & WPAD_CLASSIC_BUTTON_ZR) nds |= (1 << NDS_KEY_R);
        }
    }

    // GameCube Controller buttons + analog triggers
    if (gcHeld & PAD_BUTTON_A) nds |= (1 << NDS_KEY_A);
    if (gcHeld & PAD_BUTTON_B) nds |= (1 << NDS_KEY_B);
    if (gcHeld & PAD_BUTTON_X) nds |= (gbaMode ? (1 << NDS_KEY_A) : (1 << NDS_KEY_X));
    if (gcHeld & PAD_BUTTON_Y) nds |= (gbaMode ? (1 << NDS_KEY_SELECT) : (1 << NDS_KEY_Y));
    if (gcHeld & PAD_BUTTON_LEFT) nds |= (1 << NDS_KEY_LEFT);
    if (gcHeld & PAD_BUTTON_RIGHT) nds |= (1 << NDS_KEY_RIGHT);
    if (gcHeld & PAD_BUTTON_UP) nds |= (1 << NDS_KEY_UP);
    if (gcHeld & PAD_BUTTON_DOWN) nds |= (1 << NDS_KEY_DOWN);
    if (cs.gcAnalogRHeld) nds |= (1 << NDS_KEY_R);
    if (cs.gcAnalogLHeld) nds |= (1 << NDS_KEY_L);
    if (gcHeld & PAD_BUTTON_START) nds |= (1 << NDS_KEY_START);
    if (gbaMode && (gcHeld & PAD_TRIGGER_Z)) nds |= (1 << NDS_KEY_SELECT);

    // Unified Left Stick (Classic Controller Left Stick, Nunchuk Stick, or GameCube Main Stick)
    if (cs.leftX > 0.38f) nds |= (1 << NDS_KEY_RIGHT);
    if (cs.leftX < -0.38f) nds |= (1 << NDS_KEY_LEFT);
    if (cs.leftY > 0.38f) nds |= (1 << NDS_KEY_UP);
    if (cs.leftY < -0.38f) nds |= (1 << NDS_KEY_DOWN);

    return nds;
}

// ---------------------------------------------------------------------------
// Settings combo helper — shared between browser and in-game contexts.
// Wii Remote / Classic Controller: B + PLUS  (or MINUS + PLUS)
// GameCube Controller:             B + START
// ---------------------------------------------------------------------------
static bool CheckSettingsCombo(const ControllerState &cs)
{
    const u32 held = cs.wpadHeld;
    const u32 pressed = cs.wpadPressed;
    const u32 gcHeld = cs.gcHeld;
    const u32 gcPressed = cs.gcPressed;

    bool bHeld = (held & (WPAD_BUTTON_B | WPAD_CLASSIC_BUTTON_B)) != 0;
    bool bDown = (pressed & (WPAD_BUTTON_B | WPAD_CLASSIC_BUTTON_B)) != 0;
    bool minusHeld = (held & (WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_MINUS)) != 0;
    bool minusDown = (pressed & (WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_MINUS)) != 0;
    bool plusHeld = (held & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) != 0;
    bool plusDown = (pressed & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) != 0;

    bool gcBHeld = (gcHeld & PAD_BUTTON_B) != 0;
    bool gcBDown = (gcPressed & PAD_BUTTON_B) != 0;
    bool gcStartHeld = (gcHeld & PAD_BUTTON_START) != 0;
    bool gcStartDown = (gcPressed & PAD_BUTTON_START) != 0;

    return (bDown && plusHeld) || (plusDown && bHeld) || (minusDown && plusHeld) || (plusDown && minusHeld) ||
           (gcBDown && gcStartHeld) || (gcStartDown && gcBHeld);
}

// ---------------------------------------------------------------------------
// HandleSettingsInput — drives the settings menu each frame it is open.
// ---------------------------------------------------------------------------
static int settingsScrollHoldTimer = 0;

#if NOODS_LIBWIIOSK
// The DS holds UTF-16 names, and every character has to be one it can store.
static bool NicknameChar(uint32_t code, void *)
{
    return code >= 0x20 && code <= 0xFFFF && !(code >= 0xD800 && code <= 0xDFFF);
}
#endif

static void HandleSettingsInput(const ControllerState &cs)
{
    const u32 pressed = cs.wpadPressed;
    const u32 held = cs.wpadHeld;
    const u32 gcPressed = cs.gcPressed;
    const u32 gcHeld = cs.gcHeld;

    static bool settingsStickUpLast = false;
    static bool settingsStickDownLast = false;
    bool analogUp = (cs.leftY > 0.42f);
    bool analogDown = (cs.leftY < -0.42f);

    bool upPressed = (pressed & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) || (gcPressed & PAD_BUTTON_UP) ||
                     (analogUp && !settingsStickUpLast);
    bool downPressed = (pressed & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) || (gcPressed & PAD_BUTTON_DOWN) ||
                       (analogDown && !settingsStickDownLast);
    bool upHeld = (held & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) || (gcHeld & PAD_BUTTON_UP) || analogUp;
    bool downHeld = (held & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) || (gcHeld & PAD_BUTTON_DOWN) || analogDown;
    settingsStickUpLast = analogUp;
    settingsStickDownLast = analogDown;

    bool doUp = false;
    bool doDown = false;

    if (upPressed || downPressed) {
        settingsScrollHoldTimer = 0;
        if (upPressed) doUp = true;
        if (downPressed) doDown = true;
    } else if (upHeld || downHeld) {
        settingsScrollHoldTimer++;
        int elapsed = settingsScrollHoldTimer - SCROLL_DELAY_INITIAL;
        if (elapsed >= 0 && elapsed % SCROLL_DELAY_REPEATED == 0) {
            if (upHeld) doUp = true;
            if (downHeld) doDown = true;
        }
    } else {
        settingsScrollHoldTimer = 0;
    }

    // Up and down run on past the end of a tab into the next one, so a Wii Remote
    // with nothing else plugged in can still reach every tab.
    if (doUp) settingsMenuIndex = NextSelectableSettings(settingsMenuIndex, -1);
    if (doDown) settingsMenuIndex = NextSelectableSettings(settingsMenuIndex, +1);

    // The shoulder buttons (L / R / ZL / ZR) change tab.
    bool tabBack = cs.classicLDown || cs.gcAnalogLDown || (pressed & WPAD_CLASSIC_BUTTON_ZL);
    bool tabNext = cs.classicRDown || cs.gcAnalogRDown || (pressed & WPAD_CLASSIC_BUTTON_ZR);
    if (tabBack)
        SwitchSettingsTab(-1);
    else if (tabNext)
        SwitchSettingsTab(+1);
    {
        const int tab = SettingsTabOf(settingsMenuIndex);
        if (tab < SETTINGS_MAX_TABS) s_settingsTabCursor[tab] = settingsMenuIndex;
    }

    bool confirmAction =
        (pressed & (WPAD_BUTTON_A | WPAD_BUTTON_2 | WPAD_CLASSIC_BUTTON_A)) || (gcPressed & PAD_BUTTON_A);

#if NOODS_LIBWIIOSK
    if (s_settingsTable[settingsMenuIndex].value == &s_nicknameSentinel && confirmAction) {
        std::string name = Settings::nickname;
        if (Wii_TextPrompt("DS nickname", name, 10, NicknameChar)) {
            Settings::nickname = name;
            Settings::save();
        }
        return;
    }
#endif

    // Special action rows: Quit Game -> file browser, Quit to Wii Menu -> HOME exit
    if (s_settingsTable[settingsMenuIndex].value == &s_quitGameSentinel ||
        s_settingsTable[settingsMenuIndex].value == &s_quitToHomeSentinel) {
        if (confirmAction) {
            if (s_settingsTable[settingsMenuIndex].value == &s_quitGameSentinel)
                ReturnToFileBrowserFromGame();
            else
                QuitToWiiMenuSafely();
            return;
        }
    } else {
        // Left steps backward (-1); A / 2 / Right steps forward (+1).
        bool stepBack = (pressed & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) || (gcPressed & PAD_BUTTON_LEFT);
        bool stepFwd = confirmAction || (pressed & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) ||
                       (gcPressed & PAD_BUTTON_RIGHT);
        if (stepBack)
            StepSettingsEntry(settingsMenuIndex, -1);
        else if (stepFwd)
            StepSettingsEntry(settingsMenuIndex, +1);
    }

    // B / 1 / MINUS (when PLUS is not held) to save and close.
    bool plusHeldNow = (held & (WPAD_BUTTON_PLUS | WPAD_CLASSIC_BUTTON_PLUS)) != 0;
    bool close = (pressed & (WPAD_BUTTON_B | WPAD_BUTTON_1 | WPAD_CLASSIC_BUTTON_B)) || (gcPressed & PAD_BUTTON_B) ||
                 (!plusHeldNow && (pressed & (WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_MINUS)));
    if (close) {
        Settings::save();
        showSettingsMenu = false;
    }
}

static void ClearMenuRows(int from, int to)
{
    for (int r = from; r <= to; r++)
        Wii_MenuText(r, MENU_TEXT, "");
}

// ---------------------------------------------------------------------------
// DrawSettingsOverlay
// Row 0    : title bar with the open tab's name
// Row 1    : the tabs
// Rows 3-12: the open tab's settings
// Row 14   : what the selected setting does
// Row 15   : button hints
// ---------------------------------------------------------------------------
static void DrawSettingsOverlay()
{
    const char *tabNames[SETTINGS_MAX_TABS];
    int tabCount = 0;
    for (int i = 0; i < s_settingsCount && tabCount < SETTINGS_MAX_TABS; i++)
        if (!s_settingsTable[i].value) tabNames[tabCount++] = s_settingsTable[i].label;

    const int tab = SettingsTabOf(settingsMenuIndex);
    const int heading = SettingsTabHeading(tab);
    int first = heading + 1, end = first;
    while (end < s_settingsCount && s_settingsTable[end].value)
        end++;

    // A tab longer than the space scrolls to keep the cursor in view.
    int offset = 0;
    if (settingsMenuIndex - first >= SETTINGS_VISIBLE) offset = settingsMenuIndex - first - SETTINGS_VISIBLE + 1;

    Wii_MenuTitle(0, "SETTINGS", tab < tabCount ? tabNames[tab] : "");
    Wii_MenuTabs(1, tabNames, tabCount, tab);
    Wii_MenuText(2, MENU_TEXT, "");
    for (int line = 0; line < SETTINGS_VISIBLE; line++) {
        const int idx = first + offset + line;
        if (idx >= end) {
            Wii_MenuText(3 + line, MENU_TEXT, "");
            continue;
        }
        const SettingsEntry &e = s_settingsTable[idx];
        std::string val = SettingsEntryValue(e);
        Wii_MenuItem(3 + line, idx == settingsMenuIndex, SettingsEntryDim(e), e.label, val.c_str());
    }
    Wii_MenuText(13, MENU_TEXT, "");

    const SettingsEntry &cur = s_settingsTable[settingsMenuIndex];
    Wii_MenuText(14, MENU_VALUE, "%s", SettingsHelp(cur));
    bool action = (cur.value == &s_quitGameSentinel || cur.value == &s_quitToHomeSentinel);
#if NOODS_LIBWIIOSK
    action = action || cur.value == &s_nicknameSentinel;
#endif
    Wii_MenuText(15, MENU_HINT, "%s", action ? "L/R TAB   A SELECT   B CLOSE" : "L/R TAB   </> CHANGE   B CLOSE");
}

static void ScanWiiInputs()
{
    ControllerState cs;
    PollControllers(cs);

    if (g_needBrowserRefresh) {
        g_needBrowserRefresh = false;
        UpdateFileBrowser(currentDir);
        FocusBrowserOnLastGame();
    }

    const u32 held = cs.wpadHeld;
    const u32 pressed = cs.wpadPressed;
    const u32 gcHeld = cs.gcHeld;
    const u32 gcPressed = cs.gcPressed;

    if (held || gcHeld || cs.irValid || fabsf(cs.leftX) > 0.25f || fabsf(cs.leftY) > 0.25f ||
        fabsf(cs.rightX) > 0.16f || fabsf(cs.rightY) > 0.16f) {
        g_humanInputSeen = true;
    }

    // HOME always quits cleanly.
    if ((pressed & WPAD_BUTTON_HOME) || (pressed & WPAD_CLASSIC_BUTTON_HOME)) {
        runEmulatorThread = false;
        PPCCompilerBarrier();
        KThreadJoin(&emulatorThread);
        ShutdownAudio();
        StopAndDeleteCore();
        ShutdownInputs();
        exit(0);
    }

#if NOODS_LIBWIIUPDATE
    // Update popup: only outside a running game, so emulation never loses its
    // controls to it. While it is open it has the controls.
    if (!(romLoaded && !showFileBrowser && !showSettingsMenu)) {
        u32 popBtns = pressed;
        if (pressed & WPAD_CLASSIC_BUTTON_A) popBtns |= WPAD_BUTTON_A;
        if (pressed & WPAD_CLASSIC_BUTTON_B) popBtns |= WPAD_BUTTON_B;
        if (gcPressed & PAD_BUTTON_A)        popBtns |= WPAD_BUTTON_A;
        if (gcPressed & PAD_BUTTON_B)        popBtns |= WPAD_BUTTON_B;
        const int st = WIIUPDATE_Popup(popBtns, &g_updatePopup);
        if (st == WIIUPDATE_POPUP_EXIT) {
            // Installed: back to the loader, as the HOME button does.
            Settings::save();
            runEmulatorThread = false;
            PPCCompilerBarrier();
            KThreadJoin(&emulatorThread);
            ShutdownAudio();
            StopAndDeleteCore();
            ShutdownInputs();
            exit(0);
        }
        g_updatePopupOpen = (st == WIIUPDATE_POPUP_OPEN);
        if (g_updatePopupOpen) return;
    } else {
        g_updatePopupOpen = false;
    }
#endif

    // -----------------------------------------------------------------------
    // Settings menu — highest priority, blocks everything else.
    // -----------------------------------------------------------------------
    if (showSettingsMenu) {
        HandleSettingsInput(cs);
        return;
    }

    // -----------------------------------------------------------------------
    // File browser
    // -----------------------------------------------------------------------
    if (showFileBrowser) {
        if (!dirContents.empty()) {
            static bool stickUpLast = false;
            static bool stickDownLast = false;
            static bool stickLeftLast = false;
            static bool stickRightLast = false;

            bool analogUp = (cs.leftY > 0.42f);
            bool analogDown = (cs.leftY < -0.42f);
            bool analogLeft = (cs.leftX < -0.42f);
            bool analogRight = (cs.leftX > 0.42f);

            bool upHeld = (held & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) || (gcHeld & PAD_BUTTON_UP) || analogUp;
            bool downHeld =
                (held & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) || (gcHeld & PAD_BUTTON_DOWN) || analogDown;
            bool upDown = (pressed & (WPAD_BUTTON_UP | WPAD_CLASSIC_BUTTON_UP)) || (gcPressed & PAD_BUTTON_UP) ||
                          (analogUp && !stickUpLast);
            bool downDown = (pressed & (WPAD_BUTTON_DOWN | WPAD_CLASSIC_BUTTON_DOWN)) ||
                            (gcPressed & PAD_BUTTON_DOWN) || (analogDown && !stickDownLast);
            bool leftDown = (pressed & (WPAD_BUTTON_LEFT | WPAD_CLASSIC_BUTTON_LEFT)) ||
                            (gcPressed & PAD_BUTTON_LEFT) || cs.classicLDown || cs.gcAnalogLDown ||
                            (pressed & WPAD_CLASSIC_BUTTON_ZL) || (analogLeft && !stickLeftLast);
            bool rightDown = (pressed & (WPAD_BUTTON_RIGHT | WPAD_CLASSIC_BUTTON_RIGHT)) ||
                             (gcPressed & PAD_BUTTON_RIGHT) || cs.classicRDown || cs.gcAnalogRDown ||
                             (pressed & WPAD_CLASSIC_BUTTON_ZR) || (analogRight && !stickRightLast);

            stickUpLast = analogUp;
            stickDownLast = analogDown;
            stickLeftLast = analogLeft;
            stickRightLast = analogRight;

            bool performUp = false;
            bool performDown = false;

            if (upDown || downDown) {
                scrollHoldTimer = 0;
                if (upDown) performUp = true;
                if (downDown) performDown = true;
            } else if (upHeld || downHeld) {
                scrollHoldTimer++;
                if (scrollHoldTimer >= SCROLL_DELAY_INITIAL) {
                    if ((scrollHoldTimer - SCROLL_DELAY_INITIAL) % SCROLL_DELAY_REPEATED == 0) {
                        if (upHeld) performUp = true;
                        if (downHeld) performDown = true;
                    }
                }
            } else {
                scrollHoldTimer = 0;
            }

            if (performDown) {
                selectedItemIndex++;
                if (selectedItemIndex >= (int)dirContents.size()) {
                    selectedItemIndex = (dirContents.size() > 1 && dirContents[0].name == "..") ? 1 : 0;
                    displayOffset = 0;
                }
                if (selectedItemIndex >= displayOffset + BROWSER_VISIBLE)
                    displayOffset = selectedItemIndex - (BROWSER_VISIBLE - 1);
            }
            if (performUp) {
                selectedItemIndex--;
                if (selectedItemIndex < 0) {
                    selectedItemIndex = (int)dirContents.size() - 1;
                    displayOffset = std::max(0, selectedItemIndex - (BROWSER_VISIBLE - 1));
                }
                if (selectedItemIndex < displayOffset) displayOffset = selectedItemIndex;
            }

            if (leftDown) {
                selectedItemIndex -= BROWSER_VISIBLE;
                if (selectedItemIndex < 0) selectedItemIndex = 0;
                displayOffset = std::max(0, selectedItemIndex - BROWSER_VISIBLE / 2);
            }
            if (rightDown) {
                selectedItemIndex += BROWSER_VISIBLE;
                if (selectedItemIndex >= (int)dirContents.size()) selectedItemIndex = (int)dirContents.size() - 1;
                displayOffset = std::max(
                    0, std::min((int)dirContents.size() - BROWSER_VISIBLE, selectedItemIndex - BROWSER_VISIBLE / 2));
            }

            if ((pressed & (WPAD_BUTTON_A | WPAD_BUTTON_2 | WPAD_CLASSIC_BUTTON_A)) || (gcPressed & PAD_BUTTON_A)) {
                g_browserNotice = "";
                BrowserItem selected = dirContents[selectedItemIndex];
                if (selected.isDirectory) {
                    if (selected.name == "..") {
                        size_t slash = currentDir.find_last_of('/', currentDir.length() - 2);
                        if (slash != std::string::npos) currentDir = currentDir.substr(0, slash + 1);
                    } else {
                        currentDir += selected.name + "/";
                    }
                    UpdateFileBrowser(currentDir);
                } else {
                    std::string romPath = currentDir + selected.name;
                    g_lastLoadedName = selected.name;

                    PPCIrqState st = PPCIrqLockByMsr();
                    romToLoadPath = romPath;
                    romLoaded = false;
                    romLoading = true;
                    triggerRomUnload = false;
                    triggerRomLoad = true;
                    PPCIrqUnlockByMsr(st);

                    g_humanInputSeen = true;
                    g_cursorNeedsCenter = true;
                    showFileBrowser = false;

                    dirContents.clear();
                    dirContents.shrink_to_fit();
                }
            }
        }

        // B (or 1 on Wiimote): go up a directory, or close browser if a ROM is already loaded.
        if ((pressed & (WPAD_BUTTON_B | WPAD_BUTTON_1 | WPAD_CLASSIC_BUTTON_B)) || (gcPressed & PAD_BUTTON_B)) {
            if (currentDir != "sd:/" && currentDir != "sd://" && currentDir != "sd:") {
                size_t slash = currentDir.find_last_of('/', currentDir.length() - 2);
                if (slash != std::string::npos) {
                    currentDir = currentDir.substr(0, slash + 1);
                    UpdateFileBrowser(currentDir);
                }
            } else if (romLoaded) {
                showFileBrowser = false;
            }
        }

        // Open Settings from browser via X, MINUS, or B+PLUS / B+START combo.
        if (CheckSettingsCombo(cs) ||
            (pressed & (WPAD_CLASSIC_BUTTON_X | WPAD_BUTTON_MINUS | WPAD_CLASSIC_BUTTON_MINUS)) ||
            (gcPressed & PAD_BUTTON_X)) {
            settingsMenuIndex = SettingsIndexOf(&s_quitToHomeSentinel);
            OpenSettingsMenu();
        }
    }
    // -----------------------------------------------------------------------
    // In-game (emulation running or loading, browser closed)
    // -----------------------------------------------------------------------
    else {
        static bool s_stickOverridesIr = false;
        static bool s_prevIrValid = false;
        static float s_prevIrX = -1000.0f;
        static float s_prevIrY = -1000.0f;

        const bool isGbaGame = (romLoaded && ndsCore) ? ndsCore->gbaMode : false;
        uint16_t ndsButtons = MapInputsToNDS(cs, isGbaGame);

        float dsLeft = 0.0f, dsTop = 0.0f, dsRight = 0.0f, dsBottom = 0.0f;
        bool touchVis = !isGbaGame && Wii_GetTouchScreenRect(&dsLeft, &dsTop, &dsRight, &dsBottom) &&
                        dsRight > dsLeft && dsBottom > dsTop;

        if (!isGbaGame && g_humanInputSeen && g_cursorNeedsCenter && touchVis) {
            g_cursorX = 0.5f * (dsLeft + dsRight);
            g_cursorY = 0.5f * (dsTop + dsBottom);
            g_stickCursorOn = true;
            g_cursorNeedsCenter = false;
        }

        bool isTouching = false;
        g_cursorShow = g_stickCursorOn && !isGbaGame;

        if (!isGbaGame && cs.irValid) {
            float dx = cs.irX - s_prevIrX;
            float dy = cs.irY - s_prevIrY;
            bool irMoved = !s_prevIrValid || ((dx * dx + dy * dy) > 25.0f);
            if (!s_stickOverridesIr || irMoved || (held & WPAD_BUTTON_A)) {
                s_stickOverridesIr = false;
                g_cursorX = cs.irX;
                g_cursorY = cs.irY;
                g_stickCursorOn = true;
                g_cursorShow = true;
            }
            if (held & WPAD_BUTTON_A) {
                isTouching = true;
                g_cursorShow = true;
            }
            s_prevIrValid = true;
            s_prevIrX = cs.irX;
            s_prevIrY = cs.irY;
        } else {
            s_prevIrValid = false;
        }

        if (!isGbaGame && (fabsf(cs.rightX) > 0.16f || fabsf(cs.rightY) > 0.16f)) {
            s_stickOverridesIr = true;
            g_cursorX += cs.rightX * 4.5f;
            g_cursorY -= cs.rightY * 4.5f;
            g_stickCursorOn = true;
            g_cursorShow = true;

            if (g_cursorX < 0.0f) g_cursorX = 0.0f;
            if (g_cursorX > 640.0f) g_cursorX = 640.0f;
            if (g_cursorY < 0.0f) g_cursorY = 0.0f;
            if (g_cursorY > 480.0f) g_cursorY = 480.0f;
        }

        // When one screen fills the picture (one screen alone, or one big with the other in a
        // corner), Classic ZR or GameCube Z swaps which screen that is, so a single-screen CRT
        // setup can flip to the touch screen and back with one press. Those buttons then don't
        // touch; Classic ZL and the pointer with A still do.
        const bool swapByButton =
            !isGbaGame && Settings::swapButton && Settings::screenLayout >= 4 && Settings::screenLayout <= 7;
        if (swapByButton && ((cs.wpadPressed & WPAD_CLASSIC_BUTTON_ZR) || (cs.gcPressed & PAD_TRIGGER_Z))) {
            Settings::screenSwap = Settings::screenSwap ? 0 : 1;
        }
        const u32 touchClassic =
            swapByButton ? WPAD_CLASSIC_BUTTON_ZL : (WPAD_CLASSIC_BUTTON_ZL | WPAD_CLASSIC_BUTTON_ZR);

        if (!isGbaGame && !swapByButton && (gcHeld & PAD_TRIGGER_Z)) {
            s_stickOverridesIr = true;
            isTouching = true;
            g_stickCursorOn = true;
            g_cursorShow = true;
        }

        if (!isGbaGame && (held & touchClassic)) {
            s_stickOverridesIr = true;
            isTouching = true;
            g_stickCursorOn = true;
            g_cursorShow = true;
        }

        int16_t touchX = 0;
        int16_t touchY = 0;

        if (g_cursorShow) {
            // In a corner layout the upper screen can sit on top of the lower one; a press
            // there lands on the upper screen, so it doesn't touch.
            if (touchVis && !Wii_TouchOccluded(g_cursorX, g_cursorY)) {
                bool inside =
                    (g_cursorX >= dsLeft && g_cursorX <= dsRight && g_cursorY >= dsTop && g_cursorY <= dsBottom);
                if (inside || (isTouching && Settings::stylusEdgeClamp)) {
                    // Clamp off-screen press to nearest edge (cyan square outside → touch at boundary)
                    float cx = g_cursorX;
                    if (cx < dsLeft)
                        cx = dsLeft;
                    else if (cx > dsRight)
                        cx = dsRight;
                    float cy = g_cursorY;
                    if (cy < dsTop)
                        cy = dsTop;
                    else if (cy > dsBottom)
                        cy = dsBottom;
                    // Across and down the screen as drawn, turned back into the DS screen's own
                    // directions when the screens are rotated.
                    float su, sv;
                    Wii_TouchToDS((cx - dsLeft) / (dsRight - dsLeft), (cy - dsTop) / (dsBottom - dsTop), &su, &sv);
                    float fx = su * 256.0f;
                    float fy = sv * 192.0f;
                    if (fx < 0.0f)
                        fx = 0.0f;
                    else if (fx > 255.0f)
                        fx = 255.0f;
                    if (fy < 0.0f)
                        fy = 0.0f;
                    else if (fy > 191.0f)
                        fy = 191.0f;
                    touchX = (int16_t)fx;
                    touchY = (int16_t)fy;
                    // keep isTouching (a press outside is clamped to the edge)
                } else {
                    isTouching = false;
                }
            } else {
                isTouching = false;
            }
        }

        PPCIrqState st = PPCIrqLockByMsr();
        g_ndsButtons = ndsButtons;
        g_ndsTouching = isTouching;
        g_ndsTouchX = touchX;
        g_ndsTouchY = touchY;
        PPCIrqUnlockByMsr(st);

        // Open Settings while in-game via B+PLUS / MINUS+PLUS / B+START
        // (even when the top-left menu is hidden — unhides & reopens it immediately!).
        if (CheckSettingsCombo(cs)) {
            settingsMenuIndex = SettingsIndexOf(&s_quitGameSentinel); // instant game switching
            OpenSettingsMenu();
        }
    }
}

int main(int argc, char **argv)
{
    MALLOC_MEM2 = 1;
    Wii_VideoInit();
    msMark(0);
    InitializeMem2Arena();

#if NOODS_LIBWIIINPUT
    // The mouse stays off: nothing in the UI reads it.
    {
        const s32 inputRc = INPUT_InitEx(INPUT_INIT_NO_MOUSE | INPUT_INIT_NO_DATAFORMAT);
        SYS_Report("[NOODS] INPUT_InitEx rc=%d\n", (int)inputRc);
    }
    INPUT_SetScreenSize(640, 480);
    msMark(1);
    msMark(2);
#else
    PAD_Init();
    msMark(1);
    WPAD_Init();
    msMark(2);
#endif

    InitializeNDS();
    msMark(3);
#if NOODS_LIBWIIUPDATE
    // Crash reporting (Sentry) is deliberately off: WIIUPDATE_CrashInit is never
    // called, so no crash hook is installed, no record is kept and nothing is
    // ever posted. Do not add a DSN here.
    // One check at launch on the library's own thread; failures are silent.
    WIIUPDATE_SetAppPath(argc > 0 ? argv[0] : nullptr);
    WIIUPDATE_Start(NOODS_UPDATE_OWNER, NOODS_UPDATE_REPO, NOODS_APP_VERSION);
#else
    (void)argc;
    (void)argv;
#endif

    while (true) {
#if NOODS_BENCH_HW
        if (!runEmulatorThread) {
            KThreadJoin(&emulatorThread);
            ShutdownAudio();
            StopAndDeleteCore();
            exit(0);
        }
#endif
        ScanWiiInputs();

        const uint32_t *renderTop = nullptr;
        const uint32_t *renderBottom = nullptr;
        bool haveFrame = false;
        const bool inGame = romLoaded && !showFileBrowser && !showSettingsMenu;
#if NOODS_LIBWIIUPDATE && defined(NOODS_UPDATE_TRACE)
        {
            // Test builds only (EXTRA_DEFS=-DNOODS_UPDATE_TRACE): log each update state change.
            static int s_lastUpd = -1, s_lastInst = -1;
            const int us = (int)WIIUPDATE_State(), is = (int)WIIUPDATE_InstallState();
            if (us != s_lastUpd || is != s_lastInst) {
                SYS_Report("[NOODS] UPDATE_TRACE state=%d install=%d popup=%d msg=%s\n", us, is,
                           (int)g_updatePopupOpen, WIIUPDATE_Message());
                s_lastUpd = us;
                s_lastInst = is;
            }
        }
#endif

        if (romLoaded && !showFileBrowser) {
            if (inGame) {
                PPCIrqState st = PPCIrqLockByMsr();
                haveFrame = newFrameReady;
                if (haveFrame) {
                    uint32_t *tmp = frontBuffer;
                    frontBuffer = backBuffer;
                    backBuffer = tmp;
                    const bool tf = frontIs565;
                    frontIs565 = backIs565;
                    backIs565 = tf;
                    const Gpu::Direct3DInfo td3 = frontDirect3D;
                    frontDirect3D = backDirect3D;
                    backDirect3D = td3;
                    const Gpu::DirectM5Info tdm = frontDirectM5;
                    frontDirectM5 = backDirectM5;
                    backDirectM5 = tdm;
                    newFrameReady = false;
                    perf.renderFrameCount++;
                }
                PPCIrqUnlockByMsr(st);
            }

            renderTop = frontBuffer;
            if (ndsCore && ndsCore->gbaMode)
                renderBottom = bottomScreenBuffer;
            else
                renderBottom = frontBuffer + (NDS_SCREEN_WIDTH * NDS_SCREEN_HEIGHT);
        } else {
            renderTop = topScreenBuffer;
            renderBottom = bottomScreenBuffer;
        }

        static uint32_t lastSecFrames = 0;
        static u64 lastFpsTick = 0;
        u64 nowFpsTick = PPCGetTickCount();
        if (!inGame || lastFpsTick == 0) {
            lastFpsTick = nowFpsTick;
            lastSecFrames = perf.renderFrameCount;
        } else {
            u64 elapsedUs = PPCTicksToUs(nowFpsTick - lastFpsTick);
            if (elapsedUs >= 1000000ULL) {
                perf.fps = (float)(perf.renderFrameCount - lastSecFrames) * 1000000.0f / (float)elapsedUs;
                lastSecFrames = perf.renderFrameCount;
                lastFpsTick = nowFpsTick;
            }
        }

        // -------------------------------------------------------------------
        // Overlay — settings menu takes all 8 lines when open; Hide Top Menu
        // suppresses the entire top-left box until re-opened via hotkey.
        // -------------------------------------------------------------------
#if NOODS_LIBWIIUPDATE
        const bool shouldShowOverlay = g_updatePopupOpen || showSettingsMenu || (s_hideTopMenu == 0);
#else
        const bool shouldShowOverlay = showSettingsMenu || (s_hideTopMenu == 0);
#endif
        const bool inGameHud = !showSettingsMenu && !showFileBrowser && !romLoading;
#if NOODS_LIBWIIUPDATE
        Wii_MenuSetEnabled(shouldShowOverlay, inGameHud && !g_updatePopupOpen);
#else
        Wii_MenuSetEnabled(shouldShowOverlay, inGameHud);
#endif
        if (shouldShowOverlay) {
#if NOODS_LIBWIIUPDATE
            if (g_updatePopupOpen) {
                // Title, the message wrapped at spaces, detail, progress bar, button hints.
                Wii_MenuTitle(0, g_updatePopup.title ? g_updatePopup.title : "UPDATE", nullptr);
                Wii_MenuText(1, MENU_TEXT, "");
                const int room = MENU_COLS - 2;
                const char *t = g_updatePopup.text;
                int row = 2;
                while (row < 11) {
                    int len = (int)strlen(t);
                    if (len > room) {
                        len = room;
                        while (len > 0 && t[len] != ' ')
                            len--; // break at a space
                        if (len == 0) len = room;
                    }
                    Wii_MenuText(row++, MENU_TEXT, "%.*s", len, t);
                    t += len;
                    while (*t == ' ')
                        t++;
                }
                Wii_MenuText(11, MENU_TEXT, "");
                Wii_MenuText(12, MENU_VALUE, "%s", g_updatePopup.detail ? g_updatePopup.detail : "");
                if (g_updatePopup.progress >= 0) {
                    char bar[MENU_COLS + 1];
                    const int width = 24;
                    const int fill = g_updatePopup.progress * width / 100;
                    for (int k = 0; k < width; k++)
                        bar[k] = k < fill ? '#' : '-';
                    snprintf(bar + width, sizeof(bar) - width, " %3d%%", g_updatePopup.progress);
                    Wii_MenuText(13, MENU_VALUE, "%s", bar);
                } else {
                    Wii_MenuText(13, MENU_TEXT, "");
                }
                Wii_MenuText(14, MENU_TEXT, "");
                Wii_MenuText(15, MENU_HINT, "%s", g_updatePopup.hint ? g_updatePopup.hint : "");
            } else
#endif
            if (showSettingsMenu) {
                DrawSettingsOverlay();
            } else if (showFileBrowser) {
                char where[16];
                snprintf(where, sizeof(where), "%d/%d", dirContents.empty() ? 0 : selectedItemIndex + 1,
                         (int)dirContents.size());
                Wii_MenuTitle(0, "NOODS", where);

                // The folder, cut from the left when it's too long to fit.
                const int room = MENU_COLS - 2;
                if ((int)currentDir.size() > room)
                    Wii_MenuText(1, MENU_HEADER, "...%s", currentDir.c_str() + currentDir.size() - (room - 3));
                else
                    Wii_MenuText(1, MENU_HEADER, "%s", currentDir.c_str());

                for (int line = 0; line < BROWSER_VISIBLE; line++) {
                    const int i = displayOffset + line;
                    if (i >= (int)dirContents.size()) {
                        Wii_MenuText(2 + line, MENU_TEXT, "");
                        continue;
                    }
                    std::string name = dirContents[i].name;
                    if (dirContents[i].isDirectory) name += "/";
                    Wii_MenuItem(2 + line, i == selectedItemIndex, false, name.c_str(), "");
                }
                Wii_MenuText(14, MENU_NOTICE, "%s", g_browserNotice.c_str());
                Wii_MenuText(15, MENU_HINT, "A OPEN    B UP    -/X SETTINGS");
            } else if (romLoading) {
                Wii_MenuTitle(0, "LOADING", nullptr);
                Wii_MenuText(1, MENU_TEXT, "");
                Wii_MenuText(2, MENU_VALUE, "%s", g_lastLoadedName.c_str());
                Wii_MenuText(3, MENU_TEXT, "");
                Wii_MenuText(4, MENU_TEXT, "Please wait...");
                ClearMenuRows(5, 15);
            } else {
                // Present FPS excludes frames skipped by the GPU; Core::fps counts
                // every emulated video frame. Show both with 1 decimal place.
                Wii_MenuHud("%4.1f FPS  EMU %4.1f  B+PLUS MENU", perf.fps, ndsCore ? ndsCore->fpsFloat : 0.0f);
            }
        }

        static bool prevActiveRom = false;
        static float prevCursorX = -1.0f, prevCursorY = -1.0f;
        static bool prevCursorShow = false;
        static bool firstFrame = true;

        const bool activeRom = romLoaded && !showFileBrowser;
        bool isGba = (activeRom && ndsCore) ? ndsCore->gbaMode : false;
        bool modeChanged = (activeRom != prevActiveRom) || firstFrame;

        prevActiveRom = activeRom;
        firstFrame = false;

        uint64_t videoT0 = PPCGetTickCount();
        Wii_GxLock(); // v1.108: the emulator thread also draws with GX (hardware 3D)
        const bool isPreTiled = (renderTop == frontBuffer && frontIs565 && !isGba);
        Wii_VideoSetPreTiled(isPreTiled);
        if (isPreTiled && frontDirect3D.screenIdx >= 0)
            Wii_VideoSetDirect3D(frontDirect3D.tex3d, frontDirect3D.texGen, frontDirect3D.screenIdx,
                                 frontDirect3D.backdropRgb6, frontDirect3D.opaque3d, frontDirect3D.behindTex,
                                 frontDirect3D.behindGen);
        else
            Wii_VideoSetDirect3D(nullptr, 0, -1, 0, false);
        if (isPreTiled && frontDirectM5.screenIdx >= 0) {
            WiiDirectM5Info wi = {};
            wi.screenIdx = frontDirectM5.screenIdx;
            wi.backdropRgb6 = frontDirectM5.backdropRgb6;
            for (int k = 0; k < 2; k++) {
                wi.layers[k].tex = frontDirectM5.layers[k].tex;
                wi.layers[k].texGen = frontDirectM5.layers[k].texGen;
                wi.layers[k].width = frontDirectM5.layers[k].width;
                wi.layers[k].height = frontDirectM5.layers[k].height;
                wi.layers[k].startX = frontDirectM5.layers[k].startX;
                wi.layers[k].startY = frontDirectM5.layers[k].startY;
                wi.layers[k].pa = frontDirectM5.layers[k].pa;
                wi.layers[k].pb = frontDirectM5.layers[k].pb;
                wi.layers[k].pc = frontDirectM5.layers[k].pc;
                wi.layers[k].pd = frontDirectM5.layers[k].pd;
                wi.layers[k].prio = frontDirectM5.layers[k].prio;
                wi.layers[k].wrap = frontDirectM5.layers[k].wrap;
            }
            Wii_VideoSetDirectM5(&wi);
        } else {
            Wii_VideoSetDirectM5(nullptr);
        }
        Wii_VideoRender(renderTop, renderBottom, isGba, haveFrame || modeChanged || !activeRom);
        uint64_t videoT1 = PPCGetTickCount();
        Wii_VideoFlushAsync();
        Wii_GxUnlock();
        uint64_t videoT2 = PPCGetTickCount();
        VIDEO_WaitVSync();
        uint64_t videoT3 = PPCGetTickCount();
        videoRenderTicks += videoT1 - videoT0;
        videoFlushTicks += videoT2 - videoT1;
        videoVsyncTicks += videoT3 - videoT2;
        videoLoopCount++;
    }

    return 0;
}
