// The native renderer's textures: a TextureInfo of the game as RGBA8 (native.h). The texels stay the GS's
// bytes (alpha 0x80 is 1.0): the shader does the GS's arithmetic on them.
#include "native.h"

#include "cores.h"
#include "host.h"
#include "ps2.h"
#include "phase.h"
#include "memwatch.h"
#include "movie_hd.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>

#include "pcconfig.h"
#include "pcmenu.h"
#include "png_read.h"
#include "port_fonts.h"

// A flagged level goes to the GS as a PSMCT32 image, half as wide and half (8 bits) or a quarter (4 bits) as tall, and is read as
// PSMT8 or PSMT4 (texture-pack.md): the same memory, here a small one, whatever the sizes. Where it lies in the GS's does not matter.
static thread_local std::vector<u8> g_flagged;      // (a thread's own)

// GS memory's layout: pages of 32 blocks of 4 columns (a byte address, the nibble for 4 bits). Only these three formats are ever packed.
enum { PSMCT32 = 0, PSMT8 = 0x13, PSMT4 = 0x14 };
static const u8 kBlock32[4][8] = {{0, 1, 4, 5, 16, 17, 20, 21}, {2, 3, 6, 7, 18, 19, 22, 23},
                                  {8, 9, 12, 13, 24, 25, 28, 29}, {10, 11, 14, 15, 26, 27, 30, 31}};
static const u8 kBlock16[8][4] = {{0, 2, 8, 10}, {1, 3, 9, 11}, {4, 6, 12, 14}, {5, 7, 13, 15},
                                  {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31}};
static const u8 kColumn32[8][8] = {
    {0, 1, 4, 5, 8, 9, 12, 13},         {2, 3, 6, 7, 10, 11, 14, 15},
    {16, 17, 20, 21, 24, 25, 28, 29},   {18, 19, 22, 23, 26, 27, 30, 31},
    {32, 33, 36, 37, 40, 41, 44, 45},   {34, 35, 38, 39, 42, 43, 46, 47},
    {48, 49, 52, 53, 56, 57, 60, 61},   {50, 51, 54, 55, 58, 59, 62, 63}};
static const u8 kColumn8[16][16] = {
    {0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
    {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
    {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127},
    {128, 132, 144, 148, 160, 164, 176, 180, 130, 134, 146, 150, 162, 166, 178, 182},
    {136, 140, 152, 156, 168, 172, 184, 188, 138, 142, 154, 158, 170, 174, 186, 190},
    {161, 165, 177, 181, 129, 133, 145, 149, 163, 167, 179, 183, 131, 135, 147, 151},
    {169, 173, 185, 189, 137, 141, 153, 157, 171, 175, 187, 191, 139, 143, 155, 159},
    {224, 228, 240, 244, 192, 196, 208, 212, 226, 230, 242, 246, 194, 198, 210, 214},
    {232, 236, 248, 252, 200, 204, 216, 220, 234, 238, 250, 254, 202, 206, 218, 222},
    {193, 197, 209, 213, 225, 229, 241, 245, 195, 199, 211, 215, 227, 231, 243, 247},
    {201, 205, 217, 221, 233, 237, 249, 253, 203, 207, 219, 223, 235, 239, 251, 255}};
static const u16 kColumn4[16][32] = {
    {0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106, 4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110},
    {16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122, 20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126},
    {65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43, 69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47},
    {81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59, 85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63},
    {192, 200, 224, 232, 128, 136, 160, 168, 194, 202, 226, 234, 130, 138, 162, 170, 196, 204, 228, 236, 132, 140, 164, 172, 198, 206, 230, 238, 134, 142, 166, 174},
    {208, 216, 240, 248, 144, 152, 176, 184, 210, 218, 242, 250, 146, 154, 178, 186, 212, 220, 244, 252, 148, 156, 180, 188, 214, 222, 246, 254, 150, 158, 182, 190},
    {129, 137, 161, 169, 193, 201, 225, 233, 131, 139, 163, 171, 195, 203, 227, 235, 133, 141, 165, 173, 197, 205, 229, 237, 135, 143, 167, 175, 199, 207, 231, 239},
    {145, 153, 177, 185, 209, 217, 241, 249, 147, 155, 179, 187, 211, 219, 243, 251, 149, 157, 181, 189, 213, 221, 245, 253, 151, 159, 183, 191, 215, 223, 247, 255},
    {256, 264, 288, 296, 320, 328, 352, 360, 258, 266, 290, 298, 322, 330, 354, 362, 260, 268, 292, 300, 324, 332, 356, 364, 262, 270, 294, 302, 326, 334, 358, 366},
    {272, 280, 304, 312, 336, 344, 368, 376, 274, 282, 306, 314, 338, 346, 370, 378, 276, 284, 308, 316, 340, 348, 372, 380, 278, 286, 310, 318, 342, 350, 374, 382},
    {321, 329, 353, 361, 257, 265, 289, 297, 323, 331, 355, 363, 259, 267, 291, 299, 325, 333, 357, 365, 261, 269, 293, 301, 327, 335, 359, 367, 263, 271, 295, 303},
    {337, 345, 369, 377, 273, 281, 305, 313, 339, 347, 371, 379, 275, 283, 307, 315, 341, 349, 373, 381, 277, 285, 309, 317, 343, 351, 375, 383, 279, 287, 311, 319},
    {448, 456, 480, 488, 384, 392, 416, 424, 450, 458, 482, 490, 386, 394, 418, 426, 452, 460, 484, 492, 388, 396, 420, 428, 454, 462, 486, 494, 390, 398, 422, 430},
    {464, 472, 496, 504, 400, 408, 432, 440, 466, 474, 498, 506, 402, 410, 434, 442, 468, 476, 500, 508, 404, 412, 436, 444, 470, 478, 502, 510, 406, 414, 438, 446},
    {385, 393, 417, 425, 449, 457, 481, 489, 387, 395, 419, 427, 451, 459, 483, 491, 389, 397, 421, 429, 453, 461, 485, 493, 391, 399, 423, 431, 455, 463, 487, 495},
    {401, 409, 433, 441, 465, 473, 497, 505, 403, 411, 435, 443, 467, 475, 499, 507, 405, 413, 437, 445, 469, 477, 501, 509, 407, 415, 439, 447, 471, 479, 503, 511}};

static u32 gs_addr(u32 base, u32 width, u32 psm, u32 x, u32 y, u32 &nibble)
{
    u32 bp = base >> 8, bw = width >> 6;
    nibble = 0;
    if (psm == PSMT8) {
        u32 blk = bp + ((y >> 6) * (bw >> 1) + (x >> 7)) * 32 + kBlock32[(y >> 4) & 3][(x >> 4) & 7];
        return ((blk << 8) + kColumn8[y & 15][x & 15]) & 0x3FFFFF;
    }
    if (psm == PSMT4) {
        u32 blk = bp + ((y >> 7) * (bw >> 1) + (x >> 7)) * 32 + kBlock16[(y >> 4) & 7][(x >> 5) & 3];
        u32 n = (blk << 9) + kColumn4[y & 15][x & 31];
        nibble = n & 1;
        return (n >> 1) & 0x3FFFFF;
    }
    u32 blk = bp + ((y >> 5) * bw + (x >> 6)) * 32 + kBlock32[(y >> 3) & 3][(x >> 3) & 7];
    return ((blk << 6) + kColumn32[y & 7][x & 7]) * 4 & 0x3FFFFC;
}

static void load_flagged(const u8 *px, int w, int h, int bpp, int tbw)
{
    int hw = w / 2, hh = bpp == 8 ? h / 2 : h / 4;
    u32 dbw = (u32)(tbw / 2) * 64;
    if (g_flagged.size() != 4u << 20) g_flagged.resize(4u << 20);
    for (int y = 0; y < hh; y++)
        for (int x = 0; x < hw; x++) {
            u32 nib, at = gs_addr(0, dbw, PSMCT32, (u32)x, (u32)y, nib);
            memcpy(&g_flagged[at], px + ((size_t)y * hw + x) * 4, 4);
        }
}

// by words when it is all of it: every texture's palette, every frame
static u32 checksum(const u8 *p, size_t bytes, size_t step)
{
    u64 h = 14695981039346656037ull;
    if (step > 1) {
        for (size_t i = 0; i < bytes; i += step) h = (h ^ p[i]) * 1099511628211ull;
    } else {
        size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
            u64 w;
            memcpy(&w, p + i, 8);
            h = (h ^ w) * 1099511628211ull;
            h ^= h >> 29;
        }
        for (; i < bytes; i++) h = (h ^ p[i]) * 1099511628211ull;
    }
    return (u32)(h ^ h >> 32);
}

// one level: an image of w x h, kept in a level of tw x th. Past the image the GS has whatever is in its memory: nothing reads
// it but the filter at the edge.
static void decode(u32 *out, int tw, int th, int w, int h, const u8 *px, const u8 *pal, int bpp, int tbw, bool flagged)
{
    auto pad = [&] {
        for (int y = 0; y < h; y++)
            for (int x = w; x < tw; x++) out[(size_t)y * tw + x] = out[(size_t)y * tw + w - 1];
        for (int y = h; y < th; y++) memcpy(&out[(size_t)y * tw], &out[(size_t)(h - 1) * tw], (size_t)tw * 4);
    };
    if (bpp == 32) {
        for (int y = 0; y < h; y++) memcpy(&out[(size_t)y * tw], px + (size_t)y * w * 4, (size_t)w * 4);
        pad();
        return;
    }
    if (flagged) load_flagged(px, w, h, bpp, tbw);
    u32 clut[256] = {};
    memcpy(clut, pal, (size_t)(bpp == 8 ? 256 : 16) * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 i;
            if (bpp == 8) {
                u32 nib;
                i = flagged ? g_flagged[gs_addr(0, (u32)tbw * 64, PSMT8, (u32)x, (u32)y, nib)] : px[(size_t)y * w + x];
                // the CLUT is stored in the GS's CSM1 order: entries 8..15 and 16..23 of each 32 swap
                if ((i & 0x18) == 0x08 || (i & 0x18) == 0x10) i ^= 0x18;
            } else {
                if (flagged) {
                    u32 nib, at = gs_addr(0, (u32)tbw * 64, PSMT4, (u32)x, (u32)y, nib);
                    i = nib ? g_flagged[at] >> 4 : g_flagged[at] & 15;
                } else {
                    size_t n = (size_t)y * w + x;
                    i = (px[n >> 1] >> ((n & 1) * 4)) & 15;
                }
            }
            out[(size_t)y * tw + x] = clut[i];
        }
    pad();
}

// ---- replacements: <name>.png or <name>@<crc>.png takes a texture's place (tools/recomp/export_textures.py) -----------------------
// Since 2026-11-13 the install makes no data\replace (the user, "a tool for the assets comes later"). HP2_REPLACE=<folder> names
// where the PNGs are; with none, data\replace in the game's folder if there is one (2026-11-27: the main menu's NFS logo in 32-bit
// colour, the user's choice of an upscale of the game's own; it goes in there, not in the release). A replacement may be the
// texture's size or a whole multiple of it.

struct ReplacementImage {
    std::vector<u32> px;    // the GS's bytes: alpha 0x80 is 1.0
    int w = 0, h = 0;
    // (build 49) the port's own pictures made for the moment that are the same for the same number (the buttons' sheet by its paint,
    // the replay bar by its sum): kept as the fixed ones are (BuiltPicture). 0: a fixed picture, or one never the same (a movie's)
    uint64_t version = 0;
};
static const bool g_tex_check = getenv("HP2_TEXCHECK") != nullptr;
static u64 g_tex_checked, g_tex_differ, g_tex_missing;

// lower-case name of the file without .png -> its path
static const std::unordered_map<std::string, std::string> &replacement_files()
{
    static std::unordered_map<std::string, std::string> files;
    static bool scanned;
    if (scanned) return files;
    scanned = true;
    namespace fs = std::filesystem;
    const char *env = getenv("HP2_REPLACE");
    std::error_code ec;
    const fs::path dir = env && *env ? fs::path(env) : fs::path(host_exe_dir()) / "data" / "replace";
    if (!fs::is_directory(dir, ec)) return files;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != ".png") continue;
        std::string stem = it->path().stem().string();
        for (char &ch : stem) ch = (char)tolower((unsigned char)ch);
        files[stem] = it->path().string();
    }
    if (!files.empty()) fprintf(stderr, "native: %zu replacement textures\n", files.size());
    return files;
}

