#include <filesystem>
#include <format>
#include <string>
#include <string_view>

#include "core/files.h"
#include "core/require.h"
#include "core/testing.h"
#include "platform/crash_note.h"
#include "platform/test/parts.h"
#include "platform/windows/system.h"
#include "platform/windows/text.h"

namespace {

std::filesystem::path note_of(std::string_view how) { return std::filesystem::path(TEST_OUTPUT) / std::format("crash_{}.txt", how); }

[[gnu::noinline]] int use_up_the_stack(int depth)
{
    volatile char room[4096];
    room[0] = static_cast<char>(depth);
    return depth < 0 ? 0 : use_up_the_stack(depth + 1) + room[0];
}

} // namespace

int crash_as_asked(const char *how)
{
    platform::write_crash_notes({note_of(how), "test_platform 1"});
    const std::string_view what = how;
    if (what == "stack") return use_up_the_stack(1);
    if (what == "require") core::require(false, "as asked");
    int *volatile nowhere = nullptr;
    *nowhere = 1;
    return 0;
}

void test_crash_notes(const char *program)
{
    for (std::string_view how : {"memory", "stack", "require"}) {
        std::filesystem::path picture = note_of(how);
        picture.replace_extension(".dmp");
        std::filesystem::remove(note_of(how));
        std::filesystem::remove(picture);
        std::wstring line = platform::wide(std::format("\"{}\" --crash {}", program, how));
        STARTUPINFOW start{};
        start.cb = sizeof start;
        PROCESS_INFORMATION child{};
        CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child));
        CHECK(WaitForSingleObject(child.hProcess, 20000) == WAIT_OBJECT_0);
        DWORD code = 0;
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        CHECK(code != 0);
        const auto bytes = core::read_file(note_of(how));
        CHECK(bytes.ok() && std::filesystem::exists(picture));
        if (!bytes.ok()) continue;
        const std::string text(reinterpret_cast<const char *>(bytes->data()), bytes->size());
        CHECK(text.starts_with("test_platform 1\r\n"));
        CHECK(text.find("crash_as_asked") != std::string::npos || text.find("use_up_the_stack") != std::string::npos);
        std::printf("%.*s\n", 700, text.c_str());
    }
}
