// The game's font sheets four times their size, in the exe (speed.rc, recomp/data/fonts; 2026-12-03, the user: "put the Russian set
// in the installer like all the other upscaled files we use"). Each one is for one sheet only, by its crc (the bytes and palette, as
// native_tex.cpp names a replacement <name>@<crc>): the Russian disc's fonts have the USA ones' names and hashes, and their own
// letters. The picture is taken by native_tex.cpp (replace_texture, after a file in data\replace), the layout (advances, rectangles
// on the larger sheet) by pcmenu.cpp (fonts_remade_apply, after a .metrics in data\replace of the same name).
// Made by work/nshots/fontx4/remake.py (Yearling, Impact, Arial) and, the Russian FONT_HUD (a face of its own, no metrics: the same
// rectangles four times larger), work/nshots/fontx4/ru_hud/redraw2.py; its metrics list "/" alone, the USA disc's put on the sheet
// (ru_hud/slash_us.py: the race's "/8" stands as in English, the user 2026-12-08). The Russian fonts' spacing is by kerning pairs
// of the port's (pcmenu.cpp ru_fonts_kern, font_kern_ru.h), not by these layouts. The Russian FONT_IMPACTSMALL (no metrics either): the disc's
// sheet upscaled x4 by someone, sent by the user 2026-12-08, its RGBA taken out of the navy backdrop by
// work/nshots/fontx4/ru_small_new/extract.py; its glyph table (FRONTB) fits the sheet, the "USA table" seen on 12-03 was INGAMEB's.
#pragma once
#include <cstdint>

struct PortFont {
    const char *name;       // the texture's name, lower case
    uint32_t crc;           // the disc's sheet it is for
    const char *png, *metrics;      // speed.rc's names; metrics nullptr: the game's layout
};

inline const PortFont kPortFonts[] = {
    // USA disc (FONT_POSITION is the same sheet on the Russian one)
    {"font_a", 0xcf872ea2u, "FONT_A_US", "FONTM_A_US"},
    {"font_hud", 0x20305b16u, "FONT_HUD_US", "FONTM_HUD_US"},
    {"font_impactbig", 0x20281ca7u, "FONT_IMPACTBIG_US", "FONTM_IMPACTBIG_US"},
    {"font_impactnormal", 0x0a4ec8e6u, "FONT_IMPACTNORMAL_US", "FONTM_IMPACTNORMAL_US"},
    {"font_impactsmall", 0xc280b4bcu, "FONT_IMPACTSMALL_US", "FONTM_IMPACTSMALL_US"},
    {"font_stats", 0x7f8d35ccu, "FONT_STATS_US", "FONTM_STATS_US"},
    {"font_position", 0x2bc2f4e1u, "FONT_POSITION", "FONTM_POSITION"},
    // Russian disc
    {"font_a", 0x4ad7b0d4u, "FONT_A_RU", "FONTM_A_RU"},
    {"font_hud", 0xaee0e8a1u, "FONT_HUD_RU", "FONTM_HUD_RU"},
    {"font_impactsmall", 0x73fbbbaau, "FONT_IMPACTSMALL_RU", nullptr},
    {"font_impactbig", 0xdb935954u, "FONT_IMPACTBIG_RU", "FONTM_IMPACTBIG_RU"},
    {"font_impactnormal", 0xd778f8c0u, "FONT_IMPACTNORMAL_RU", "FONTM_IMPACTNORMAL_RU"},
    {"font_stats", 0xa09a351fu, "FONT_STATS_RU", "FONTM_STATS_RU"},
};