static u32 crc32_of(const u8 *p, size_t bytes, u32 crc = 0)
{
    static u32 table[256];
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    for (size_t i = 0; i < bytes; i++) crc = table[(crc ^ p[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

// The crc a texture's replacement is named by (<name>@<crc>.png), of the TextureInfo at info: its base level and its palette, as
// replace_texture takes it. 0 when the texture is not one the port draws. For pcmenu.cpp: a remade font's layout goes with its sheet.
u32 pc_texture_crc(u32 info)
{
    const u32 image = info ? LW(info + 0x90) : 0, palette = info ? LW(info + 0x94) : 0;
    const int bpp = info ? LB(info + 0x28) : 0;
    if (!image || (bpp != 4 && bpp != 8 && bpp != 32) || (bpp != 32 && !palette)) return 0;
    const int w = LH(info + 0x24), h = LH(info + 0x26);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return 0;
    const size_t bytes = (size_t)w * h * bpp / 8, pal_bytes = bpp == 8 ? 1024 : bpp == 4 ? 64 : 0;
    u32 crc = crc32_of(host(image), bytes);
    return pal_bytes ? crc32_of(host(palette), pal_bytes, crc) : crc;
}

static const ReplacementImage *load_replacement(const std::string &path)
{
    static std::unordered_map<std::string, ReplacementImage> loaded;
    auto found = loaded.find(path);
    if (found != loaded.end()) return found->second.px.empty() ? nullptr : &found->second;
    ReplacementImage &r = loaded[path];
    std::vector<u8> rgba;
    const char *why = "";
    if (!png_read::load(path, rgba, r.w, r.h, why)) {
        fprintf(stderr, "native: %s: %s\n", path.c_str(), why);
        return nullptr;
    }
    r.px.resize((size_t)r.w * r.h);
    memcpy(r.px.data(), rgba.data(), r.px.size() * 4);
    for (u32 &p : r.px) {
        const u32 a = p >> 24;
        p = (p & 0xFFFFFF) | ((a + 1) >> 1) << 24;
    }
    return &r;
}

// The port's own: the game's NFS logo (NFS_LOGO_ALPHA, the main menu and the title; NFS_LOGO_ALPHA_FR in French) in 32-bit colour,
// four times its size (2026-11-27, the user: "carry both logos in the exe, every install gets them; we release so from now on").
// Made from the game's own pictures: their colour by Real-ESRGAN (x4plus-anime), their alpha the
// game's, made smooth (bicubic), so the shapes are the game's (work/nshots/logo32). In speed.rc as LOGO_NFS and LOGO_NFS_FR.
// Only where the disc's picture is the game's own: a disc or a mod with a logo of its own (the Russian rebuild, say) keeps it. The
// test is by looks, not by bytes: the logo made small again (the mean of each 4 x 4) beside the disc's, over what is drawn, has to
// be near it (a mean of under 20 a channel, under 2 % of the pixels off by more than 80; the upscale itself is 8-10 and 1 %).
// A file in data\replace (replacement_files) comes before these.
// The title screen's picture (LOADING: the title and the loading screens) with the user's own logo over the game's bands, four times
// its size (work/nshots/title2/make_loading_H.py, variant H; 2026-12-03, the user: "yes, embed it", after its trial in data\replace).
// Its letters are not the game's, so looks cannot tell the game's picture from another: it is taken only where the disc's LOADING
// is the game's own by its bytes (the USA and the Russian discs have the same one). LOADING_FR keeps the disc's. (An earlier sharper
// title picture and the upscaler's were turned down on 2026-11-27; their work files stay in work/nshots/title.)
struct BuiltinPicture {
    const char *name, *res;
    u32 crc;        // 0: the test by looks
    u32 pixels = 0; // the crc without the palette: the picture is taken in other colours too (in_its_colour)
};
static const BuiltinPicture *builtin_resource(const std::string &name)
{
    static const BuiltinPicture kAll[] = {
        {"nfs_logo_alpha", "LOGO_NFS", 0}, {"nfs_logo_alpha_fr", "LOGO_NFS_FR", 0}, {"loading", "LOGO_TITLE", 0x0934eb31u},
        // the race HUD x4 (2026-12-11): the mirror's frame and mask, the speedometer's dials (speed.rc HUD_*); the same crc on the
        // USA and the Russian discs
        {"rvm", "HUD_RVM", 0xb7c8e173u}, {"rvm_mask", "HUD_RVM_MASK", 0xa958cb01u},
        {"3rdperson_6000", "HUD_DIAL_6000", 0x85d41baau}, {"3rdperson_7000", "HUD_DIAL_7000", 0x54421e8au},
        {"3rdperson_8000", "HUD_DIAL_8000", 0x04dbd1e8u}, {"3rdperson_9000", "HUD_DIAL_9000", 0xec0b1d28u},
        {"3rdperson_10000", "HUD_DIAL_10000", 0x44d739eau},
        // the count before a race x4 (2026-12-18, the user's pictures): the same crc on the USA and the Russian discs
        {"03", "HUD_COUNT_03", 0x29f4e152u}, {"02", "HUD_COUNT_02", 0xd7dddae1u}, {"01", "HUD_COUNT_01", 0x35188e57u},
        {"go", "HUD_COUNT_GO", 0x2f0ed0e5u},
        // the BMW M5 NFS Edition x4 (2026-12-30): the sign on its bonnet had steps on its edge
        {"bmwm5_skin61", "CAR_BMWM5_SKIN61", 0x28e9ae8cu},
        // the cars' number plates x16 (2026-12-31); a car a mod gives a plate of its own keeps that one
        {"911turbo_license_plate", "PLATE_911TURBO", 0xc0a29475u}, {"barchetta_license_plate", "PLATE_BARCHETTA", 0x2d72f83fu},
        {"bmwm5_license_plate", "PLATE_BMWM5", 0x6a01a606u}, {"bmwz8_license_plate", "PLATE_BMWZ8", 0xb8d88ce6u},
        {"carreragt_license_plate", "PLATE_CARRERAGT", 0xe59ddd12u}, {"challenge_license_plate", "PLATE_CHALLENGE", 0x4838bcb7u},
        {"cl55amg_license_plate", "PLATE_CL55AMG", 0x4fb1c2aau}, {"clk_gtr_license_plate", "PLATE_CLK_GTR", 0x53250f47u},
        {"corvette_license_plate", "PLATE_CORVETTE", 0xa648c381u}, {"crownvic_license_plate", "PLATE_CROWNVIC", 0x8fbca0e2u},
        {"diablo_license_plate", "PLATE_DIABLO", 0xe7dd2268u}, {"elise_license_plate", "PLATE_ELISE", 0x8a45722eu},
        {"f50_license_plate", "PLATE_F50", 0x69ebfbeau}, {"holden_license_plate", "PLATE_HOLDEN", 0xb3529e26u},
        {"jaguar_license_plate", "PLATE_JAGUAR", 0x3042f18fu}, {"license_plate", "PLATE_PLAIN", 0xb6f2e86du},
        {"mclarenlm_license_plate", "PLATE_MCLARENLM", 0xb7463afbu}, {"mclaren_license_plate", "PLATE_MCLAREN", 0x9803585du},
        {"mustang_license_plate", "PLATE_MUSTANG", 0x2ddbb374u}, {"opel_license_plate", "PLATE_OPEL", 0xc1071680u},
        {"spider_license_plate", "PLATE_SPIDER", 0x4838bcb7u}, {"ts50_license_plate", "PLATE_TS50", 0xecaa6e87u},
        {"vanquish_license_plate", "PLATE_VANQUISH", 0xb2bc1a18u}, {"vauxhall_license_plate", "PLATE_VAUXHALL", 0x7e84eb2bu},
        {"vipergts_license_plate", "PLATE_VIPERGTS", 0x63723862u},
        // the minimap's track pictures x4 (speed.rc HUD_MAP_*): a reversed track (the forward one's number + 3) has the same picture
        {"track11_map", "HUD_MAP_11", 0x782b28c0u, 0x5c3b1bb3u}, {"track12_map", "HUD_MAP_12", 0x0f7f2e5eu, 0xd215e455u}, {"track13_map", "HUD_MAP_13", 0x34caf4ceu, 0x30c16227u},
        {"track14_map", "HUD_MAP_11", 0x782b28c0u, 0x5c3b1bb3u}, {"track15_map", "HUD_MAP_12", 0x0f7f2e5eu, 0xd215e455u}, {"track16_map", "HUD_MAP_13", 0x34caf4ceu, 0x30c16227u},
        {"track21_map", "HUD_MAP_21", 0x1ae42f44u, 0x7294fce4u}, {"track22_map", "HUD_MAP_22", 0x7a6ffcd8u, 0x0e2dfbd8u}, {"track23_map", "HUD_MAP_23", 0x2e42e5a6u, 0x561fa683u},
        {"track24_map", "HUD_MAP_21", 0x1ae42f44u, 0x7294fce4u}, {"track25_map", "HUD_MAP_22", 0x7a6ffcd8u, 0x0e2dfbd8u}, {"track26_map", "HUD_MAP_23", 0x2e42e5a6u, 0x561fa683u},
        {"track31_map", "HUD_MAP_31", 0x2155821au, 0xd2937246u}, {"track32_map", "HUD_MAP_32", 0xe2d4b1efu, 0x1c17baa1u}, {"track33_map", "HUD_MAP_33", 0x4576bdacu, 0xfb89f4d4u},
        {"track34_map", "HUD_MAP_31", 0x2155821au, 0xd2937246u}, {"track35_map", "HUD_MAP_32", 0xe2d4b1efu, 0x1c17baa1u}, {"track36_map", "HUD_MAP_33", 0x4576bdacu, 0xfb89f4d4u},
        {"track41_map", "HUD_MAP_41", 0x9732304cu, 0x70793673u}, {"track42_map", "HUD_MAP_42", 0x98f9c74cu, 0x47303e5fu}, {"track43_map", "HUD_MAP_43", 0xdaaf2bb2u, 0x473cfb5cu},
        {"track44_map", "HUD_MAP_41", 0x9732304cu, 0x70793673u}, {"track45_map", "HUD_MAP_42", 0x98f9c74cu, 0x47303e5fu}, {"track46_map", "HUD_MAP_43", 0xdaaf2bb2u, 0x473cfb5cu},
        {"track61_map", "HUD_MAP_61", 0x5e04a4a4u, 0xf4cba09du}, {"track62_map", "HUD_MAP_62", 0x8e7a623cu, 0xb9863457u}, {"track63_map", "HUD_MAP_63", 0xdb9b7bd9u, 0x71bd21acu},
        {"track64_map", "HUD_MAP_61", 0x5e04a4a4u, 0xf4cba09du}, {"track65_map", "HUD_MAP_62", 0x8e7a623cu, 0xb9863457u}, {"track66_map", "HUD_MAP_63", 0xdb9b7bd9u, 0x71bd21acu}};
    for (const BuiltinPicture &b : kAll)
        if (name == b.name) return &b;
    return nullptr;
}
// <CAR>_LICENSE_PLATE, and the plain LICENSE_PLATE
static bool is_plate(const char *debug_name) { return std::string_view(debug_name, strnlen(debug_name, 24)).find("LICENSE_PLATE") != std::string_view::npos; }
struct Looks {
    double off = 0, far = 0;    // the mean of what they are apart; per cent of the texels far apart
    bool same = false;
};
// A larger picture made small again (the mean of each k x k) beside the disc's, over what is drawn.
static Looks looks(const ReplacementImage &r, const NativeTexture &t, int w, int h, bool alpha = false)
{
    const int k = r.w / w;
    double sum = 0;
    size_t drawn = 0, far = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const u32 g = t.px[(size_t)y * t.w + x];
            if ((g >> 24) <= 16) continue;
            int mean[4] = {};
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) {
                    const u32 q = r.px[(size_t)(y * k + j) * r.w + x * k + i];
                    for (int c = 0; c < 4; c++) mean[c] += (q >> (c * 8)) & 255;
                }
            int off = 0;
            for (int c = 0; c < (alpha ? 4 : 3); c++) off = std::max(off, std::abs(mean[c] / (k * k) - (int)((g >> (c * 8)) & 255)));
            sum += off;
            far += off > 80;
            drawn++;
        }
    if (!drawn) return {};
    const double off = sum / (double)drawn;
    return {off, 100.0 * (double)far / (double)drawn, off < 20.0 && far * 50 < drawn};
}

// The minimap's picture with the disc's pixels and another palette (the mod tool colours the map so): the port's sharp one in the same
// colour. That is the one of the road's middle, white on the disc: the brightest of what is not seen through.
static const ReplacementImage *in_its_colour(const std::string &name, const ReplacementImage &r, const NativeTexture &t, int w, int h)
{
    int most = -1;
    u32 colour = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const u32 q = t.px[(size_t)y * t.w + x];
            const int light = (int)((q & 255) + (q >> 8 & 255) + (q >> 16 & 255));
            if ((q >> 24) >= 96 && light > most) most = light, colour = q & 0xFFFFFF;
        }
    if (most < 0) return nullptr;
    static std::map<std::pair<std::string, u32>, ReplacementImage> made;
    const auto [at, fresh] = made.try_emplace({name, colour});
    ReplacementImage &own = at->second;
    if (fresh) {
        own.w = r.w, own.h = r.h;
        own.px = r.px;
        for (u32 &q : own.px) {
            u32 v = q & 0xFF000000u;
            for (int c = 0; c < 24; c += 8) v |= ((q >> c & 255) * (colour >> c & 255) + 127) / 255 << c;
            q = v;
        }
        const Looks l = looks(own, t, w, h, true);
        fprintf(stderr, "native: the port's %s in the colour %02x%02x%02x: off by %.1f on the mean, %.2f %% far off: %s\n", name.c_str(), colour & 255, colour >> 8 & 255,
                colour >> 16 & 255, l.off, l.far, l.same ? "taken" : "the disc's is another, left as it is");
        if (!l.same) own.px.clear();
    }
    return own.px.empty() ? nullptr : &own;
}

static const ReplacementImage *builtin_logo(const std::string &name, const NativeTexture &t, int w, int h, u32 crc, u32 pixels)
{
    const BuiltinPicture *b = builtin_resource(name);
    if (!b) return nullptr;
    const char *res = b->res;
    static std::unordered_map<std::string, ReplacementImage> loaded;
    auto found = loaded.find(name);
    if (found == loaded.end()) {
        ReplacementImage &r = loaded[name];
        const uint8_t *p;
        size_t n;
        std::vector<u8> rgba;
        const char *why = "not in the exe";
        if (host_resource(res, p, n) && png_read::load_bytes(std::vector<u8>(p, p + n), rgba, r.w, r.h, why)) {
            r.px.resize((size_t)r.w * r.h);
            memcpy(r.px.data(), rgba.data(), r.px.size() * 4);
            for (u32 &q : r.px) q = (q & 0xFFFFFF) | ((q >> 24) + 1) >> 1 << 24;
        } else {
            fprintf(stderr, "native: the port's %s: %s\n", res, why);
        }
        found = loaded.find(name);
    }
    const ReplacementImage &r = found->second;
    if (r.px.empty() || w <= 0 || h <= 0 || r.w % w || r.h % h || r.w / w != r.h / h || t.w < w || (int)t.px.size() < t.w * h) return nullptr;
    if (b->pixels && b->pixels == pixels && crc != b->crc) return in_its_colour(name, r, t, w, h);
    if (b->crc) {
        static std::unordered_map<std::string, int> said;
        const bool same = crc == b->crc;
        if (said[name]++ < 2)
            fprintf(stderr, "native: the port's %s over the disc's %s@%08x: %s\n", res, name.c_str(), crc,
                    same ? "taken" : "the disc's is another, left as it is");
        return same ? &r : nullptr;
    }
    const Looks l = looks(r, t, w, h);
    static int told;
    if (told++ < 4)
        fprintf(stderr, "native: the port's %s over the disc's %s: off by %.1f on the mean, %.2f %% far off: %s\n", res, name.c_str(), l.off, l.far,
                l.same ? "taken" : "the disc's is another, left as it is");
    return l.same ? &r : nullptr;
}

// a picture the port made for this decoding (the replay bar x4), taken as a file would be
static const ReplacementImage *g_port_image;

// The game's font sheets four times their size (port_fonts.h): by the texture's name and crc only, after a file in data\replace.
static const ReplacementImage *builtin_font(const std::string &name, u32 crc)
{
    const PortFont *pf = nullptr;
    for (const PortFont &f : kPortFonts)
        if (f.crc == crc && name == f.name) pf = &f;
    if (!pf) return nullptr;
    static std::unordered_map<std::string, ReplacementImage> loaded;
    auto found = loaded.find(pf->png);
    if (found == loaded.end()) {
        ReplacementImage &r = loaded[pf->png];
        const uint8_t *p;
        size_t n;
        std::vector<u8> rgba;
        const char *why = "not in the exe";
        if (host_resource(pf->png, p, n) && png_read::load_bytes(std::vector<u8>(p, p + n), rgba, r.w, r.h, why)) {
            r.px.resize((size_t)r.w * r.h);
            memcpy(r.px.data(), rgba.data(), r.px.size() * 4);
            for (u32 &q : r.px) q = (q & 0xFFFFFF) | ((q >> 24) + 1) >> 1 << 24;
            fprintf(stderr, "native: the port's %s over the disc's %s@%08x\n", pf->png, name.c_str(), crc);
        } else {
            fprintf(stderr, "native: the port's %s: %s\n", pf->png, why);
        }
        found = loaded.find(pf->png);
    }
    return found->second.px.empty() ? nullptr : &found->second;
}

// The port's pictures larger than the game's, finished (2026-12-10, the user: the menus froze for 0.1 to 0.2 s as they came up). The
// game loads its menus' textures anew at each way into them, at new places, and each was built anew from the larger picture: its
// pixels copied, its every level down to a texel worked out, its least alpha looked for, on the game's thread. The fonts are four
// times the game's (impactbig 2048 x 4096, 11 M texels with the levels; hud 2048 x 2048), so that was some 10 ms a font: his
// speed.log of 22:30, "textures 105.9 ms for 10" coming back from a race, and the stall watcher found the game's thread in
// native_texture. Those pictures do not change (the exe's, or a file of data\replace read once): what is built of one at a size is
// kept and copied out at the next time. Not the port's pictures made for the moment (the buttons' sheet by the pad's kind, the
// replay bar by its keys, a movie's frame).
// (build 49, the user: «в игре есть механизм постоянной подгрузки иконок и других 2д текстур ... оптимизируй») Those built pictures
// were still copied out whole at each new place (impactbig with its levels 44 MB) and uploaded again, a second copy on the GPU beside
// the first; and the buttons' sheet and the replay bar, painted again at each change of the device in use (the finger and the
// buttons, back and forth), were built anew each time. Now a built picture's levels are kept once (px, shared) and handed to the
// renderer as they are (NativeTexture::shared), which has one image of them on the GPU for every texture they are; the buttons'
// sheet and the replay bar are kept too, by the number of their paint (ReplacementImage::version), the last few of each.
struct BuiltPicture {
    std::shared_ptr<const std::vector<u32>> px;
    int levels = 1;
    u8 min_a = 0;
};
static int g_built_min_a = -1;              // the least alpha of what replace_texture laid out, when it knows it (-1: to be looked for)
using BuiltKey = std::tuple<const ReplacementImage *, int, int, int, int, uint64_t>;
static std::map<BuiltKey, BuiltPicture> g_built;
static std::deque<BuiltKey> g_built_made_now;   // those of the pictures made for the moment, oldest first (kept: the last 8)
static bool built_has(const ReplacementImage *r, int w, int h, int tw, int th) { return g_built.count(BuiltKey(r, w, h, tw, th, r->version)) != 0; }
static ReplacementImage g_port_bar;         // the replay bar four times its size (pc_replay_bar_hires), as last made

// after decode: t has the game's own levels
static void replace_texture(NativeTexture &t, const char *debug_name, const u8 *px, size_t bytes, const u8 *pal, size_t pal_bytes, int w, int h)
{
    const auto &files = replacement_files();
    if (files.empty() && strncmp(debug_name, "NFS_LOGO_ALPHA", 14) != 0 && strncmp(debug_name, "LOADING", 8) != 0 &&
        strncmp(debug_name, "BUTTONSOUT", 11) != 0 && strncmp(debug_name, "FONT_", 5) != 0 && strncmp(debug_name, "RVM", 3) != 0 &&
        strncmp(debug_name, "3RDPERSON_", 10) != 0 && strncmp(debug_name, "01", 3) != 0 && strncmp(debug_name, "02", 3) != 0 && strncmp(debug_name, "03", 3) != 0 &&
        strncmp(debug_name, "GO", 3) != 0 && strncmp(debug_name, "BMWM5_SKIN61", 13) != 0 && !(strncmp(debug_name, "TRACK", 5) == 0 && strncmp(debug_name + 7, "_MAP", 5) == 0) &&
        !is_plate(debug_name) && !g_port_image) return;
    char raw[25] = {};
    memcpy(raw, debug_name, 24);
    std::string name = raw;
    for (char &ch : name) ch = isalnum((unsigned char)ch) || ch == '.' || ch == '_' || ch == '-' ? (char)tolower((unsigned char)ch) : '_';
    if (!name.compare(0, 6, "movie_") && !g_port_image) return;     // the frames of a movie (in a larger picture: native_movie_hd.cpp)
    char exact[16];
    const u32 pixels = crc32_of(px, bytes);
    const u32 crc = pal_bytes ? crc32_of(pal, pal_bytes, pixels) : pixels;      // as zlib's over the two together
    snprintf(exact, sizeof exact, "@%08x", crc);
    auto file = files.find(name + exact);
    if (file == files.end()) file = files.find(name);
    const ReplacementImage *r = nullptr;
    // the buttons' sheet as the port paints it, four times its size (pcplatform.cpp, pc_buttons_hires); a file in data\replace
    // comes before it
    static ReplacementImage port_buttons;
    int bw = 0, bh = 0;
    const u32 *bp = name == "buttonsout" && file == files.end() ? pc_buttons_hires(bw, bh) : nullptr;
    if (g_port_image && file == files.end()) {
        r = g_port_image;
    } else if (bp) {
        port_buttons.w = bw, port_buttons.h = bh;
        port_buttons.version = (u64)pc_replay_bar_stamp() | 2ull << 32;      // (build 49: the sheet of that paint)
        if (!built_has(&port_buttons, w, h, t.w, t.h)) port_buttons.px.assign(bp, bp + (size_t)bw * bh);
        r = &port_buttons;
    } else if (file != files.end()) {
        r = load_replacement(file->second);
    } else if (!(r = builtin_logo(name, t, w, h, crc, pixels)) && !(r = builtin_font(name, crc))) {
        if (g_tex_check && g_tex_missing++ < 40) fprintf(stderr, "texcheck: %s%s is not among the files\n", name.c_str(), exact);
        return;
    }
    if (!r) return;
    const int k = r->w / w;
    if (k < 1 || r->w != k * w || r->h != k * h) {
        static int said;
        if (said++ < 20) fprintf(stderr, "native: %s is %dx%d, it has to be a whole multiple of %dx%d\n", file != files.end() ? file->second.c_str() : name.c_str(), r->w, r->h, w, h);
        return;
    }
    // the very picture of the game, as it comes out of the export: the game's own levels stay
    if (k == 1) {
        bool same = true;
        for (int y = 0; y < h && same; y++) same = !memcmp(&t.px[(size_t)y * t.w], &r->px[(size_t)y * w], (size_t)w * 4);
        if (g_tex_check) {
            g_tex_checked++;
            g_tex_differ += !same;
            if (!same && g_tex_differ <= 20) fprintf(stderr, "texcheck: %s%s differs\n", name.c_str(), exact);
            if (g_tex_checked % 200 == 0)
                fprintf(stderr, "texcheck: %llu textures, %llu differ, %llu not among the files\n", (unsigned long long)g_tex_checked, (unsigned long long)g_tex_differ, (unsigned long long)g_tex_missing);
        }
        if (same) return;
    }
    const int tw = t.w * k, th = t.h * k;
    const bool keep = k > 1 && (r->version || (r != g_port_image && r != &port_buttons));
    const BuiltKey key(r, w, h, t.w, t.h, r->version);
    if (keep) {
        const auto had = g_built.find(key);
        if (had != g_built.end()) {
            t.levels = had->second.levels;
            t.mag_linear = t.min_linear = t.mip_linear = true;
            t.px.clear();
            t.shared = had->second.px;      // (build 49) not copied: the renderer takes them as they are
            t.w = tw;
            t.h = th;
            t.upscaled = true;
            g_built_min_a = had->second.min_a;
            return;
        }
    }
    // A picture larger than the game's is drawn smaller than it is (a sheet of glyphs four times its size at 1080p: by 1.8), so it has
    // every level down to a texel and is filtered linear each way, whatever the game set for the small one. Taken nearest at one level,
    // each letter met the screen's pixels its own way and came out a pixel higher or wider than the next (the user, 2026-12-02: "the
    // letters are uneven in height and the gaps between them are off").
    if (k > 1) {
        t.levels = 1;
        for (int m = tw > th ? tw : th; m > 1; m >>= 1) t.levels++;
        t.mag_linear = t.min_linear = t.mip_linear = true;
    }
    size_t texels = 0;
    for (int l = 0; l < t.levels; l++) {
        const int lw = tw >> l, lh = th >> l;
        texels += (size_t)(lw ? lw : 1) * (lh ? lh : 1);
    }
    t.px.resize(texels);
    u32 *out = t.px.data();
    for (int y = 0; y < r->h; y++) {
        memcpy(&out[(size_t)y * tw], &r->px[(size_t)y * r->w], (size_t)r->w * 4);
        for (int x = r->w; x < tw; x++) out[(size_t)y * tw + x] = out[(size_t)y * tw + r->w - 1];
    }
    for (int y = r->h; y < th; y++) memcpy(&out[(size_t)y * tw], &out[(size_t)(r->h - 1) * tw], (size_t)tw * 4);
    // the levels below: the mean of four
    for (int l = 1; l < t.levels; l++) {
        const int sw = (tw >> (l - 1)) ? tw >> (l - 1) : 1, sh = (th >> (l - 1)) ? th >> (l - 1) : 1;
        const int dw = (tw >> l) ? tw >> l : 1, dh = (th >> l) ? th >> l : 1;
        const u32 *src = out;
        out += (size_t)sw * sh;
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++) {
                const int x0 = sw > 1 ? x * 2 : x, y0 = sh > 1 ? y * 2 : y, x1 = sw > 1 ? x0 + 1 : x0, y1 = sh > 1 ? y0 + 1 : y0;
                const u32 a = src[(size_t)y0 * sw + x0], b = src[(size_t)y0 * sw + x1], c = src[(size_t)y1 * sw + x0], d = src[(size_t)y1 * sw + x1];
                u32 v = 0;
                for (int s = 0; s < 32; s += 8) v |= ((((a >> s) & 255) + ((b >> s) & 255) + ((c >> s) & 255) + ((d >> s) & 255) + 2) >> 2) << s;
                out[(size_t)y * dw + x] = v;
            }
    }
    t.w = tw;
    t.h = th;
    t.upscaled = k > 1;
    if (keep) {
        BuiltPicture &b = g_built[key];
        auto kept = std::make_shared<std::vector<u32>>();
        kept->swap(t.px);
        u32 least = 255;
        for (const u32 v : *kept) least = std::min(least, v >> 24);
        b.min_a = kept->empty() ? 0 : (u8)least;
        b.px = kept;
        b.levels = t.levels;
        t.shared = kept;
        g_built_min_a = b.min_a;
        if (r->version) {                   // a picture made for the moment: the last 8 of them kept
            g_built_made_now.push_back(key);
            if (g_built_made_now.size() > 8) {
                g_built.erase(g_built_made_now.front());    // (what the renderer holds of it stays while it does)
                g_built_made_now.pop_front();
            }
        }
    }
}

