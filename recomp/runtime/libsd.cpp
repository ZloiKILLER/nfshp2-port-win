// libsd (libsd.h) on the software SPU2.
#include "libsd.h"
#include "iop.h"
#include "spu2.h"

#include <cstdio>
#include <cstdlib>

static bool spulog()
{
    static const bool on = getenv("HP2_SPULOG") != nullptr;
    return on;
}
#define SLOG(...) (spulog() ? (void)fprintf(iop_log(), __VA_ARGS__) : (void)0)

void sceSdInit(int flag)
{
    SLOG("libsd: sceSdInit(%d)\n", flag);
    spu2_reset();
}

// libsd-common.h: SD_PARAM_MMIX 0x08 (no 0x80), then with 0x80: MVOL 0x09-0x0A, EVOL 0x0B-0x0C, AVOL 0x0D-0x0E, BVOL 0x0F-0x10, MVOLX 0x11-0x12
void sceSdSetParam(u16 entry, u16 value)
{
    SLOG("libsd: SetParam %04x = %04x\n", entry, value);
    int core = entry & 1, reg = (entry >> 8) & 0xFF;
    switch (reg) {
    case 0x08: spu2_set_core_param(core, SPU2_MMIX, value); return;
    case 0x09: spu2_set_master(core, SPU2_MVOLL, value); return;
    case 0x0A: spu2_set_master(core, SPU2_MVOLR, value); return;
    case 0x0B: spu2_set_core_param(core, SPU2_EVOLL, value); return;
    case 0x0C: spu2_set_core_param(core, SPU2_EVOLR, value); return;
    case 0x0D: spu2_set_core_param(core, SPU2_AVOLL, value); return;
    case 0x0E: spu2_set_core_param(core, SPU2_AVOLR, value); return;
    case 0x0F: spu2_set_core_param(core, SPU2_BVOLL, value); return;
    case 0x10: spu2_set_core_param(core, SPU2_BVOLR, value); return;
    }
    if (entry & 0x80) {
        SLOG("libsd: core param %04x = %04x ignored\n", entry, value);
        return;
    }
    if (reg < 8) spu2_set_voice(core, (entry >> 1) & 31, reg, value);
}

u16 sceSdGetParam(u16 entry)
{
    int core = entry & 1, reg = (entry >> 8) & 0xFF;
    switch (reg) {
    case 0x08: return spu2_core_param(core, SPU2_MMIX);
    case 0x0B: return spu2_core_param(core, SPU2_EVOLL);
    case 0x0C: return spu2_core_param(core, SPU2_EVOLR);
    case 0x0D: return spu2_core_param(core, SPU2_AVOLL);
    case 0x0E: return spu2_core_param(core, SPU2_AVOLR);
    case 0x0F: return spu2_core_param(core, SPU2_BVOLL);
    case 0x10: return spu2_core_param(core, SPU2_BVOLR);
    case 0x11: return spu2_master(core, SPU2_MVOLL);
    case 0x12: return spu2_master(core, SPU2_MVOLR);
    }
    if (entry & 0x80) return 0;
    return reg < 8 ? spu2_voice(core, (entry >> 1) & 31, reg) : 0;
}

void sceSdSetSwitch(u16 entry, u32 value)
{
    SLOG("libsd: SetSwitch %04x = %06x\n", entry, value);
    int core = entry & 1;
    switch ((entry >> 8) & 0xFF) {
    case 0x13: spu2_set_mix(core, SPU2_PMON, value); break;
    case 0x14: spu2_set_mix(core, SPU2_NON, value); break;
    case 0x15: spu2_key_on(core, value); break;
    case 0x16: spu2_key_off(core, value); break;
    case 0x17: spu2_clear_endx(core); break;
    case 0x18: spu2_set_mix(core, SPU2_VMIXL, value); break;
    case 0x19: spu2_set_mix(core, SPU2_VMIXEL, value); break;
    case 0x1A: spu2_set_mix(core, SPU2_VMIXR, value); break;
    case 0x1B: spu2_set_mix(core, SPU2_VMIXER, value); break;
    default: SLOG("libsd: switch %04x = %06x ignored\n", entry, value);
    }
}

u32 sceSdGetSwitch(u16 entry)
{
    int core = entry & 1;
    switch ((entry >> 8) & 0xFF) {
    case 0x13: return spu2_mix(core, SPU2_PMON);
    case 0x14: return spu2_mix(core, SPU2_NON);
    case 0x17: return spu2_endx(core);
    case 0x18: return spu2_mix(core, SPU2_VMIXL);
    case 0x19: return spu2_mix(core, SPU2_VMIXEL);
    case 0x1A: return spu2_mix(core, SPU2_VMIXR);
    case 0x1B: return spu2_mix(core, SPU2_VMIXER);
    }
    return 0;
}

// ESA 0x1C, EEA 0x1D (libsd keeps its high bits: the end is value | 0x1FFFF), TSA 0x1E, IRQA 0x1F, voices 0x20-0x22
static u32 g_esa[2] = {0x1DFFF0, 0x1FFFF0};
void sceSdSetAddr(u16 entry, u32 value)
{
    SLOG("libsd: SetAddr %04x = %06x\n", entry, value);
    int core = entry & 1, reg = (entry >> 8) & 0xFF;
    if (reg >= 0x20 && reg <= 0x22) spu2_set_voice_addr(core, (entry >> 1) & 31, reg - 0x20, value);
    else if (reg == 0x1C) {
        g_esa[core] = value;
        spu2_set_effect_area(core, value, spu2_effect_end(core));
    } else if (reg == 0x1D) spu2_set_effect_area(core, g_esa[core], (value & ~0x1FFFFu) | 0x1FFFF);
    else SLOG("libsd: addr %04x = %06x ignored\n", entry, value);
}

u32 sceSdGetAddr(u16 entry)
{
    int core = entry & 1, reg = (entry >> 8) & 0xFF;
    if (reg >= 0x20 && reg <= 0x22) return spu2_voice_addr(core, (entry >> 1) & 31, reg - 0x20);
    if (reg == 0x1C) return g_esa[core];
    if (reg == 0x1D) return spu2_effect_end(core);
    return 0;
}

static u32 g_core_attr[2][8];
void sceSdSetCoreAttr(u16 entry, u32 value)
{
    const u32 core = entry & 1, attr = entry & 0xE;
    SLOG("libsd: SetCoreAttr %04x = %u\n", entry, value);
    g_core_attr[core][attr >> 1] = value;
    if (attr == SD_C_EFFECT_ENABLE) spu2_set_effect_enable((int)core, value != 0);
    else if (attr == SD_C_NOISE_CLK) spu2_set_noise_clock((int)core, value);
}

u32 sceSdGetCoreAttr(u16 entry) { return g_core_attr[entry & 1][(entry & 0xE) >> 1]; }

int sceSdSetEffectAttr(int core, u32 mode, s16 depth_l, s16 depth_r, int delay, int feedback)
{
    fprintf(iop_log(), "libsd: SetEffectAttr core %d mode %u depth %d %d delay %d feedback %d\n", core, mode, depth_l, depth_r, delay, feedback);
    if ((mode & 0xFF) > 9) return -1;
    spu2_set_effect(core, (int)(mode & 0xFF), depth_l, depth_r, delay, feedback, (mode & 0x100) != 0);
    return 0;
}

void sceSdClearEffectWorkArea(int core) { spu2_clear_effect(core & 1); }
