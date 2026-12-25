// The files that lie beside the program.
#pragma once
#include <filesystem>
#include <string_view>

#include "core/files.h"
#include "platform/settings_file.h"

namespace app {

std::filesystem::path program_file(std::string_view name);
// data/ beside the program, unless speed2.ini names another folder.
core::FileTree game_data(platform::SettingsFile &settings);

} // namespace app