// TextureInfo: Width +0x24, Height +0x26, BitDepth +0x28, NumPaletteEntries +0x2a, ImageSize +0x38, PaletteSize +0x3c,
// ShiftWidth +0x48, ShiftHeight +0x49, TilableUV +0x4c, ImageInfos +0x52 (4 bytes a level, Is32BitSwizzelled the last),
// NumMipMapLevels +0x6e (after the base), MMag +0x6f, MMin +0x70, ImageData +0x90, PaletteData +0x94.
// The levels follow each other in ImageData, halving (texture-pack.md, "The mip chain").
static double g_decode_ms;
static uint32_t g_decoded;

void native_texture_take_time(double &ms, uint32_t &decoded)
{
    ms = g_decode_ms;
    decoded = g_decoded;
    g_decode_ms = 0;
    g_decoded = 0;
}

static NativeTexture *native_texture_now(uint32_t info, uint32_t frame);
static NativeTexture *water_mix(u32 info, u32 frame, NativeTexture *now);     // (issue 91) the water's frames mixed
static uint64_t g_tex_vouched, g_tex_summed, g_tex_vouched_bad;     // textures asked for: known unchanged by their pages, summed

std::mutex g_native_tex_mutex;
static std::vector<NativeTexUpload> g_uploads;

void native_texture_take_uploads(std::vector<NativeTexUpload> &out)
{
    for (NativeTexUpload &u : g_uploads) out.push_back(std::move(u));
    g_uploads.clear();
}

