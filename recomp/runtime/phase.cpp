// HP2_PHASES=1 (phase.h): the game's thread by what it is doing, each thread of the process by what it costs.
#include "phase.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "ps2.h"

// the working build: in a race every 2 seconds for those 2 seconds alone (phase_frame). On by default from 2026-12-02 (the cores'
// work), off again the same night (the user: "turn this logging off, it gets in the way of judging"): HP2_PHASES=1 turns it on.
bool g_phases_on = getenv("HP2_PHASES") && atoi(getenv("HP2_PHASES")) != 0;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <tlhelp32.h>

bool pc_racing();
extern FILE *g_hle_log;

namespace {

const char *const kNames[PH_COUNT] = {
    "other",        "wait: tick",   "wait: vsync", "wait: renderer", "ai",       "physics",       "collisions", "particles", "sound (game)",
    "world: rest",  "iop call",     "disc read",   "file queue",     "loading",  "game flow",     "menu",       "display: rest",
    "culling",      "scenery",      "cars",        "world objects",  "effects",  "polys",         "hud",        "strips: visible", "strips: out", "lists (port)", "textures (port)",
    "wait: depth",
};
const int kViews = 34;              // view 0: none; a render target's number + 1, the last for any above
struct Account {
    unsigned long long tsc[kViews][PH_COUNT];
    unsigned long long tsc_from, qpc_from;
    unsigned frames;
    std::map<DWORD, unsigned long long> cycles_from;    // each thread's cycles when the account began
};
Account g_acc[2];                   // 0 all but the race, 1 the race
int g_now;                          // the account being added to
int g_stack[32], g_depth;           // the phases entered; the innermost counts
int g_view;
unsigned long long g_last;          // the counter when the phase or the view last changed
DWORD g_game_thread;
std::mutex g_names_lock;
std::map<DWORD, std::string> g_names;

inline void lap()
{
    const unsigned long long t = __rdtsc();
    g_acc[g_now].tsc[g_view][g_depth ? g_stack[g_depth - 1] : PH_OTHER] += t - g_last;
    g_last = t;
}

std::map<DWORD, unsigned long long> thread_cycles()
{
    std::map<DWORD, unsigned long long> out;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    THREADENTRY32 e = {sizeof e};
    const DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &e); ok; ok = Thread32Next(snap, &e)) {
        if (e.th32OwnerProcessID != pid) continue;
        if (const HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID)) {
            ULONG64 cycles = 0;
            if (QueryThreadCycleTime(h, &cycles)) out[e.th32ThreadID] = cycles;
            CloseHandle(h);
        }
    }
    CloseHandle(snap);
    return out;
}

void begin(Account &a)
{
    memset(a.tsc, 0, sizeof a.tsc);
    a.frames = 0;
    a.tsc_from = __rdtsc();
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    a.qpc_from = (unsigned long long)q.QuadPart;
    a.cycles_from = thread_cycles();
}

