// libsd (LIBSD.IRX) as the PS2's own sound driver calls it (libsd.h), its arguments in the IOP's registers.
// Transfers complete at once and raise the transfer interrupt handler.
#include "iop.h"
#include "libsd.h"
#include "spu2.h"

#include <cstdio>
#include <cstdlib>

#define A0 c.r[4]
#define A1 c.r[5]
#define A2 c.r[6]
#define A3 c.r[7]
#define V0 c.r[2]
#define ARG(n) ((n) < 4 ? c.r[4 + (n)] : iop_lw(c.r[29] + 4 * (n)))

static bool spulog()
{
    static const bool on = getenv("HP2_SPULOG") != nullptr;
    return on;
}
#define SLOG(...) (spulog() ? (void)fprintf(iop_log(), __VA_ARGS__) : (void)0)

static u32 g_trans_handler[2], g_trans_arg[2];

static void sceSdInit(IopRegs &c)
{
    sceSdInit((int)A0);
    V0 = 0;
}
static void sceSdSetParam(IopRegs &c) { sceSdSetParam((u16)A0, (u16)A1); }
static void sceSdGetParam(IopRegs &c) { V0 = sceSdGetParam((u16)A0); }
static void sceSdSetSwitch(IopRegs &c) { sceSdSetSwitch((u16)A0, A1); }
static void sceSdGetSwitch(IopRegs &c) { V0 = sceSdGetSwitch((u16)A0); }
static void sceSdSetAddr(IopRegs &c) { sceSdSetAddr((u16)A0, A1); }
static void sceSdGetAddr(IopRegs &c) { V0 = sceSdGetAddr((u16)A0); }
static void sceSdSetCoreAttr(IopRegs &c) { sceSdSetCoreAttr((u16)A0, A1); }
static void sceSdGetCoreAttr(IopRegs &c) { V0 = sceSdGetCoreAttr((u16)A0); }

// sceSdBatch {u16 func, u16 entry, u32 value}; (batch, returns, count)
static void sceSdProcBatch(IopRegs &c)
{
    u32 n = A2;
    for (u32 i = 0; i < n; i++) {
        u32 b = A0 + 8 * i, func = iop_lh(b), entry = iop_lh(b + 2), value = iop_lw(b + 4), ret = 0;
        switch (func) {
        case 1: sceSdSetParam((u16)entry, (u16)value); break;
        case 2: sceSdSetSwitch((u16)entry, value); break;
        case 3: sceSdSetAddr((u16)entry, value); break;
        case 0x11: ret = sceSdGetParam((u16)entry); break;
        case 0x12: ret = sceSdGetSwitch((u16)entry); break;
        case 0x13: ret = sceSdGetAddr((u16)entry); break;
        default: SLOG("libsd: batch func %u ignored\n", func);
        }
        if (A1) iop_sw(A1 + 4 * i, ret);
    }
    V0 = n;
}

// (channel, mode, iop address, spu address, size)
static void sceSdVoiceTrans(IopRegs &c)
{
    u32 ch = A0 & 1, mode = A1, iop = A2, spu = A3, size = ARG(4);
    SLOG("libsd: VoiceTrans ch %u mode %u iop %06x spu %06x size %u\n", ch, mode, iop, spu, size);
    u8 *p = iop_host(iop);
    if (p && (iop & 0x1FFFFFFF) + size <= IOP_RAM_SIZE) {
        if ((mode & 3) == 0) spu2_write(spu, p, size);
        else if ((mode & 3) == 1) spu2_read(spu, p, size);
    }
    iop_raise(g_trans_handler[ch], ch, g_trans_arg[ch]);
    V0 = size;
}
static void sceSdVoiceTransStatus(IopRegs &c) { V0 = 1; }

static void sceSdBlockTrans(IopRegs &c)
{
    static int n;
    if (n++ < 10) fprintf(iop_log(), "libsd: BlockTrans ch %u mode %x addr %06x size %u (not emulated)\n",
                          A0, A1, A2, A3);
    V0 = 0;
}
static void sceSdBlockTransStatus(IopRegs &c) { V0 = 0; }
// sceSdSetEffectAttr(core, attr): sceSdEffectAttr {int core; int mode; short depth_L, depth_R; int delay; int feedback}; mode | 0x100
// clears the work area. Mode 0..9: off, room, studio 1-3, hall, space, echo, delay, pipe.
static void sceSdSetEffectAttr(IopRegs &c)
{
    const u32 attr = A0 > 1 ? A0 : A1;                  // (core, attr) as libsd has it; an attr alone takes its core from it
    const int core = (int)((A0 > 1 ? iop_lw(attr) : A0) & 1);
    const u32 mode = iop_lw(attr + 4);
    const s16 dl = (s16)iop_lh(attr + 8), dr = (s16)iop_lh(attr + 10);
    const int delay = (int)iop_lw(attr + 12), feedback = (int)iop_lw(attr + 16);
    V0 = (u32)sceSdSetEffectAttr(core, mode, dl, dr, delay, feedback);
}
// (core, channel, mode)
static void sceSdClearEffectWorkArea(IopRegs &c)
{
    sceSdClearEffectWorkArea((int)(A0 & 1));
    V0 = 0;
}
static void sceSdSetTransIntrHandler(IopRegs &c)
{
    u32 ch = A0 & 1;
    V0 = g_trans_handler[ch];
    g_trans_handler[ch] = A1;
    g_trans_arg[ch] = A2;
}

void iop_libsd_register()
{
    iop_add_hle("sceSdInit", sceSdInit);
    iop_add_hle("sceSdSetParam", sceSdSetParam);
    iop_add_hle("sceSdGetParam", sceSdGetParam);
    iop_add_hle("sceSdSetSwitch", sceSdSetSwitch);
    iop_add_hle("sceSdGetSwitch", sceSdGetSwitch);
    iop_add_hle("sceSdSetAddr", sceSdSetAddr);
    iop_add_hle("sceSdGetAddr", sceSdGetAddr);
    iop_add_hle("sceSdSetCoreAttr", sceSdSetCoreAttr);
    iop_add_hle("sceSdGetCoreAttr", sceSdGetCoreAttr);
    iop_add_hle("sceSdProcBatch", sceSdProcBatch);
    iop_add_hle("sceSdVoiceTrans", sceSdVoiceTrans);
    iop_add_hle("sceSdVoiceTransStatus", sceSdVoiceTransStatus);
    iop_add_hle("sceSdBlockTrans", sceSdBlockTrans);
    iop_add_hle("sceSdBlockTransStatus", sceSdBlockTransStatus);
    iop_add_hle("sceSdSetEffectAttr", sceSdSetEffectAttr);
    iop_add_hle("sceSdClearEffectWorkArea", sceSdClearEffectWorkArea);
    iop_add_hle("sceSdSetTransIntrHandler", sceSdSetTransIntrHandler);
}