// what decodes a texture is timed: a frame that waited on it shows in HP2_NATIVELOG's long frames
// Asked for again in the same frame (every draw asks): the answer is the same texture while the info's image, palette and depth
// are what they were, which is all native_texture_now would look at before it gave the same one back. No map, no clock.
struct Asked {
    uint32_t info, image, palette, frame;
    int bpp;
    NativeTexture *tex;
};
static Asked asked[1024];

NativeTexture *native_texture(uint32_t info, uint32_t frame)
{
    if (info) movie_white_texture(LW(info + 0x90), frame);
    Asked &was = asked[info >> 4 & 1023];
    if (info && was.tex && was.info == info && was.frame == frame && was.image == LW(info + 0x90) && was.palette == LW(info + 0x94) &&
        was.bpp == (int)LB(info + 0x28))
        return was.tex;
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t before = g_decoded;
    NativeTexture *t = native_texture_now(info, frame);
    if (t && g_cfg.track_anim)
        if (NativeTexture *mixed = water_mix(info, frame, t)) t = mixed;
    if (g_decoded != before) g_decode_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (t && t->frame == frame && t->w) was = {info, LW(info + 0x90), LW(info + 0x94), frame, (int)LB(info + 0x28), t};
    return t;
}

static std::unordered_map<u64, NativeTexture> cache;

