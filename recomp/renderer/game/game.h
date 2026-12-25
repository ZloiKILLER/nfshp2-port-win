// What this folder's files share: the game's memory, its calls, the port's settings, the log.
#pragma once
#include <cstdio>
#include <cstring>

#include "ps2.h"

#include "hw.h"
#include "pcconfig.h"
#include "pcmenu.h"
#include "phase.h"

#include "core/math.h"
#include "game/addresses.h"

extern FILE *g_hle_log;                 // speed.log

namespace game {

using Hooked = void (*)(Ctx &);         // the game's own function behind a hook

inline float read_float(u32 address)
{
    float v;
    memcpy(&v, host(address), 4);
    return v;
}
inline void write_float(u32 address, float v) { memcpy(host(address), &v, 4); }
inline void read_floats(u32 address, float *out, int count) { memcpy(out, host(address), static_cast<size_t>(count) * 4); }

inline core::Vec3 read_vec3(u32 address)
{
    core::Vec3 v;
    memcpy(&v, host(address), 12);
    return v;
}
inline core::Affine read_matrix(u32 address)            // a bMatrix4: its rows are where the axes go and the place
{
    return {read_vec3(address), read_vec3(address + 16), read_vec3(address + 32), read_vec3(address + 48)};
}

// A call of a function of the game's with everything put back afterwards but memory.
struct Words {
    u32 a0 = 0, a1 = 0, a2 = 0, a3 = 0, t0 = 0;
};
u32 call(u32 function, Words words = {});
u32 call_floats(u32 function, u32 a0, float f12, float f13 = 0, float f14 = 0);

} // namespace game
