// If the program stops by a fault, a note is left beside it: what happened, where, and by which calls it got there.
#pragma once
#include <filesystem>
#include <string>

namespace platform {

struct CrashNoteSetup {
    std::filesystem::path note;         // the text; a memory picture for a debugger goes beside it, as .dmp
    std::string program;                // name and version, for the note's first line
};
// From now on, for faults on any thread, failed core::require and what nobody caught.
void write_crash_notes(const CrashNoteSetup &setup);

// Whether the player is also told in a message box. Off until asked for: programs without a window stay silent.
void tell_player_of_crash(bool on);

} // namespace platform