static u32 raw_sum_of(u32 info, const u8 *px, size_t bytes, const u8 *pal, size_t pal_bytes)
{
    const bool movie = !strncmp((const char *)host(info + 8), "MOVIE_", 6);
    return checksum(px, bytes, bytes > 4096 && !movie ? (bytes / 512) | 1 : 1) ^ (pal ? checksum(pal, pal_bytes, 1) * 31 : 0);
}

// a texture's levels, one after another in out
static void decode_levels(u32 *out, u32 info, int levels, int tex_w, int tex_h, int w, int h, const u8 *px, const u8 *pal, int bpp)
{
    const u8 *raw = px;
    for (int l = 0; l < levels; l++) {
        int tw = tex_w >> l, th = tex_h >> l, iw = w >> l, ih = h >> l;
        if (!tw) tw = 1;
        if (!th) th = 1;
        if (!iw) iw = 1;
        if (!ih) ih = 1;
        decode(out, tw, th, iw, ih, raw, pal, bpp, LB(info + 0x54 + l * 4), (s8)LB(info + 0x55 + l * 4) == 1);
        out += (size_t)tw * th;
        raw += (size_t)iw * ih * bpp / 8;
    }
}

static NativeTexture *native_texture_now(uint32_t info, uint32_t frame)
{
    u32 image = info ? LW(info + 0x90) : 0, palette = info ? LW(info + 0x94) : 0;
    int bpp = info ? LB(info + 0x28) : 0;
    if (!image || (bpp != 4 && bpp != 8 && bpp != 32) || (bpp != 32 && !palette)) return nullptr;
    NativeTexture &t = cache[(u64)image << 32 | palette];
    if (t.frame == frame && t.w) return &t;
    bool on_gpu;
    {   // the stamp and the look in one: the renderer lets a texture go only by a stamp it reads under the same lock
        std::lock_guard<std::mutex> hold(g_native_tex_mutex);
        t.frame = frame;
        on_gpu = t.loaded;
    }
    int w = LH(info + 0x24), h = LH(info + 0x26);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return nullptr;
    size_t bytes = (size_t)w * h * bpp / 8, pal_bytes = bpp == 8 ? 1024 : bpp == 4 ? 64 : 0;
    const u8 *px = host(image), *pal = pal_bytes ? host(palette) : nullptr;
    // A streamed or animated texture changes in place: the palette whole, the pixels by a sample. A movie's frames all of them. The step is
    // odd so that it walks across the rows: one that is a multiple of the width sees a single column, which on a white movie never changes.
    // That sum reads 512 bytes all over the pixels, for every texture of every frame, and nearly all of them are the track's, which
    // nothing writes once loaded. So the pixels' and the palette's pages are watched for writes (memwatch.h): while none has had one
    // since the sum was made under the watch, the bytes are those and so is the sum, and nothing is read. A texture on pages that are
    // written all the time (the watch is refused there) is summed every frame, as before. HP2_TEXWATCHCHECK=1: summed anyway, and compared.
    static const bool watch_check = getenv("HP2_TEXWATCHCHECK") != nullptr;
    const u32 raw_bytes = (u32)bytes;
    const auto raw_stamp = [&] { return memwatch_sum(image, raw_bytes) + (pal ? memwatch_sum(palette, (u32)pal_bytes) * 0x100000001ull : 0); };
    const auto raw_sum = [&] { return raw_sum_of(info, px, bytes, pal, pal_bytes); };
    u32 sum_raw = 0;                        // the pixels' and the palette's sum itself, before anything else is mixed in
    u32 sum;
    if (t.raw_watched && t.raw_bytes == raw_bytes && t.raw_stamp == raw_stamp()) {
        sum = t.raw_sum;
        sum_raw = sum;
        g_tex_vouched++;
        if (watch_check && raw_sum() != sum && g_tex_vouched_bad++ < 10)
            fprintf(stderr, "texwatch: %s: its pages were not written, its sum is another\n", (const char *)host(info + 8));
    } else {
        t.raw_watched = memwatch_watch_range(image, raw_bytes) && (!pal || memwatch_watch_range(palette, (u32)pal_bytes));
        t.raw_stamp = t.raw_watched ? raw_stamp() : 0;
        sum = raw_sum();
        sum_raw = sum;
        t.raw_sum = sum;
        t.raw_bytes = raw_bytes;
        g_tex_summed++;
    }
    // the two that show the keys: a sample of the pixels can miss one key's name changing
    const bool replay_bar = !strcmp((const char *)host(info + 8), "REPLAYBOTTOM_NEW");
    if (replay_bar || !strcmp((const char *)host(info + 8), "BUTTONSOUT")) sum ^= pc_replay_bar_stamp() * 0x9e3779b1u;
    // a movie's frame in a larger picture (native_movie_hd.cpp): its frame's number, as two frames of the disc's may be the same.
    // Its textures by their names: MOVIE_<w>_<h>_Y and the colour passes' (the intro's five passes), PANELMOVIE (the menus' colour).
    MovieHdKind hd_kind = MOVIE_HD_NONE;
    const char *tex_name = (const char *)host(info + 8);
    const u32 hd_stamp = !strncmp(tex_name, "MOVIE_", 6) || !strncmp(tex_name, "PANELMOVIE", 10) ? movie_hd_stamp(image, hd_kind) : 0;
    if (hd_stamp) sum ^= hd_stamp * 0x85ebca6bu + (u32)hd_kind;
    u8 til = LB(info + 0x4c);
    t.repeat_s = til & 1;
    t.repeat_t = (til & 2) != 0;
    u32 mmin = LB(info + 0x70);
    t.mag_linear = LB(info + 0x6f) != 0;
    t.min_linear = mmin == 1 || mmin == 4 || mmin == 5;
    {
        // The track's map in a race, TRACKnn_MAP: 256 x 256 of the whole track, of which the HUD shows a part several times larger,
        // and the game asks for the nearest texel, squares at any size above the PS2's. Filtered here (HP2_MAPSHARP=1: as the game asks).
        static const bool sharp = getenv("HP2_MAPSHARP") != nullptr;
        const char *name = (const char *)host(info + 8);
        if (!sharp && !strncmp(name, "TRACK", 5) && !strcmp(name + 7, "_MAP")) t.mag_linear = t.min_linear = true;
    }
    t.mip_linear = mmin == 3 || mmin == 5;
    if (t.image_w == w && t.image_h == h && t.sum == sum && on_gpu) return &t;
    Phase timed(PH_TEXTURES);
    t.image_w = w;
    t.image_h = h;
    t.w = 1 << LB(info + 0x48);
    t.h = 1 << LB(info + 0x49);
    if (t.w < w || t.h < h) return nullptr;
    t.sum = sum;
    t.levels = 1;
    if (mmin >= 2) {
        int most = 1;
        for (int m = t.w > t.h ? t.w : t.h; m > 1; m >>= 1) most++;
        t.levels = 1 + (s8)LB(info + 0x6e);
        if (t.levels < 1) t.levels = 1;
        if (t.levels > most) t.levels = most;
    }
    size_t texels = 0;
    for (int l = 0; l < t.levels; l++) {
        int lw = t.w >> l, lh = t.h >> l;
        texels += (size_t)(lw ? lw : 1) * (lh ? lh : 1);
    }
    t.px.resize(texels);
    decode_levels(t.px.data(), info, t.levels, t.w, t.h, w, h, px, pal, bpp);
    // TEMP (HP2_TEXSTAT): a car skin's level 0 as decoded: the mean colour, and its alpha (the gloss map)
    if (getenv("HP2_TEXSTAT") && info == LW(0x32f6d8)) {     // the showroom's reflection map: its brightness by an 8x8 grid, and its alpha
        fprintf(stderr, "texstat: env %s frame %u bpp %d %dx%d\n", (const char *)host(info + 8), frame, bpp, w, h);
        if (FILE *f = fopen(getenv("HP2_TEXSTAT"), "wb")) fwrite(t.px.data(), 4, (size_t)t.w * t.h, f), fclose(f);
        for (int gy = 0; gy < 8; gy++) {
            for (int gx = 0; gx < 8; gx++) {
                unsigned long long sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
                for (int y = gy * t.h / 8; y < (gy + 1) * t.h / 8; y++)
                    for (int x = gx * t.w / 8; x < (gx + 1) * t.w / 8; x++) {
                        const u32 v = t.px[(size_t)y * t.w + x];
                        sr += v & 255, sg += v >> 8 & 255, sb += v >> 16 & 255, sa += v >> 24, n++;
                    }
                fprintf(stderr, " %3llu,%3llu,%3llu/%3llu", sr / n, sg / n, sb / n, sa / n);
            }
            fputc(10, stderr);
        }
    }
    if (getenv("HP2_TEXSTAT") && strstr((const char *)host(info + 8), "SKIN")) {
        unsigned long long sr = 0, sg = 0, sb = 0, sa = 0;
        u32 amin = 255, amax = 0, hist[9] = {};
        const size_t n = (size_t)t.w * t.h;
        for (size_t i = 0; i < n; i++) {
            const u32 v = t.px[i], al = v >> 24;
            sr += v & 255, sg += v >> 8 & 255, sb += v >> 16 & 255, sa += al;
            amin = al < amin ? al : amin, amax = al > amax ? al : amax;
            hist[al >> 5 > 8 ? 8 : al >> 5]++;
        }
        fprintf(stderr, "texstat: %s frame %u bpp %d %dx%d mean %llu %llu %llu alpha mean %llu min %u max %u, by 32:", (const char *)host(info + 8), frame, bpp, w, h,
                sr / n, sg / n, sb / n, sa / n, amin, amax);
        for (u32 k = 0; k < 8; k++) fprintf(stderr, " %u", (u32)(hist[k] * 100 / n));
        fputc(10, stderr);
    }
    t.upscaled = false;
    snprintf(t.name, sizeof t.name, "%s", (const char *)host(info + 8));
    // the replay bar four times its size with the icons of the large buttons' sheet (pcplatform.cpp), made from the disc's bar
    // before its small retouch; replace_texture takes it as it takes a file
    // (build 49) not made again for a sum it was made for (built_has): the same bar, kept with its levels
    g_port_image = nullptr;
    t.shared.reset();
    if (replay_bar && w == 640 && h >= 62) {
        ReplacementImage &bar = g_port_bar;
        const u64 was_version = bar.version;
        bar.version = (u64)sum | 1ull << 32;
        bar.w = w * 4, bar.h = h * 4;
        if (built_has(&bar, w, h, t.w, t.h)) {
            g_port_image = &bar;
        } else if (pc_replay_bar_hires(t.px.data(), t.w, w, h, bar.px, bar.w, bar.h)) {
            g_port_image = &bar;
        } else {
            bar.version = was_version;
        }
        pc_replay_bar_retouch(t.px.data(), t.w);
    }
    // the picture in the colour texture or in the brightness pass's (with the alpha of the game's own texel), and the colour passes
    // blank: they add or take away their texels' colour, so nothing; only when the frame has its picture, or the disc's every pass
    static ReplacementImage hd_frame, hd_blank;
    if (hd_kind == MOVIE_HD_PICTURE && movie_hd_pixels(hd_frame.px, hd_frame.w, hd_frame.h, (u8)(t.px[0] >> 24))) g_port_image = &hd_frame;
    if (hd_kind == MOVIE_HD_BLANK && movie_hd_ready()) {
        hd_blank.w = w, hd_blank.h = h;
        hd_blank.px.assign((size_t)w * h, t.px[0] & 0xFF000000u);
        g_port_image = &hd_blank;
    }
    g_built_min_a = -1;
    replace_texture(t, (const char *)host(info + 8), px, bytes, pal, pal_bytes, w, h);
    g_port_image = nullptr;
    t.glyphs = !strncmp((const char *)host(info + 8), "FONT_", 5) || !strcmp((const char *)host(info + 8), "BUTTONSOUT");
    if (g_built_min_a >= 0) {               // a larger picture: known as it was laid out (BuiltPicture)
        t.min_a = (uint8_t)g_built_min_a;
    } else {    // the least alpha of what goes to the GPU, every level (a filter, the card's or the GS's, never goes under it): with it the
        // renderer leaves out the alpha test where it can never fail (native_frame_clips)
        u32 least = 255;
        for (const u32 v : t.px) least = std::min(least, v >> 24);
        t.min_a = t.px.empty() ? 0 : (uint8_t)least;
    }
    {   // the pixels go with the frame; the next decoding of this texture starts from an empty px
        NativeTexUpload up;
        up.tex = &t;
        up.px.swap(t.px);
        up.shared = std::move(t.shared);    // (build 49)
        up.w = t.w, up.h = t.h, up.levels = t.levels;
        up.repeat_s = t.repeat_s, up.repeat_t = t.repeat_t, up.mag_linear = t.mag_linear, up.min_linear = t.min_linear, up.mip_linear = t.mip_linear;
        g_uploads.push_back(std::move(up));
        std::lock_guard<std::mutex> hold(g_native_tex_mutex);
        t.loaded = true;
    }
    g_decoded++;
    return &t;
}