void report(const Account &a, const char *what)
{
    LARGE_INTEGER q, f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    const double seconds = (double)((unsigned long long)q.QuadPart - a.qpc_from) / (double)f.QuadPart;
    const unsigned long long span = __rdtsc() - a.tsc_from;
    if (seconds < 0.5 || !span || !a.frames) return;
    const double ms = seconds * 1000.0 / (double)span;      // a count of the counter in milliseconds
    fprintf(g_hle_log, "phases: %s: %.1f s, %u frames, %.2f ms a frame\n", what, seconds, a.frames, seconds * 1000.0 / a.frames);
    unsigned long long by_phase[PH_COUNT] = {}, by_view[kViews] = {}, all = 0;
    for (int v = 0; v < kViews; v++)
        for (int p = 0; p < PH_COUNT; p++) by_phase[p] += a.tsc[v][p], by_view[v] += a.tsc[v][p], all += a.tsc[v][p];
    for (int p = 0; p < PH_COUNT; p++)
        if (by_phase[p])
            fprintf(g_hle_log, "phases:   %-16s %7.3f ms a frame  %5.1f %%\n", kNames[p], (double)by_phase[p] * ms / a.frames, 100.0 * (double)by_phase[p] / (double)all);
    // the display by the picture it was building: every phase of it under that picture
    for (int v = 1; v < kViews; v++) {
        if (!by_view[v]) continue;
        fprintf(g_hle_log, "phases:   picture %2d: %7.3f ms a frame  %5.1f %% |", v - 1, (double)by_view[v] * ms / a.frames, 100.0 * (double)by_view[v] / (double)all);
        for (int p = 0; p < PH_COUNT; p++)
            if ((double)a.tsc[v][p] * ms / a.frames >= 0.005) fprintf(g_hle_log, " %s %.3f", kNames[p], (double)a.tsc[v][p] * ms / a.frames);
        fprintf(g_hle_log, "\n");
    }
    // the threads: cycles of the processor each has used since the account began, as a share of one core over that time
    const std::map<DWORD, unsigned long long> cycles = thread_cycles();
    std::lock_guard<std::mutex> lock(g_names_lock);
    double sum = 0;
    for (const auto &t : cycles) {
        const auto was = a.cycles_from.find(t.first);
        const unsigned long long used = t.second - (was == a.cycles_from.end() ? 0 : was->second);
        const double share = 100.0 * (double)used / (double)span;
        sum += share;
        if (share < 0.05) continue;
        const auto name = g_names.find(t.first);
        fprintf(g_hle_log, "phases:   thread %-12s %6.2f %% of a core, %.2f ms a frame, %.3f bn cycles\n",
                name == g_names.end() ? ("#" + std::to_string(t.first)).c_str() : name->second.c_str(), share, (double)used * ms / a.frames, (double)used / 1e9);
    }
    fprintf(g_hle_log, "phases:   all threads %.1f %% of a core\n", sum);
    fflush(g_hle_log);
}

}   // namespace

void phase_thread(const char *name)
{
    if (!g_phases_on) return;
    std::lock_guard<std::mutex> lock(g_names_lock);
    g_names[GetCurrentThreadId()] = name;
}

void phase_enter(int phase)
{
    if (GetCurrentThreadId() != g_game_thread || g_depth >= 32) {
        if (g_game_thread) return;
        // the first phase of all is the game's thread's
        g_game_thread = GetCurrentThreadId();
        phase_thread("game");
        g_last = __rdtsc();
        begin(g_acc[0]);
        begin(g_acc[1]);
    }
    lap();
    g_stack[g_depth++] = phase;
}

void phase_leave()
{
    if (GetCurrentThreadId() != g_game_thread || !g_depth) return;
    lap();
    g_depth--;
}

void phase_view(int target)
{
    if (!g_phases_on || GetCurrentThreadId() != g_game_thread) return;
    lap();
    g_view = target < 0 ? 0 : target + 1 < kViews ? target + 1 : kViews - 1;
}

void phase_frame()
{
    if (!g_phases_on || GetCurrentThreadId() != g_game_thread) return;
    lap();
    g_acc[g_now].frames++;
    static ULONGLONG told;
    const ULONGLONG t = GetTickCount64();
    const int now = pc_racing() ? 1 : 0;
    if (now != g_now) {
        report(g_acc[g_now], g_now ? "the race, at its end" : "all but the race, till this race");
        g_now = now;
        begin(g_acc[g_now]);
        told = t;
        g_last = __rdtsc();
    } else if (g_now && t - told >= 2000) {
        // the race: the last 2 seconds alone (the working build), so a heavy stretch of the track shows as itself
        report(g_acc[g_now], "the race, the last 2 s");
        begin(g_acc[g_now]);
        told = t;
        g_last = __rdtsc();
    } else if (!g_now && t - told >= 15000) {
        report(g_acc[g_now], "all but the race so far");
        told = t;
        g_last = __rdtsc();         // the report's own time is no phase
    }
}

#else
void phase_enter(int) {}
void phase_leave() {}
void phase_view(int) {}
void phase_frame() {}
void phase_thread(const char *) {}
#endif

