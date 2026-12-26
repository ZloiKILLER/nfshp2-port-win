// The platform side of running as a game of its own (host.h).
#include "host.h"
#include "pcheap.h"

#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

static bool g_windowed;                 // nobody sees stderr: the player gets a message box
static bool g_log_to_file;              // and speed.log has what was written

bool host_resource(const char *name, const uint8_t *&p, size_t &n)
{
    HRSRC r = FindResourceA(nullptr, name, (LPCSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    p = g ? (const uint8_t *)LockResource(g) : nullptr;
    n = p ? SizeofResource(nullptr, r) : 0;
    return p != nullptr;
}

std::string host_exe_dir()
{
#ifdef _WIN32
    char exe[MAX_PATH];
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH)) {
        std::string p = exe;
        return p.substr(0, p.find_last_of("\\/") + 1);
    }
#endif
    return "";
}

#ifdef _WIN32
// ---- speed.log, never larger than 5 MB -------------------------------------------------------------
// (2026-12-19, issue #80: a Proton player's 0.18 stood still for 130 to 180 ms every 2 s and every 10 s, in the menus and the race.)
// Until then stderr went unbuffered through a pipe to a thread here: every line one write into the pipe on the thread that wrote it,
// and under Wine each such write took 7 to 10 ms, so the renderer's thread waited out the 18 lines of the two-second report (the
// stall catcher found it in the C library's write_text_ansi_nolock, the game's thread waiting for the renderer meanwhile). Now stderr
// is the file itself, fully buffered (256 KB): a line is a copy into that buffer, and a thread here writes it out ten times a second
// (a disk file's write, never a pipe's). A thread that fills the buffer between two of them writes it out itself, a quarter of a MB
// of a file. The first 2 MB stay as they came; past 5 MB the same thread puts the last 2 MB after the first 2, with a line between
// that says how much was left out (the stream held meanwhile, a few ms, only in a run that floods the log: a fault repeated every
// frame). So such a run still leaves the start, where the graphics card and the settings are named, and the end, where it went wrong.
namespace {

const long long kHead = 2ll << 20, kTail = 2ll << 20, kSlack = 1ll << 20;
const size_t kBuffer = 256u << 10;
HANDLE g_file = INVALID_HANDLE_VALUE;   // the file stderr writes to (the stream's own handle; only with the stream held)
std::string g_path;
long long g_left_out;                   // bytes left out between the first and the last 2 MB so far
long long g_note;                       // the length of the line that says so, in the file now

// (the stream held, written out) the last 2 MB after the first 2, once the file has grown past 5 MB; the tail from its first whole line
void keep_ends()
{
    LARGE_INTEGER size;
    if (!GetFileSizeEx(g_file, &size) || size.QuadPart < kHead + kTail + kSlack) return;
    HANDLE in = CreateFileA(g_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return;
    std::vector<char> tail((size_t)kTail);
    LARGE_INTEGER at;
    at.QuadPart = size.QuadPart - kTail;
    DWORD got = 0;
    const bool ok = SetFilePointerEx(in, at, nullptr, FILE_BEGIN) && ReadFile(in, tail.data(), (DWORD)kTail, &got, nullptr) && got == (DWORD)kTail;
    CloseHandle(in);
    if (!ok) return;
    size_t from = 0;
    while (from < tail.size() && tail[from] != '\n') from++;
    from = from < tail.size() ? from + 1 : 0;
    g_left_out += at.QuadPart + (long long)from - kHead - g_note;
    char note[160];
    const int len = snprintf(note, sizeof note, "\r\n[speed.log keeps its first and its last 2 MB: %lld bytes between them were left out]\r\n", g_left_out);
    at.QuadPart = kHead;
    DWORD done;
    if (!SetFilePointerEx(g_file, at, nullptr, FILE_BEGIN)) return;
    WriteFile(g_file, note, (DWORD)len, &done, nullptr);
    WriteFile(g_file, tail.data() + from, (DWORD)(tail.size() - from), &done, nullptr);
    SetEndOfFile(g_file);
    g_note = len;
    _fseeki64_nolock(stderr, 0, SEEK_END);  // (the stream's place: the file's new end)
}

void flush_thread()
{
    for (unsigned n = 1;; n++) {
        Sleep(100);
        _lock_file(stderr);
        if (g_file != INVALID_HANDLE_VALUE) {
            _fflush_nolock(stderr);
            if (n % 10 == 0) keep_ends();
        }
        _unlock_file(stderr);
    }
}

}   // namespace
#endif

#ifdef _WIN32
void host_log_flush();
// A fault nobody caught: what it was and where, as an offset into speed.exe (speed.map names the function), into the log before Windows
// closes the program. Without this such an end leaves nothing: the log just stops.
#ifdef HP2_PGO_GEN
extern "C" int __llvm_profile_write_file(void);
#endif

static LONG WINAPI crash_to_log(EXCEPTION_POINTERS *e)
{
    static LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    const uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr), at = (uintptr_t)r->ExceptionAddress;
    fprintf(stderr, "crash: exception %08lx at %p (speed.exe+%llx), thread %lu\n", r->ExceptionCode, r->ExceptionAddress,
            (unsigned long long)(at - base), GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        fprintf(stderr, "crash: %s address %p\n", r->ExceptionInformation[0] == 1 ? "writing" : r->ExceptionInformation[0] == 8 ? "running" : "reading",
                (void *)r->ExceptionInformation[1]);
    void *frames[24];
    const USHORT n = CaptureStackBackTrace(0, 24, frames, nullptr);
    fprintf(stderr, "crash: called from");
    for (USHORT i = 0; i < n; i++) fprintf(stderr, " +%llx", (unsigned long long)((uintptr_t)frames[i] - base));
    fprintf(stderr, "\n");
    host_log_flush();
    pc_heap_guard(0, "as the game crashed", false);
    host_log_flush();
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

void host_log_start(bool wanted)
{
#ifdef HP2_PGO_GEN
    // The build that counts what it runs (CMake's HP2_PGO=GEN): its counts are written when the program ends by itself, and a test run
    // is ended by the clock. HP2_PGO_SECONDS=<n>: written n seconds in (to LLVM_PROFILE_FILE), and the run ends there.
    if (const char *secs = getenv("HP2_PGO_SECONDS"))
        std::thread([n = atoi(secs)] {
            Sleep((DWORD)n * 1000);
            const int failed = __llvm_profile_write_file();
            fprintf(stderr, "pgo: the counts are written (%d)%c", failed, 10);
            fflush(stderr);
            Sleep(500);                     // the log's own thread takes the line
            TerminateProcess(GetCurrentProcess(), 0);
        }).detach();
#endif
#ifdef _WIN32
    // a GUI program has no standard handles unless whoever started it redirected them: then the log is theirs, as it comes
    // (and one that is a real file, pipe or console: a process started by another without handles of its own can be handed that one's
    // numbers, which are nothing here)
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE && GetFileType(err) != FILE_TYPE_UNKNOWN) return;
    g_windowed = true;
    if (!wanted) {                      // log=off in hp2.ini: nothing is written anywhere
        if (freopen("NUL", "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);
        return;
    }
    // the run before this one keeps its log, as speed_prev.log: what ended a game is asked about after it has been started again
    MoveFileExA((host_exe_dir() + "speed.log").c_str(), (host_exe_dir() + "speed_prev.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    SetUnhandledExceptionFilter(crash_to_log);
    if (getenv("HP2_CRASHTEST"))        // the record of a fault, tried: one made on purpose three seconds in
        std::thread([] { Sleep(3000); *(volatile int *)nullptr = 1; }).detach();
    g_path = host_exe_dir() + "speed.log";
    if (!freopen(g_path.c_str(), "w", stderr)) {   // (a GUI program's stderr has no descriptor until it is opened on something)
        if (freopen("NUL", "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);
        return;
    }
    setvbuf(stderr, nullptr, _IOFBF, kBuffer);
    g_file = (HANDLE)_get_osfhandle(_fileno(stderr));
    SetStdHandle(STD_ERROR_HANDLE, g_file);
    g_log_to_file = true;
    std::thread(flush_thread).detach();
#else
    (void)wanted;
#endif
}

void host_log_flush()
{
#ifdef _WIN32
    _lock_file(stderr);
    if (g_file != INVALID_HANDLE_VALUE) _fflush_nolock(stderr);
    _unlock_file(stderr);
#endif
}

void host_log_close()
{
#ifdef _WIN32
    _lock_file(stderr);
    const bool was = g_file != INVALID_HANDLE_VALUE;
    if (was) _fflush_nolock(stderr);
    g_file = INVALID_HANDLE_VALUE;
    _unlock_file(stderr);
    if (was && freopen("NUL", "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);     // what is written from now on goes nowhere
#endif
}

void host_fatal(const std::string &msg)
{
    fprintf(stderr, "%s\n", msg.c_str());
    fflush(stderr);
    host_log_flush();
#ifdef _WIN32
    if (g_windowed)
        MessageBoxA(nullptr, (msg + (g_log_to_file ? "\n\nDetails are in speed.log next to the game." : "\n\nThe logs are off (Options > Extras > Logs, or log=off in hp2.ini).")).c_str(),
                    "Need for Speed: Hot Pursuit 2", MB_OK | MB_ICONERROR | MB_TOPMOST);
#endif
}