// ---- the water's flipbooks mixed between their pictures (issue 91, 2026-12-21, the user's "делай флаги и воду") -----------------
// UpdateTextureAnimations (0x1abd60, src/UpdateTextureAnimations__Fv.cpp), once a frame: a TextureAnim's frame is int(fps * time) %
// NumFrames, the time the world's clock (gp-19564) or the real one (TimeBase 1, gp-19600) in 60ths of a second, fps TweakFPS's if it is
// set; when the frame changes, each of the anim's N TextureInfos gets the image and palette of the entry (i + frame) % N. So the water
// went from one picture to the next 15 or 20 times a second (a creek bed 6) at any frame rate: on a world of 60 steps it stood still
// three steps out of four. Here a TextureInfo of the four water anims (WATER, WATERC, LAPPING, CREEKBED; the lights, the signs and the
// rotor blink, and blink as they did) is drawn as the picture it has mixed with the one it gets next (entry (i + frame + 1) % N) by where
// the clock is between the two: both decoded through this TextureInfo, as the game's next frame would be, and mixed texel by texel in
// every level. The clock counts 60ths, so the mix has few values (at 15 a second the quarters): each is made once and stays on the GPU
// as any texture does, known by the two images, their sums and the part. The part is the clock's own, worked out in whole numbers:
// where the game's frame is a step behind it (its float product just under a whole number), the mix is all the next picture, which the
// game shows a step later. A replacement in data\replace for the picture: the game's way, unmixed. Options > Advanced > Track Animations
// (hp2.ini track_animations): Advanced 1, Default 0.
static const u32 kGp = 0x3358f0;
struct WaterOf {
    u32 anim, i;                            // the TextureAnim, and the TextureInfo's place among its entries
};
static std::unordered_map<u32, WaterOf> g_water_of;
static u32 g_water_frame = ~0u;
struct WaterKey {
    u32 a, pa, b, pb, sa, sb, part;
    bool operator==(const WaterKey &o) const { return !memcmp(this, &o, sizeof *this); }
};
struct WaterKeyHash {
    size_t operator()(const WaterKey &k) const
    {
        u64 h = 0xcbf29ce484222325ull;
        for (const u32 v : {k.a, k.pa, k.b, k.pb, k.sa, k.sb, k.part}) h = (h ^ v) * 0x100000001b3ull;
        return (size_t)h;
    }
};
static std::unordered_map<WaterKey, NativeTexture, WaterKeyHash> g_water_mixes;

