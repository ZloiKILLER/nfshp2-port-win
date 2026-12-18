// What the shared input code (window.cpp, pcactions.cpp, pcconfig.cpp, pcplatform.cpp) takes of <windows.h>, for the builds that have no
// Windows (Android, work/android/2026-12-16-android-part1-plan.md): the virtual-key numbers, Windows' own values, by which the keys are
// bound in hp2.ini and read everywhere, and the few calls those files make. On Windows this file is <windows.h> itself, so the Windows
// build is as it was. The calls' bodies on Android are window_android.inc's (the keys' state as SDL's events left it).
#pragma once
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define FILE_THERE(path) (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
#else
#include <sys/stat.h>
inline bool FILE_THERE(const char *path) { struct stat st; return stat(path, &st) == 0; }
#include <chrono>
#include <cstdint>
#include <ctime>
#include <thread>
#include <unistd.h>

typedef void *HWND;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef unsigned long long ULONGLONG;
typedef int BOOL;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define WM_APP 0x8000
#define MAX_PATH 260

enum {
    VK_LBUTTON = 0x01, VK_RBUTTON = 0x02, VK_CANCEL = 0x03, VK_MBUTTON = 0x04, VK_XBUTTON1 = 0x05, VK_XBUTTON2 = 0x06,
    VK_BACK = 0x08, VK_TAB = 0x09, VK_CLEAR = 0x0C, VK_RETURN = 0x0D,
    VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12, VK_PAUSE = 0x13, VK_CAPITAL = 0x14, VK_ESCAPE = 0x1B,
    VK_SPACE = 0x20, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23, VK_HOME = 0x24,
    VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28,
    VK_SELECT = 0x29, VK_PRINT = 0x2A, VK_SNAPSHOT = 0x2C, VK_INSERT = 0x2D, VK_DELETE = 0x2E, VK_HELP = 0x2F,
    VK_LWIN = 0x5B, VK_RWIN = 0x5C, VK_APPS = 0x5D,
    VK_NUMPAD0 = 0x60, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4, VK_NUMPAD5, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9,
    VK_MULTIPLY = 0x6A, VK_ADD = 0x6B, VK_SEPARATOR = 0x6C, VK_SUBTRACT = 0x6D, VK_DECIMAL = 0x6E, VK_DIVIDE = 0x6F,
    VK_F1 = 0x70, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12,
    VK_F13, VK_F14, VK_F15, VK_F16, VK_F17, VK_F18, VK_F19, VK_F20, VK_F21, VK_F22, VK_F23, VK_F24,
    VK_NUMLOCK = 0x90, VK_SCROLL = 0x91,
    VK_LSHIFT = 0xA0, VK_RSHIFT = 0xA1, VK_LCONTROL = 0xA2, VK_RCONTROL = 0xA3, VK_LMENU = 0xA4, VK_RMENU = 0xA5,
    VK_BROWSER_BACK = 0xA6,
    VK_OEM_1 = 0xBA, VK_OEM_PLUS = 0xBB, VK_OEM_COMMA = 0xBC, VK_OEM_MINUS = 0xBD, VK_OEM_PERIOD = 0xBE, VK_OEM_2 = 0xBF,
    VK_OEM_3 = 0xC0, VK_OEM_4 = 0xDB, VK_OEM_5 = 0xDC, VK_OEM_6 = 0xDD, VK_OEM_7 = 0xDE, VK_OEM_102 = 0xE2,
};

// milliseconds since some moment, as Windows' tick counts
inline ULONGLONG GetTickCount64()
{
    return (ULONGLONG)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline DWORD GetTickCount() { return (DWORD)GetTickCount64(); }
inline void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

typedef struct { long left, top, right, bottom; } RECT;
typedef unsigned long long ULONG64;
typedef void *HANDLE;
inline HANDLE GetCurrentThread() { return nullptr; }
inline HANDLE GetCurrentProcess() { return nullptr; }
// the calling thread's CPU time in nanoseconds, for the diagnostics that count Windows' cycles of it
inline BOOL QueryThreadCycleTime(HANDLE, ULONG64 *n)
{
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    *n = (ULONG64)t.tv_sec * 1000000000ull + (ULONG64)t.tv_nsec;
    return TRUE;
}
inline BOOL TerminateProcess(HANDLE, UINT code) { _exit((int)code); }

// the keyboard and the mouse buttons as SDL's events left them (window_android.inc): bit 15 down now, bit 0 toggled (Caps Lock)
short GetAsyncKeyState(int vk);
short GetKeyState(int vk);
#endif
