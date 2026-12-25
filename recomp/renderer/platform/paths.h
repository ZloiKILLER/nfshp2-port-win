// Where the program's files are.
#pragma once
#include <filesystem>

namespace platform {

std::filesystem::path program_folder();                 // the exe's; data/ and the settings file lie beside it

} // namespace platform