// the water anims' TextureInfos, from TextureAnimPackList (gp-19136) as it is this frame
static void water_map(u32 frame)
{
    if (g_water_frame == frame) return;
    g_water_frame = frame;
    g_water_of.clear();
    const u32 head = kGp - 19136;
    u32 pack = LW(head);
    for (int n = 0; pack && pack != head && n < 256; pack = LW(pack), n++) {
        const u32 anims = LW(pack + 8);
        const s32 count = (s32)LW(pack + 16);
        if (!anims || count <= 0 || count > 1024) continue;
        for (s32 a = 0; a < count; a++) {
            const u32 anim = anims + (u32)a * 52;
            char name[25];
            memcpy(name, host(anim), 24);
            name[24] = 0;
            if (strcmp(name, "WATER") && strcmp(name, "WATERC") && strcmp(name, "LAPPING") && strcmp(name, "CREEKBED")) continue;
            const s32 frames = (s32)LW(anim + 28);
            const u32 table = LW(anim + 40);
            if (frames < 2 || frames > 256 || !table) continue;
            for (s32 i = 0; i < frames; i++)
                if (const u32 ti = LW(table + (u32)i * 16 + 4)) g_water_of[ti] = {anim, (u32)i};
        }
    }
}

static NativeTexture *water_mix(u32 info, u32 frame, NativeTexture *now)
{
    if (!info || now->upscaled || !now->w || now->levels < 1) return nullptr;
    water_map(frame);
    if (g_water_of.empty()) return nullptr;
    const auto it = g_water_of.find(info);
    if (it == g_water_of.end()) return nullptr;
    const u32 anim = it->second.anim, i = it->second.i;
    if (!LW(anim + 44)) return nullptr;     // (Valid: the game does not turn it)
    const s32 frames = (s32)LW(anim + 28), shown = (s32)LW(anim + 48);
    const u32 table = LW(anim + 40);
    s32 fps = (s32)LW(kGp - 19128);         // TweakFPS
    if (!fps) fps = (s32)LW(anim + 32);
    const s32 clock = (s32)LW(kGp - (LW(anim + 36) == 1 ? 19600u : 19564u));
    if (fps <= 0 || fps > 600 || clock < 0 || shown < 0 || shown >= frames) return nullptr;
    const u64 sixtieths = (u64)fps * (u64)clock;
    const u32 rem = (u32)(sixtieths % 60);
    const s32 ahead = (s32)((sixtieths / 60 + (u64)frames - (u64)shown) % (u64)frames);
    u32 part;                               // 60ths of the way to the next picture
    if (ahead == 0) part = rem;
    else if (ahead == 1 && rem == 0) part = 60;
    else return nullptr;
    if (!part) return nullptr;
    // the picture it has must be the entry the game's frame gives it, and the next one the entry after
    const u32 at = (i + (u32)shown) % (u32)frames, next = (at + 1) % (u32)frames;
    const u32 a = LW(info + 0x90), pa = LW(info + 0x94);
    if (a != LW(table + at * 16 + 8) || pa != LW(table + at * 16 + 12)) return nullptr;
    const u32 b = LW(table + next * 16 + 8), pb = LW(table + next * 16 + 12);
    const int bpp = LB(info + 0x28), w = LH(info + 0x24), h = LH(info + 0x26);
    if (!b || (bpp != 32 && !pb) || (b == a && pb == pa) || w != now->image_w || h != now->image_h) return nullptr;
    const size_t bytes = (size_t)w * h * bpp / 8, pal_bytes = bpp == 8 ? 1024 : bpp == 4 ? 64 : 0;
    const u32 sb = raw_sum_of(info, host(b), bytes, pal_bytes ? host(pb) : nullptr, pal_bytes);
    NativeTexture &m = g_water_mixes[WaterKey{a, pa, b, pb, now->sum, sb, part}];
    bool on_gpu;
    {
        std::lock_guard<std::mutex> hold(g_native_tex_mutex);
        m.frame = frame;
        on_gpu = m.loaded;
    }
    if (on_gpu && m.w) return &m;
    Phase timed(PH_TEXTURES);
    const int levels = now->levels, tw = now->w, th = now->h;
    size_t texels = 0;
    for (int l = 0; l < levels; l++) {
        const int lw = tw >> l, lh = th >> l;
        texels += (size_t)(lw ? lw : 1) * (lh ? lh : 1);
    }
    static std::vector<u32> other;
    m.px.resize(texels);
    other.resize(texels);
    decode_levels(m.px.data(), info, levels, tw, th, w, h, host(a), pal_bytes ? host(pa) : nullptr, bpp);
    decode_levels(other.data(), info, levels, tw, th, w, h, host(b), pal_bytes ? host(pb) : nullptr, bpp);
    const u32 wb = part * 256 / 60, wa = 256 - wb;
    u32 least = 255;
    for (size_t k = 0; k < texels; k++) {
        const u32 x = m.px[k], y = other[k];
        u32 v = 0;
        for (int sh = 0; sh < 32; sh += 8) v |= (((x >> sh & 255) * wa + (y >> sh & 255) * wb + 128) >> 8) << sh;
        m.px[k] = v;
        least = std::min(least, v >> 24);
    }
    m.w = tw, m.h = th, m.image_w = w, m.image_h = h, m.levels = levels;
    m.repeat_s = now->repeat_s, m.repeat_t = now->repeat_t;
    m.mag_linear = now->mag_linear, m.min_linear = now->min_linear, m.mip_linear = now->mip_linear;
    m.sum = now->sum ^ sb * 0x9e3779b1u ^ part;
    m.upscaled = false;
    m.glyphs = false;
    m.shared.reset();
    m.min_a = texels ? (uint8_t)least : 0;
    snprintf(m.name, sizeof m.name, "%s", (const char *)host(info + 8));
    static bool told;
    if (!told) {
        told = true;
        fprintf(stderr, "water: %s mixed with its next picture, %u 60ths of the way\n", m.name, part);
    }
    NativeTexUpload up;
    up.tex = &m;
    up.px.swap(m.px);
    up.w = m.w, up.h = m.h, up.levels = m.levels;
    up.repeat_s = m.repeat_s, up.repeat_t = m.repeat_t, up.mag_linear = m.mag_linear, up.min_linear = m.min_linear, up.mip_linear = m.mip_linear;
    g_uploads.push_back(std::move(up));
    {
        std::lock_guard<std::mutex> hold(g_native_tex_mutex);
        m.loaded = true;
    }
    g_decoded++;
    return &m;
}
