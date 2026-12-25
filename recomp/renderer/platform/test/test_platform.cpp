#include <cstdint>
#include <filesystem>
#include <memory>

#include "core/files.h"
#include "core/testing.h"
#include "platform/clock.h"
#include "platform/paths.h"
#include "platform/settings_file.h"
#include "platform/test/parts.h"
#ifdef _WIN32
#include "platform/check_build/take_low_memory.h"
#endif

int main(int argc, char **argv)
{
#ifdef _WIN32
    if (argc == 3 && std::string_view(argv[1]) == "--crash") return crash_as_asked(argv[2]);
#else
    static_cast<void>(argc), static_cast<void>(argv);
#endif
    const std::filesystem::path file = std::filesystem::path(TEST_OUTPUT) / "settings.ini";
    std::filesystem::remove(file);
    {
        const std::string_view text = "; a word before\r\n[Video]\r\nVSync = Off\r\nScale=1.5\r\n\r\n[Sound]\r\nmusic = 70\r\n";
        core::write_file(file, std::as_bytes(std::span(text)));
        platform::SettingsFile settings(file);
        CHECK(!settings.flag("video", "vsync", true) && settings.number("Video", "Scale", 1) == 1.5 && settings.whole("Sound", "Music", 100) == 70);
        CHECK(!settings.changed());
        CHECK(settings.text("Video", "Card", "best") == "best" && settings.flag("Pad", "Rumble", true));
        settings.set("Sound", "Music", 80);
        CHECK(settings.changed() && settings.save());
    }
    const auto bytes = core::read_file(file);
    CHECK(bytes.ok());
    const std::string_view expected = "; a word before\r\n[Video]\r\nVSync = Off\r\nScale = 1.5\r\nCard = best\r\n\r\n[Sound]\r\nmusic = 80\r\n\r\n[Pad]\r\nRumble = On\r\n";
    CHECK(bytes->size() == expected.size() && std::memcmp(bytes->data(), expected.data(), expected.size()) == 0);

    const double before = platform::now_seconds();
    platform::sleep_until(before + 0.02);
    const double passed = platform::now_seconds() - before;
    CHECK(passed >= 0.02 && passed < 0.1);
    CHECK(std::filesystem::exists(platform::program_folder()));
    test_pads();
    test_keys();

#ifdef _WIN32
    const platform::LowMemory &low = platform::low_memory();
    std::printf("below 4 GB: %.1f MB taken, %.1f MB were in use before\n", static_cast<double>(low.taken) / 1048576.0, static_cast<double>(low.in_use_before) / 1048576.0);
    CHECK(low.nothing_left);
    const auto something = std::make_unique<int>(1);
    CHECK(reinterpret_cast<std::uintptr_t>(something.get()) >> 32 != 0);
    test_window();
    test_crash_notes(argv[0]);
#endif
    return core::testing::failures("platform");
}
