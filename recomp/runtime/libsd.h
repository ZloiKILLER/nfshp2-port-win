// Sony's library for the PS2's sound chip (libsd, LIBSD.IRX) as plain functions, on the software SPU2 (spu2.h). The game's sound driver
// speaks to the chip through it: the port's own driver (sound_driver.cpp) and the PS2's (iop_libsd.cpp) alike, so both say the same thing
// to the chip.
//
// A register is one number ("entry"): bit 0 the core, bits 1-5 the voice, bits 8-15 the register; a core's registers have bit 7 set,
// addresses bit 6.
//
// HP2_SPULOG=1: every call goes to the sound driver's log.
#pragma once
#include "ps2.h"

#define SD_VOICE(core, voice) ((core) | ((voice) << 1))
enum {
    // the core's attributes (sceSdSetCoreAttr)
    SD_C_EFFECT_ENABLE = 1 << 1,
    SD_C_NOISE_CLK = 4 << 1,
    SD_C_SPDIF_MODE = 5 << 1,
    // a voice's parameters
    SD_VP_VOLL = 0x0000,
    SD_VP_VOLR = 0x0100,
    SD_VP_PITCH = 0x0200,
    SD_VP_ADSR1 = 0x0300,
    SD_VP_ADSR2 = 0x0400,
    SD_VP_ENVX = 0x0500,
    SD_VP_VOLXL = 0x0600,
    SD_VP_VOLXR = 0x0700,
    // a core's
    SD_P_MVOLL = 0x0980,
    SD_P_MVOLR = 0x0A80,
    SD_P_EVOLL = 0x0B80,
    SD_P_EVOLR = 0x0C80,
    // switches: a bit for each of the core's 24 voices
    SD_S_KON = 0x1500,
    SD_S_KOFF = 0x1600,
    SD_S_ENDX = 0x1700,
    SD_S_VMIXEL = 0x1900,
    SD_S_VMIXER = 0x1B00,
    // addresses in the chip's memory
    SD_A_EEA = 0x1D00,
    SD_VA_SSA = 0x2040,
    SD_VA_LSAX = 0x2140,
    SD_VA_NAX = 0x2240,
};

void sceSdInit(int flag);
void sceSdSetParam(u16 entry, u16 value);
u16 sceSdGetParam(u16 entry);
void sceSdSetSwitch(u16 entry, u32 value);
u32 sceSdGetSwitch(u16 entry);
void sceSdSetAddr(u16 entry, u32 value);
u32 sceSdGetAddr(u16 entry);
void sceSdSetCoreAttr(u16 entry, u32 value);
u32 sceSdGetCoreAttr(u16 entry);
// mode 0..9: off, room, studio 1-3, hall, space, echo, delay, pipe; | 0x100 clears the effect's memory. -1: no such mode
int sceSdSetEffectAttr(int core, u32 mode, s16 depth_l, s16 depth_r, int delay, int feedback);
void sceSdClearEffectWorkArea(int core);
