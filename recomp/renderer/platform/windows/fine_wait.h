// Sleep() wakes at the system's ticks, up to 15 ms late. This one wakes within about half a millisecond, without making the whole system
// tick faster.
#pragma once

namespace platform {

void fine_wait(double seconds);

} // namespace platform
