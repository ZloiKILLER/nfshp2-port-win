// The game's own drawing for the PS2: answered shortly, or with nothing. And what the Windows side asks of the picture.
#include <cmath>

#include "game/objects.h"
#include "game/wide.h"

using namespace game;

// ---- the players' cameras ----

// On a wide picture the game's views see more at the sides: it leaves out by them the cars that are out of sight. The mirror reaches as far
// as the draw distance says.
void HOOK_CreateViewMatricies__FP5eViewP8bMatrix4T1T1T1T1T1fff(Ctx &c, void (*orig)(Ctx &))
{
    const u32 view = c.r[4].w[0], target = view ? LW(view + 48) : 0;
    if (g_cfg.draw_distance != 100 && view && LW(view) == 3 && c.f[13].f == 0 && LW(view + 56)) {
        const float far_z = read_float(LW(view + 56) + 128) * static_cast<float>(g_cfg.draw_distance) / 100;
        if (far_z > 0 && far_z < 10000) c.f[13].f = far_z;
    }
    const float f = native_narrow();
    if (f >= 1 || !target || LW(target) > 2 || !wide_now()) {
        orig(c);
        return;
    }
    const u32 width = LW(target + 0x1c);
    const float aspect = read_float(target + 0x58);
    SW(target + 0x1c, static_cast<u32>(static_cast<float>(width) / f + 0.5f));
    write_float(target + 0x58, aspect * f);
    orig(c);
    SW(target + 0x1c, width);
    write_float(target + 0x58, aspect);
}

// ---- smoke: the game's own steps, in today's faster code ----

void native_hot_TriggerEmitter(Ctx &c, void (*orig)(Ctx &));            // recomp/runtime/native_phys.cpp
void HOOK_TriggerEmitter__16AcidEffectSystemP11AcidEmitterfP3Car(Ctx &c, void (*orig)(Ctx &)) { native_hot_TriggerEmitter(c, orig); }
void HOOK_KillAllActiveEffects__16AcidEffectSystem(Ctx &c, void (*orig)(Ctx &)) { orig(c); }

void HOOK_SetupVertexAnimation__6eModel(Ctx &c, void (*orig)(Ctx &)) { orig(c); }

// ---- the track is the renderer's: the game sorts and culls none of it ----

void HOOK_DoCulling__20GrandSceneryCullInfo(Ctx &, void (*)(Ctx &)) {}
void HOOK_CullView__20GrandSceneryCullInfoP15SceneryCullInfo(Ctx &, void (*)(Ctx &)) {}
void HOOK_WhatSectionsShouldWeDraw__20GrandSceneryCullInfoPsiP15SceneryCullInfo(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_TreeCull__20ScenerySectionHeaderP15SceneryCullInfo(Ctx &, void (*)(Ctx &)) {}
void HOOK_DrawAScenery__20ScenerySectionHeaderiP15SceneryCullInfoi(Ctx &, void (*)(Ctx &)) {}
void HOOK_StuffScenery__20GrandSceneryCullInfoP5eView(Ctx &, void (*)(Ctx &)) {}
// The sun itself is the renderer's; the flash of a rocket, which the game draws with it, is squares over the view.
void HOOK_StuffSun__FP5eView(Ctx &c, void (*)(Ctx &))
{
    if (const u32 view = c.r[4].w[0]) call(fn::StuffSunGlare, {view});
}

// ---- lists, packets, video memory: there are none ----

void HOOK_AttachAlphaPolys__FP9eDmaChainT0(Ctx &, void (*)(Ctx &)) {}
void HOOK_AttachDmaDataListMain__FP9eDmaChainP12eDmaDataListP8DMAState(Ctx &, void (*)(Ctx &)) {}
void HOOK_AttachTextureEnvDirect__FP9eDmaChainP11TextureInfo(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_AddData__12eDmaDataListUsPvUsUs(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_eAttachFog__FP9eDmaChainUi(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_eAttachDepthOfField__FP9eDmaChainUiUi(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_eAttachBlackAndWhite__FP9eDmaChainUiUi(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_FetchVRAM__FP12eRenderStage(Ctx &, void (*)(Ctx &)) {}
void HOOK_eCreateActiveTexture__FP11TextureInfo(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_AddPath3GateDmaTag__18eTextureDownloaderP9eDmaChainT1(Ctx &c, void (*)(Ctx &)) { c.r[2].d[0] = 0; }
void HOOK_AddStaticTextureForDownload__18eTextureDownloaderP11TextureInfoUsUs(Ctx &, void (*)(Ctx &)) {}
void HOOK_PatchVUCode__Fv(Ctx &, void (*)(Ctx &)) {}
void HOOK_eClearVram__FUi(Ctx &, void (*)(Ctx &)) {}

// ---- questions of the Windows side ----

bool native_player_car_drawn() { return objects_player_car_drawn(); }
