#include "app/program_files.h"

#include "platform/paths.h"

namespace app {

std::filesystem::path program_file(std::string_view name) { return platform::program_folder() / name; }

core::FileTree game_data(platform::SettingsFile &settings) { return core::FileTree(platform::program_folder() / settings.text("Files", "data", "data")); }

} // namespace app
