// Time. Seconds since the program started, never going back; the system's counter behind it.
#pragma once

namespace platform {

double now_seconds();
// Sleeps until that moment, to well under a millisecond: for a limit on pictures a second.
void sleep_until(double seconds);

} // namespace platform