// ---- the game's functions that are phases as they are ----------------------------------------------
#define PHASE_HOOK(name, phase) \
    void HOOK_##name(Ctx &c, void (*orig)(Ctx &)) \
    { \
        Phase timed(phase); \
        orig(c); \
    }
PHASE_HOOK(Think__3Carf, PH_AI)
PHASE_HOOK(GlobalCopThink__Ff, PH_AI)
PHASE_HOOK(DoWheelForces__3Car, PH_PHYSICS)
PHASE_HOOK(Drive__3Carf, PH_PHYSICS)
PHASE_HOOK(BeginMovement__3Carf, PH_PHYSICS)
PHASE_HOOK(DoTimestepMove__5Worldf, PH_PHYSICS)
void steps60_finish_movement(Ctx &c, void (*orig)(Ctx &));  // recomp/renderer/game/steps60.cpp: its checks every eighth loop and the like
void HOOK_FinishMovement__3Carf(Ctx &c, void (*orig)(Ctx &))
{
    Phase timed(PH_PHYSICS);
    steps60_finish_movement(c, orig);
}
PHASE_HOOK(DoTimestepCollisions__5Worldf, PH_COLLISIONS)
void native_hot_DoTimeStep(Ctx &c, void (*orig)(Ctx &));     // the named C++ one (native_phys.cpp) or the generated one
void HOOK_DoTimeStep__16AcidEffectSystemf(Ctx &c, void (*orig)(Ctx &))
{
    Phase timed(PH_PARTICLES);
    native_hot_DoTimeStep(c, orig);
}
PHASE_HOOK(emProcessAllEvents__Fv, PH_SOUND)
PHASE_HOOK(FakeEngineTask__3Car, PH_SOUND)
PHASE_HOOK(Update__5soundv, PH_SOUND)
PHASE_HOOK(ServiceQueuedFiles__Fv, PH_FILEQ)
PHASE_HOOK(LoadResourceIfFileTransferFinished__12ResourceFile, PH_LOADING)
PHASE_HOOK(WaitUntilVSync__Fv, PH_WAIT_VSYNC)
PHASE_HOOK(eWaitUntilRenderingDone__Fv, PH_WAIT_VSYNC)
PHASE_HOOK(MenuSystemTick__Fv, PH_MENU)
PHASE_HOOK(ServiceGameFlow__Fv, PH_GAMEFLOW)
// RenderCars draws the hood view's own car (Extras > Hood Camera, pcsettings.cpp): the camera's car to pass by (+444) is left
// empty for this call only, the sounds and the dash still go by it
u32 pc_hood_view_camera(u32 view);
void pc_hood_drawing(bool on);
long long steps60_blink();      // recomp/renderer/game/steps60.cpp
void HOOK_RenderCars__FP5eView(Ctx &c, void (*orig)(Ctx &))
{
    Phase timed(PH_CARS);
    const u32 cam = pc_hood_view_camera(c.r[4].w[0]);
    const u32 own = cam ? LW(cam + 444) : 0;
    if (cam) SW(cam + 444, 0), pc_hood_drawing(true);
    // a car put back on the road blinks by the last bit of eFrameCounter: 30 times a second, whatever the race's rate
    const u32 pictures = LW(0x32f644);
    const long long steps = steps60_blink();
    if (steps >= 0) SW(0x32f644, (u32)steps);
    orig(c);
    SW(0x32f644, pictures);
    if (cam) SW(cam + 444, own), pc_hood_drawing(false);
}
PHASE_HOOK(RenderPlayers__6PlayerP5eView, PH_CARS)
PHASE_HOOK(RenderWorldObjects__FP5eView, PH_WORLD_OBJECTS)
PHASE_HOOK(AttachSolidPolys__FP9eDmaChainT0, PH_POLYS)

// the picture the game builds from here on: the render target's first word is its number
void HOOK_eSetCurrentRenderTarget__FP13eRenderTarget(Ctx &c, void (*orig)(Ctx &))
{
    if (g_phases_on) phase_view(c.r[4].w[0] ? (int)LW(c.r[4].w[0]) : -1);
    orig(c);
}
