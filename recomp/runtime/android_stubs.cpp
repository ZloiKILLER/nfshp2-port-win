// What Android has none of (work/android/2026-12-16-android-part1-plan.md, Task 2), answered "none": the setup window (the launcher finds
// the game's data, part 2), the steering wheel (the user: not on Android). Each as the Windows build answers with nothing connected.
#include "setup.h"
#include "pcwheel.h"
#include "ps2.h"

#include <string>

SetupResult setup_start() { return SETUP_PLAY; }

void pc_wheel_start() {}
void pc_wheel_devices_changed() {}
int pc_wheel_range_set() { return 0; }
int pc_wheel_range_known() { return 0; }
void pc_wheel_quit() {}
void pc_wheel_lock_changed() {}
bool pc_wheel_input(int, PcWheelInput &) { return false; }
void pc_wheel_forces(int, const PcWheelForces &) {}
const char *pc_wheel_name(int) { return ""; }
std::string pc_wheel_value(int) { return ""; }
std::string pc_wheel_step(const std::string &from, int) { return from; }
void pc_wheel_set(int, const std::string &) {}
int pc_wheel_of(int) { return -1; }
bool pc_wheel_any() { return false; }
int pc_wheel_owner(int) { return 0; }

// the game's own wheel code, as it runs with no wheel (pcwheel.cpp's hooks with none connected)
void HOOK_UpdateLogitechWheels__Fv(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
void HOOK_DrawSteeringWheel__25JoystickCalibrationScreenb(Ctx &c, void (*orig)(Ctx &)) { orig(c); }
