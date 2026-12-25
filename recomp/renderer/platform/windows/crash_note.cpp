#include "platform/crash_note.h"

#include <array>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <format>
#include <iterator>
#include <string>

#include "core/files.h"
#include "platform/windows/system.h"
#include "platform/windows/text.h"

#include <dbghelp.h>

#pragma comment(lib, "dbghelp")

namespace platform {
namespace {

// The note is written by a thread that waits for nothing else: the one that failed may have no stack left to do it on.
struct Writer {
    CrashNoteSetup setup;
    std::atomic<bool> tells = false;
    HANDLE wake = nullptr, done = nullptr;
    EXCEPTION_POINTERS *fault = nullptr;
    HANDLE thread = nullptr;                            // the one that failed
    DWORD thread_id = 0;
};
Writer *g_writer = nullptr;

const char *name_of(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "memory that is not the program's";
    case EXCEPTION_STACK_OVERFLOW: return "the stack is used up";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "an instruction the processor does not know";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "a division by zero";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "a misaligned address";
    case EXCEPTION_IN_PAGE_ERROR: return "a page that cannot be read (a disk or network fault)";
    case STATUS_FATAL_APP_EXIT: return "the program gave up: the reason is the last line of its log";
    default: return "a fault";
    }
}

std::string place_of(HANDLE process, DWORD64 address)
{
    std::string text;
    IMAGEHLP_MODULEW64 module{};
    module.SizeOfStruct = sizeof module;
    if (SymGetModuleInfoW64(process, address, &module)) text = std::format("{}+0x{:x}", narrow(module.ModuleName), address - module.BaseOfImage);
    else text = std::format("0x{:x}", address);

    struct {
        SYMBOL_INFOW info;
        std::array<wchar_t, 512> more;
    } symbol{};
    symbol.info.SizeOfStruct = sizeof symbol.info;
    symbol.info.MaxNameLen = static_cast<ULONG>(symbol.more.size());
    DWORD64 into = 0;
    if (SymFromAddrW(process, address, &into, &symbol.info)) text += std::format("  {}+0x{:x}", narrow(symbol.info.Name), into);
    IMAGEHLP_LINEW64 line{};
    line.SizeOfStruct = sizeof line;
    DWORD column = 0;
    if (SymGetLineFromAddrW64(process, address, &column, &line)) text += std::format("  {}:{}", narrow(line.FileName), line.LineNumber);
    return text;
}

std::string calls_of(HANDLE process, HANDLE thread, CONTEXT context)
{
    std::string text;
    STACKFRAME64 frame{};
    frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
#if defined(_M_ARM64)
    const DWORD machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = context.Pc;
    frame.AddrFrame.Offset = context.Fp;
    frame.AddrStack.Offset = context.Sp;
#else
    const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = context.Rip;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrStack.Offset = context.Rsp;
#endif
    for (int i = 0; i < 64; ++i) {
        if (!StackWalk64(machine, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || frame.AddrPC.Offset == 0) break;
        text += "  " + place_of(process, frame.AddrPC.Offset) + "\r\n";
    }
    return text;
}

void write_picture(const std::filesystem::path &file, HANDLE process, const Writer &w)
{
    const HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION about{w.thread_id, w.fault, FALSE};
    MiniDumpWriteDump(process, GetCurrentProcessId(), out, MiniDumpWithThreadInfo, &about, nullptr, nullptr);
    CloseHandle(out);
}

void write_note(const Writer &w)
{
    const HANDLE process = GetCurrentProcess();
    std::filesystem::path picture = w.setup.note;
    write_picture(picture.replace_extension(".dmp"), process, w);

    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
    SymInitializeW(process, nullptr, TRUE);
    const EXCEPTION_RECORD &fault = *w.fault->ExceptionRecord;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::string text = std::format("{}\r\n{:04}-{:02}-{:02} {:02}:{:02}:{:02}\r\n", w.setup.program, now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    text += std::format("{} (0x{:08x})\r\n", name_of(fault.ExceptionCode), fault.ExceptionCode);
    if (fault.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && fault.NumberParameters >= 2)
        text += std::format("{} 0x{:x}\r\n", fault.ExceptionInformation[0] == 1 ? "writing to" : fault.ExceptionInformation[0] == 8 ? "running" : "reading", fault.ExceptionInformation[1]);
    text += std::format("thread {}\r\n", w.thread_id);
    text += calls_of(process, w.thread, *w.fault->ContextRecord);
    core::write_file(w.setup.note, std::as_bytes(std::span(text)));
}

DWORD WINAPI wait_for_fault(void *)
{
    Writer &w = *g_writer;
    WaitForSingleObject(w.wake, INFINITE);
    write_note(w);
    if (w.tells) {
        const std::wstring text = L"The program has stopped. What happened is written in " + w.setup.note.wstring();
        MessageBoxW(nullptr, text.c_str(), wide(w.setup.program).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    SetEvent(w.done);
    return 0;
}

LONG WINAPI on_fault(EXCEPTION_POINTERS *fault)
{
    static std::atomic_flag taken = ATOMIC_FLAG_INIT;
    if (taken.test_and_set()) {                         // another thread failed first: its note is the one that counts
        Sleep(INFINITE);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    Writer &w = *g_writer;
    w.fault = fault;
    w.thread_id = GetCurrentThreadId();
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &w.thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    SetEvent(w.wake);
    WaitForSingleObject(w.done, INFINITE);
    return EXCEPTION_EXECUTE_HANDLER;                   // the program ends, with the fault as its exit code
}

// core::fail, an exception nobody caught, a call of a function that is not there: they all come here through abort().
void on_abort(int)
{
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = STATUS_FATAL_APP_EXIT;
    EXCEPTION_POINTERS fault{&record, &context};
    on_fault(&fault);
    TerminateProcess(GetCurrentProcess(), 3);
}

} // namespace

void write_crash_notes(const CrashNoteSetup &setup)
{
    if (g_writer) return;
    g_writer = new Writer;                              // for the program's whole life: a fault may come after main
    g_writer->setup = setup;
    g_writer->wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_writer->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (const HANDLE thread = CreateThread(nullptr, 0, wait_for_fault, nullptr, 0, nullptr)) CloseHandle(thread);
    ULONG room = 32 * 1024;
    SetThreadStackGuarantee(&room);                     // for on_fault itself when the stack is used up
    SetUnhandledExceptionFilter(on_fault);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, on_abort);
}

void tell_player_of_crash(bool on)
{
    if (g_writer) g_writer->tells = on;
}

} // namespace platform
