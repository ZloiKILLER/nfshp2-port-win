// Where the 2D goes on a picture wider than 4:3: the gauges by the edges, texts whole, the menus' own rules. As it was up to
// 0.18 (recomp/runtime/native.cpp then), so everything is placed as before. The numbers are the
// game's: 512 x 448 for the whole screen. flat.cpp gives it every square drawn and reads the places back.
#include "game/wide.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "game/game.h"
#include "game/old_file.h"

static struct {
    std::vector<NativeVertex> vertices;
    bool wide = false;
} g_frame;
static u32 g_texture, g_prev_texture, g_target_ptr;
static bool dumping() { return false; }

static const u32 kCarSelectScreen = 0xb5074ab4;
// (and by the same rules the two players' car select, 0x18dc8e52 the upper half and 0x18dc8e53 the lower, its two showrooms widened;
// the user, 2026-11-27, "as on one player", then his variant 2: names and specs by the left edge, the cars in the middle)
static const u32 kCarSelect2P = 0x18dc8e52, kCarSelectOther = 0x18dc8e53;
static bool g_carsel_2p;
static bool g_carsel_now;
// The track select screen (SELECT_TRACK, 0x15417b53) by the car select's rules (the user, 2026-11-27, the menus' second group: the
// track's picture as on 4:3 in the middle, the track's figures by the left edge, the time of day and the rows by the right one):
// pcmenu.cpp, tracksel_parts. Its lap window and its "locked" window slide in as the car select's windows do (the same fractions).
static const u32 kTrackSelectScreen = 0x15417b53;
static bool g_tracksel_now;
// The main menu (NEW_MAIN_MENU, 0xae0f8aa1), the second (the user, 2026-11-27: "the video's place and size stay as they are; only
// the squares are drawn wider"; his answers: the grid's dark fade by the screen's edge, the running line cut at 4:3, the top bar and
// its red line across the screen). Everything of it stays where 4:3 has it and is cut at the 4:3 block's edges (a row sliding in
// from the right, the running line's text coming in, the panel's bars that run past 640), but for the background: the grid
// (native.frag), the two car blueprints that fade one into the other (their black goes on past their edges), and what runs from
// edge to edge (the fade, the shadows, the top bar and its line), which runs across the wide screen (unstretch_2d).
// Since the same day every screen with the main menu's background by its rules (pcmenu.cpp, pc_wide_menu: the modes, Race Setup,
// Challenge, Options and its screens, the gamepad's, the jukebox, the credits, the port's pages), and a window over one of them
// (pc_popup_screen, a question over the screen) keeps it wide, the window in the middle (the user: "all the other screens the same").
static bool g_wide_menu_now;
// The picture of the frame last made is wide (g_frame.wide): the box it is shown in is the race's wider one (native_vk.cpp,
// blit_to_window), and the menus' pointer is read in the same box (window.cpp, window_mouse)
static std::atomic<bool> g_frame_wide_now;
bool native_frame_wide() { return g_frame_wide_now; }
// The title screen (TITLE_SCREEN, 0xb5761d00), the third (the user, 2026-11-27: "upscale this screen and make it wide as the
// others"), while it waits for a button (pc_title_waiting: not its logos and films). Its picture, LOADING (the logo with its lights,
// the grey line above and the orange one below, 512x184 drawn 0..640, the game's own), keeps its
// 4:3 size in the middle, and past its edges its edge columns go on (no repeat): the lines run to the screen's edges, bright on
// the left and dim on the right as the picture has them. The bar under it (TOP_BORDER, edge to edge) runs across; the texts stay
// in the middle as 4:3 has them. The rules are the main menu's (unstretch_2d).
// The loading screen (pcmenu.cpp, pc_loading_screen) by the same (the user, 2026-12-01: "we forgot to adapt the loading screen to 16:9
// and the other sizes"): the same picture, LOADING, and under it a bar from edge to edge with LOADING... in the middle.
static const u32 kTitleScreen = 0xb5761d00;
static bool g_title_now;
static bool grid_texture() { return g_texture && !strcmp((const char *)host(g_texture + 8), "GRID"); }
// (the background's moving picture: the blueprints; on the event tree the same objects show the cars' logos, CARLOGO_*)
static bool blueprint_texture()
{
    if (!g_texture) return false;
    const char *n = (const char *)host(g_texture + 8);
    return !strncmp(n, "GRID_BLUEPRINT", 14) || !strncmp(n, "CARLOGO_", 8);
}
static bool title_texture()
{
    if (!g_texture) return false;
    const char *n = (const char *)host(g_texture + 8);
    return !strcmp(n, "LOADING") || !strcmp(n, "LOADING_FR");
}
// ---- the wide race ---------------------------------------------------------------------------
// The 3D is widened by the game's own view (HOOK_CreateViewMatricies): the target keeps its 512 pixels across, and the picture
// shows them wider, so what the game places in those pixels in 2D would come out stretched. So 2D is narrowed again, as a whole:
// the HUD's panels keep to the screen's left and right edges, the rest to its middle, nothing changes shape.
// The race's aspect for the frame being made: the setting's, no wider than the window (pc_aspect). Taken once a frame, as the last one is
// handed over: the window goes fullscreen and back on its own thread, and a frame's lists and its picture must have one aspect.
static int g_aspect_now = -1;
int native_aspect()
{
    if (g_aspect_now < 0) g_aspect_now = pc_aspect();
    return g_aspect_now;
}

float native_narrow()
{
    static const bool exact = getenv("HP2_NATIVEEXACT") != nullptr;
    if (exact) return 1.0f;
    // any shape wider than 4:3 (2026-11-17: 21:9, 32:9 and the rest; it was 16:10 and 16:9 alone)
    const int aspect = native_aspect();
    return aspect > 13334 ? (4.0f / 3.0f) / ((float)aspect * 0.0001f) : 1.0f;
}

struct StripSpan {
    float x0, x1, whole;                                    // whole: the middle of the line of text the span is part of
};
static std::unordered_map<u32, std::vector<StripSpan>> g_packet_spans;
static std::vector<StripSpan> g_strip_spans;
struct HudWho {
    u64 group;
    u32 index;
    float x;                                // the object's own place across as its strip was rendered (FlailerObjectChunk +48)
    u32 mark;                               // of the track map: which of its marks; 0: the map itself
};
static std::unordered_map<u32, HudWho> g_packet_who;
static u64 g_hud_group;                     // whose packets are being made now; 0: nobody's
static u32 g_hud_index, g_hud_mark;
static float g_hud_x;
static int g_hud_strips;                    // FlailerStrip::Render inside itself (a chained strip)
static std::unordered_map<u32, u32> g_hud_times;        // a Flailer object's strips rendered this frame so far
static inline u64 hud_group(u32 kind, u32 who, u32 time) { return ((u64)kind << 60) ^ ((u64)time << 32) ^ who; }
// The 2D of a wide frame. The game lays it out for 4:3; on a wider picture every piece is narrowed by the same factor, and what matters is
// where: the HUD's left part keeps to the left edge, its right part to the right edge, the middle (the mirror and its lights, 160..351, and
// the messages) to the middle. A piece is placed by the middle of the line it belongs to, never by its own: letters of one line placed one
// by one come apart where the line crosses from one part to the next ("Led          a lap").
//
// The lines are found from what was drawn, at the frame's end (resolve_wide_2d), not from the game's objects: a message that slides or grows
// in is drawn by its animation, outside the objects' own lists, and the lines made from those lists (find_lines) never saw it. Until then the
// layer's quads are only written down.
struct Wide2D {
    u32 first, count;                                       // into g_frame.vertices
    float x0, x1, y0, y1, ox;                               // x without the target's offset
    u32 packet, mark;                                       // the packet (its strip's spans), and what the quad shows: its texture and corner
    bool edges;
    bool block;                                             // the HUD's, with HUD Scale at 4:3: the middle's place, whatever it is
    u64 who;                                                // the game's object that drew it (g_packet_who's group), 0: none known
    u32 tex;                                                // its TextureInfo (for the log's names)
};
static std::vector<Wide2D> g_wide_2d;
// The developers' readout (the Debug menu's frame rates, the car's place, the distance: "C: 79fps", "G: 4934fps", "0.215 km") is
// the screen's printf: FlailerRenderManager::RenderScreenPrintf (0x146190) renders the text objects of a screen of its own
// (0xd1d43ff1) while any were printed this frame. On a wide picture its lines keep to the picture's left edge whatever else is
// up: with the pause menu over the race the 2D is narrowed to the middle as a whole, and the readout stood in the menu's rows
// (the user's picture, 2026-11-24: "can the debug data go by the edges of the aspect in use too, so that they are at the edge").
// The packets made inside that call are marked by their address, as the HUD's owners are (g_packet_who).
static bool g_printf_now;
static std::unordered_map<u32, bool> g_packet_edge;

// A 2D packet's tags by its data's address, as each EDMA_DIRECT packet gets them when it is handed to a list (HOOK_AddData): the
// FlailerStrip's spans, whose HUD object it is, a debug print's edge. direct_rules reads them by the same address.
static void tag_2d(u32 key)
{
    if (!g_strip_spans.empty()) g_packet_spans[key] = g_strip_spans;
    if (g_hud_group) g_packet_who[key] = {g_hud_group, g_hud_index++, g_hud_x, g_hud_mark};
    if (g_printf_now) g_packet_edge[key] = true;
}

// The part of the picture a HUD object is put by, known from the layout itself (the user, 2026-11-26, after two evenings of
// pieces put by what happened to be drawn near them: "why not settle it at the root?", and of the ways offered: "B"). The
// HUD is Flailer objects of a file, each at a place the layout gives it; tools/recomp/make_hud_anchors.py works out from that
// file which part of a wide picture each belongs to (by the middle of its box, with the few the numbers do not say right
// named there; drawn for the user's eye at 16:9, 21:9 and 32:9 before it was built), pcmenu.cpp gives every object of a loaded
// screen its part, and a quad of such an object is put here at once, by that part and nothing else: it keeps it for as long
// as it lives, whatever is drawn beside it, so there is nothing to jump.
//
// The game moves its objects: an animation writes the object's own place and size frame by frame (HudAnimator::DoAnimation,
// 0x23b788: +48, +52, +56, +60), and plain code puts some where the layout does not have them at all (the user, the same
// day: "can you see by the code how the elements' animations go, and write it all into the anchors?"). By the code: a
// pursuit's star comes from 300 to the left of its place, four times its size (UpdatePursuitMeter, 0x17c380); a score's
// words stand at 530, 236 and leave by 90, -100 (StartScore), on the two players' screens as well, where the layout has
// them in the middle; the place number's and the speed's second copies grow or drop from where the first stands; the
// wrong way sign shows at 258 and parks 105, 95 or 240 to the left (HudStartWrongWay, 0x17c888); a gauge's needle and
// backing, which the layout keeps off the screen at the left, are put on the car's own gauge (SetHudFeatures); the marks
// of the cars behind run from 120 to 520 (DrawTracker, 0x17c278). So an object's number is its part's and what the
// parts' blend (hud_blend: the same places as a moving line's, wide_place) changes by between where the layout has it and
// where it is now, the object's own place read as its strip is rendered. Standing where the layout has it, that is the
// part itself; moved inside one part, still the part; taken from the middle to a side, it goes there evenly with the
// way; put by code in another part, it is in that part. One number for all the object's quads, and no step in it
// anywhere. Two kinds the table names apart: one that keeps its part wherever it is (the marks of the cars behind), one
// with two places and a part for each (the wrong way sign: the middle where it shows, the left where it parks).
// What has no part (drawn outside the Flailer's strips: the mirror, the track's map; the screens that are no HUD) goes the
// old way, by the lines of each frame (resolve_wide_2d). hp2.ini's hud_anchors=0: everything the old way.
static std::unordered_map<u32, NativeHudPart> g_hud_part;
void native_hud_part(uint32_t object, const NativeHudPart *part)
{
    if (!object || !part) g_hud_part.clear();
    else g_hud_part[object] = *part;
}
// the menus' own (the car select pilot): a Flailer object's part, as native_menu_part was told (pcmenu.cpp)
static std::unordered_map<u32, float> g_menu_part;
// A text's span on the screen, its letters together: the game draws a text's letters a few at a time, so one draw's middle is not
// the text's. Each frame gathers every placed object's (parts 3 and 4) from its draws, as the game gives them, and the next frame
// places it by that (a text that does not move: the car select's windows).
// (and its part, and how high it is: the selection's flash finds by them the text it copies)
struct MenuSpan {
    float x0, x1, y0, y1, part;
};
static std::unordered_map<u32, MenuSpan> g_span_now, g_span_last;
static std::unordered_map<u32, float> g_anchor_now;           // a text's left end this frame: its first draw's
void native_menu_part(uint32_t object, float k)
{
    if (!object) g_menu_part.clear();
    else g_menu_part[object] = k;
}
static std::unordered_map<u32, u32> g_icon_colour;            // native_icon_colour
void native_icon_colour(uint32_t object, uint32_t rgba)
{
    if (!object) g_icon_colour.clear();
    else if (rgba) g_icon_colour[object] = rgba;
    else g_icon_colour.erase(object);
}
float native_menu_part_of(uint32_t object)
{
    const auto known = g_menu_part.find(object);
    return known != g_menu_part.end() ? known->second : -1.0f;
}

// the parts' numbers blended, by a middle in the layout's 640: 0 to the left of 147.5, 0.5 from 227.5 to 400, 1 past 480
static float hud_blend(float m)
{
    return m < 147.5f ? 0.0f : m < 227.5f ? (m - 147.5f) / 160.0f : m <= 400.0f ? 0.5f : m <= 480.0f ? 0.5f + (m - 400.0f) / 160.0f : 1.0f;
}

// Where the 2D's objects were drawn on a wide picture, for the pointer (pcmenu.cpp, drawn_x). The zones the mouse reads (a hint,
// a row, a value's arrow, a question's button) were worked out from the object's place by the rules of the edges alone (parts 0
// and 1): the car and track selects' windows (their texts keep their left ends at the game's fraction of the screen), the
// questions' buttons (no rule at all) and whatever the lines placed (resolve_wide_2d) were read at their 4:3 places. The more
// the picture's width, the further from what is drawn: on 16:9 a zone still caught its button by its slack, on 21:9 and wider
// it missed (the user, 2026-12-11: "the touch zones of the buttons in the menus and the races, wider than 16:9, do not match
// where the buttons are"; issue 67). So each object's left end is taken as the game drew it and again where the picture put it,
// once the frame's 2D is placed, and the zone goes by as much: in the pointer's numbers (window.cpp, window_mouse: 256 + (x -
// 256) / f across the wide picture) a narrowed piece has its 4:3 size, so one shift holds for all of the object. The first piece
// of an object in a frame speaks for it (one text drawn in several places, a list's rows, is placed alike).
struct DrawnPiece {
    u32 object, first, n;
    float ox, lo;                           // the target's origin; the left end as the game drew it
};
static std::vector<DrawnPiece> g_drawn_pieces;
static std::unordered_map<u32, float> g_drawn_shift;        // the last frame's: the object's shift in the pointer's numbers
bool native_drawn_shift(uint32_t object, float &dx)
{
    const auto it = g_drawn_shift.find(object);
    if (it == g_drawn_shift.end()) return false;
    dx = it->second;
    return true;
}
static void drawn_shifts_end()
{
    g_drawn_shift.clear();
    const float f = native_narrow();
    if (f < 1.0f)
        for (const DrawnPiece &p : g_drawn_pieces) {
            if ((size_t)p.first + p.n > g_frame.vertices.size()) continue;
            float lo = 1e9f;
            for (u32 i = 0; i < p.n; i++) lo = std::min(lo, g_frame.vertices[p.first + i].x - p.ox);
            g_drawn_shift.try_emplace(p.object, 256.0f + (lo - 256.0f) / f - p.lo);
        }
    g_drawn_pieces.clear();
}

// Options > HUD > HUD Scale at 4:3 (g_cfg.hud_43; the release repo's issue #68, the user, 2026-12-24): the race's HUD is one block in
// the middle of a wide picture, every part where a 4:3 picture has it. Its parts all take the middle's place (0.5), and what runs off
// the block's sides is cut there, as a 4:3 screen's own edges cut it: the gauges the layout keeps off the screen, a message on its way
// in or out. What lies across the whole picture (a fade, a letterbox, a backdrop) stays across it. A piece's s is cut with its x; a
// turned piece (a needle) over the edge, whose picture does not go with x alone, is left whole.
static void cut_to_block(NativeVertex *v, size_t n, float ox, float f)
{
    const float lo = ox + 256.0f - 256.0f * f, hi = ox + 256.0f + 256.0f * f;
    float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
    for (size_t i = 1; i < n; i++) {
        if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
        if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
    }
    if ((x0 >= lo && x1 <= hi) || x1 - x0 < 0.001f) return;
    if (x1 > lo && x0 < hi)
        for (size_t i = 0; i < n; i++)
            if (v[i].x - x0 > 0.01f && x1 - v[i].x > 0.01f) return;
    const float per_x = (s1 - s0) / (x1 - x0);
    for (size_t i = 0; i < n; i++) {
        const float cut = std::clamp(v[i].x, lo, hi);
        v[i].s += (cut - v[i].x) * per_x;
        v[i].x = cut;
    }
}

static float wide_place(float m, bool edges, bool moving, float f);
static void unstretch_2d(u32 first, u32 data, float ox)
{
    float f = native_narrow();
    u32 id = LW(g_target_ptr);
    if (id == 7 || id >= 8) return;
    size_t n = g_frame.vertices.size() - first;
    if (!n) return;
    bool layer = id == 0 || id == 3;
    if (g_carsel_2p) {                      // (which targets the two players' car select draws its 2D into: said once each)
        static u32 told;
        if (!(told & (1u << (id & 31)))) told |= 1u << (id & 31), fprintf(g_hle_log, "native: the two players' car select draws 2D into target %u%c", id, 10);
    }
    u32 radial = LW(g_pc_ctx->r[28].w[0] - 25124);          // pTextureInfoRadialBlur
    if (!layer && g_texture && (g_texture == radial || g_texture == g_prev_texture)) return;    // the whole view, cut in four
    const bool hud = pc_hud_up(), print = g_packet_edge.count(data) != 0;
    const bool edges = hud || print || g_carsel_now || g_tracksel_now;
    const bool block = hud && !print && g_cfg.hud_43;       // (the developers' readout keeps to the picture's edge)
    const auto owner = g_packet_who.find(data);
    const u64 who = owner != g_packet_who.end() ? owner->second.group : 0;
    if (layer && who >> 60 == 1) {          // a Flailer object's: its left end before the wide picture moves it (drawn_shifts_end)
        float lo = 1e9f;
        for (size_t i = 0; i < n; i++) lo = std::min(lo, g_frame.vertices[first + i].x - ox);
        g_drawn_pieces.push_back({(u32)who, first, (u32)n, ox, lo});
    }
    // The song's window (the jukebox's chyron, GLOBALB 0x54987eb2: part 9, pcmenu.cpp chyron_parts) in the menus: by the left edge
    // at its 4:3 margin and size, raised above the hints' row (on 4:3 it covers Help for its 5 s). Shown and hidden as the game
    // does it (the user, 2026-11-27: "the song's window by the edge on every aspect"; 2026-11-28, after a slide in and out: "take
    // the animation off altogether, the game's own behaviour, only keep it by the side"). Over a race as well: the screens shown
    // there (the starting grid, the pause menu, the results) left it in the 4:3 block, over their Next hint (the user, 2026-12-11:
    // "the songs' window on loading a race does not go to its place as on the other screens"). Raised only where a screen's hints
    // are (pc_song_window_raised); while driving, counting down and in a replay it keeps the game's height, by the left edge, or
    // stands over the track map where that is in the lower corner (pc_song_window_over_map). With HUD Scale at 4:3 it is by the
    // left edge of the HUD's block for the whole of a race.
    if (layer && who >> 60 == 1)
        if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end() && known->second > 8.5f) {
            const bool hints = pc_song_window_raised();
            const float raise = (hints ? 36.0f : pc_song_window_over_map()) * (float)(s32)LW(g_target_ptr + 0x20) / 480.0f;     // 36 of 480, above the hints' row
            const float left = g_cfg.hud_43 && pc_racing() ? 256.0f * (1.0f - f) : 0.0f;
            for (size_t i = 0; i < n; i++) {
                NativeVertex &v = g_frame.vertices[first + i];
                v.x = ox + (v.x - ox) * f + left;
                v.y -= raise;
            }
            return;
        }
    // The car select's grid: not narrowed, not stretched. Its quads keep their places across the whole wide picture, and their
    // texture's s is spread about the middle by as much, so the cells stay square and more of them reach the sides (native.frag
    // draws the lines, so past the texture's own edge there is grid as well). A quad's s goes linearly with its x; that line is
    // spread about x = 256, the 4:3 middle, so a grid of several quads stays one grid.
    // The wide menus (g_wide_menu_now: the main menu and the screens with its background): their own rules, whole. The title screen (g_title_now) by the same.
    if (layer && (g_wide_menu_now || g_title_now)) {
        const float lo = ox + 256.0f - 256.0f * f, hi = ox + 256.0f + 256.0f * f;     // the 4:3 block, in the target's numbers
        float menu_part = -1.0f;
        if (who >> 60 == 1)
            if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end()) menu_part = known->second;
        const bool spread = g_title_now ? title_texture() : grid_texture(), blueprint = !g_title_now && blueprint_texture();
        size_t group = n % 6 ? n : 6;
        for (size_t at = 0; at < n; at += group) {
            NativeVertex *v = &g_frame.vertices[first + at];
            float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
            for (size_t i = 1; i < group; i++) {
                if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
                if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
            }
            if (x1 - x0 < 0.01f) continue;
            const float per_x = (s1 - s0) / (x1 - x0);
            // The grid: across the screen, its s spread about the screen's middle (the cells square, more of them at the sides).
            // A blueprint, which the game moves every frame (tGlobalBackgroundAnimation::Tick, 0x249ae8: SetCenter along a cubic
            // from x 160..165 to 300..400 of 640, in 50 s, 47.6 by ps2.cpp): its quad where the game put it, as the wide screen stretches
            // it, and its s spread about the quad's own middle: the picture keeps its 4:3 size and its middle goes where the game's
            // goes, so its path runs over the whole wide screen (on 16:9 its right edge stops short of the screen's). Past its own
            // edges, its black (no repeat: set_draw_state). The user, 2026-11-27: tried "as 4:3" twice, then a path stretched to
            // the right edge (a jump in the middle of the screen), then "back from the left edge as the game means it".
            if (spread || blueprint) {
                const float s_mid = blueprint ? (s0 + s1) * 0.5f : s0 + (256.0f + ox - x0) * per_x;
                for (size_t i = 0; i < group; i++) v[i].s = s_mid + (v[i].s - s_mid) / f;
                continue;
            }
            if (x0 - ox <= 0.5f && x1 - ox >= 511.5f) continue;         // edge to edge: across the wide screen as well
            // by an edge of the screen, as its object's part says (the Help hint, the logo: pcmenu.cpp, mainmenu_parts), uncut
            if (menu_part >= 0.0f && menu_part <= 1.0f) {
                for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox) * f + menu_part * 512.0f * (1.0f - f);
                continue;
            }
            // the rest: in the middle as 4:3 has it, and cut at the block's edges (its s cut with it: a sprite's s goes with its x)
            const float per_narrow = per_x / f;
            for (size_t i = 0; i < group; i++) {
                const float x = ox + 256.0f + (v[i].x - ox - 256.0f) * f;
                const float cut = x < lo ? lo : x > hi ? hi : x;
                v[i].s += (cut - x) * per_narrow;
                v[i].x = cut;
            }
        }
        return;
    }
    if (layer && (g_carsel_now || g_tracksel_now) && grid_texture()) {
        size_t group = n % 6 ? n : 6;
        for (size_t at = 0; at < n; at += group) {
            NativeVertex *v = &g_frame.vertices[first + at];
            float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
            for (size_t i = 1; i < group; i++) {
                if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
                if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
            }
            if (x1 - x0 < 0.5f) continue;
            const float per_x = (s1 - s0) / (x1 - x0), s_mid = s0 + (256.0f + ox - x0) * per_x;
            for (size_t i = 0; i < group; i++) v[i].s = s_mid + (v[i].s - s_mid) / f;
        }
        return;
    }
    // (the object's part, if the layout's table has one for it: a Flailer object's strip, with the HUD up)
    float part = -1.0f;
    if (layer && edges && who >> 60 == 1 && g_cfg.hud_anchors && !g_hud_part.empty())
        if (const auto known = g_hud_part.find((u32)who); known != g_hud_part.end()) {
            const NativeHudPart &p = known->second;
            const float x = owner->second.x;
            part = p.k;
            if (p.kind == 2 && p.ax != p.bx) {
                const float t = (x - p.ax) / (p.bx - p.ax);
                part = p.ak + (p.bk - p.ak) * (t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t);
            } else if (p.kind == 0 && std::fabs(x - p.x) > 0.01f) {
                part = p.k + hud_blend(p.mid + x - p.x) - hud_blend(p.mid);
                part = part < 0.0f ? 0.0f : part > 1.0f ? 1.0f : part;
            }
            if (block) part = 0.5f;
        }
    if (part < 0.0f && layer && (g_carsel_now || g_tracksel_now) && who >> 60 == 1)
        if (const auto known = g_menu_part.find((u32)who); known != g_menu_part.end()) part = known->second;
    // The car select's windows (pcmenu.cpp, carsel_parts: the transmission's and the handling's choice). The user, 2026-11-27, on
    // his pictures, after "across the whole width" and "10% off at each side, the title in the middle": "as 4:3 has them, in the
    // same proportion, sliding in from the right; the empty part from the screen's left edge to the window's the same per cent".
    // So the window's bands (part 2) keep the game's numbers: on the wide picture they are the same fractions of the screen as on
    // 4:3 (the window from 86 of 640, 13.4%, past the right edge, coming in from the right as the game moves it). Its texts, the
    // title (part 3) and the choices (part 4), keep their left ends at the game's fraction and their letters at the 4:3 size:
    // narrowed by f about their left end, which is where their first letters are drawn (a text comes a few letters a draw). The
    // selection's flash (part 5), the chosen row's copy the game blows up about the row's middle (ScaleAboutCenter moves its left
    // end), is narrowed about its row's left end: its row is the choice with the nearest middle, so it stays over it.
    float anchor = 0.0f;
    if (part >= 0.0f && n && who >> 60 == 1 && (g_carsel_now || g_tracksel_now)) {
        const NativeVertex *w = &g_frame.vertices[first];
        float a = w[0].x, b = a, ya = w[0].y, yb = ya;
        for (size_t i = 1; i < n; i++)
            a = std::min(a, w[i].x), b = std::max(b, w[i].x), ya = std::min(ya, w[i].y), yb = std::max(yb, w[i].y);
        a -= ox, b -= ox;
        auto now = g_span_now.try_emplace((u32)who, MenuSpan{a, b, ya, yb, part}).first;
        MenuSpan &sp = now->second;
        sp.x0 = std::min(sp.x0, a), sp.x1 = std::max(sp.x1, b), sp.y0 = std::min(sp.y0, ya), sp.y1 = std::max(sp.y1, yb);
        anchor = g_anchor_now.try_emplace((u32)who, a).first->second;
        // The selection's flash (part 5): the copy of the chosen row the game blows up about the row's middle, on whichever row is
        // chosen (a choice of a window, a row by the right edge, the lap count). It is placed as the text it copies: the text whose
        // middle, as the game draws it, is nearest the flash's (last frame's spans: across and, twice as much, up and down).
        if (part > 4.5f && part < 5.5f) {
            const auto own = g_span_last.find((u32)who);
            const float mx = own != g_span_last.end() ? (own->second.x0 + own->second.x1) * 0.5f : (a + b) * 0.5f;
            const float my = own != g_span_last.end() ? (own->second.y0 + own->second.y1) * 0.5f : (ya + yb) * 0.5f;
            float best = 1e9f;
            part = 0.5f;
            for (const auto &[obj, cs] : g_span_last) {
                if (obj == (u32)who || cs.part < 0.0f || (cs.part > 1.5f && cs.part < 2.5f) || cs.part > 4.5f) continue;
                const float d = std::fabs((cs.x0 + cs.x1) * 0.5f - mx) + 2.0f * std::fabs((cs.y0 + cs.y1) * 0.5f - my);
                if (d >= best) continue;
                best = d;
                part = cs.part;
                const auto drawn = g_anchor_now.find(obj);
                anchor = drawn != g_anchor_now.end() ? drawn->second : cs.x0;
            }
        }
    }
    size_t group = n % 6 ? n : 6;
    for (size_t at = 0; at < n; at += group) {
        NativeVertex *v = &g_frame.vertices[first + at];
        float x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
        for (size_t i = 1; i < group; i++) {
            x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
            y0 = std::min(y0, v[i].y), y1 = std::max(y1, v[i].y);
        }
        x0 -= ox, x1 -= ox;
        if (part > 1.5f) {                              // a band as the game has it; a text narrowed about its left end
            if (part > 5.5f)                            // (6: a picture as 4:3 has it, in the middle: the track's)
                for (size_t i = 0; i < group; i++) v[i].x = ox + 256.0f + (v[i].x - ox - 256.0f) * f;
            else if (part > 2.5f)
                for (size_t i = 0; i < group; i++) v[i].x = ox + anchor + (v[i].x - ox - anchor) * f;
            continue;
        }
        if (dumping() && x1 - x0 >= 200)
            fprintf(g_hle_log, "dump wide quad target %u x %.1f..%.1f y %.1f..%.1f texture %08x %dx%d colour %02x%02x%02x%02x packet %08x%c", id, x0, x1, y0, y1, g_texture,
                    g_texture ? LH(g_texture + 0x24) : 0, g_texture ? LH(g_texture + 0x26) : 0, v[0].r, v[0].g, v[0].b, v[0].a, data, 10);
        // across the whole screen: a plain colour (a fade, a letterbox, a line) stays across the wide screen too; a picture keeps its shape
        if (x1 - x0 >= 400 && (!g_texture || LH(g_texture + 0x24) <= 64)) {
            // Left as it is, such a piece keeps its 4:3 numbers on the wide picture: its right end is at the right edge or past
            // it, and its left end as far in as 4:3 has it. A window over the race (a question of the pause menu, the screens
            // after a race) has its sheet, its red line and its white one so, from 73 of 512 on: with the title's bar now across
            // the whole picture (resolve_wide_2d, a band) they began a seventh of the way in (the user's picture, 2026-11-26:
            // "the backdrop with the white line must go to the end too"). The same band: from the left edge. Not with the HUD up.
            if (layer && !edges && x0 > 0.5f && x1 >= 508.0f) {
                const float to = std::max(512.0f, x1) / (x1 - x0);
                for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox - x0) * to;
            }
            continue;
        }
        // A sheet over the 2D layer from its left edge to its right one is a backdrop, whatever its texture: the film lines that darken
        // the picture under Busted, a ticket and the starting grid (NISOverlayManager's screen: three quads 0..512 of a 640x304 texture).
        // Narrowed like a picture it left the wide screen's sides lighter than its middle; a backdrop covers the wide screen too.
        // Not the replay's bar of buttons (REPLAYBOTTOM_NEW, 640 texels shown across the 512): it is the screen's controls, and
        // stretched over a wide picture its symbols and keys were a third wider and further apart than the places the pointer
        // presses them at, which go by the 4:3 block (the user, 2026-11-23: "the buttons' places do not match the mouse").
        // It is narrowed and centred with the rest of the replay's 2D.
        const bool replay_bar = g_texture && !strcmp((const char *)host(g_texture + 8), "REPLAYBOTTOM_NEW");
        if (layer && x0 <= 0.5f && x1 >= 511.5f && !replay_bar) continue;
        if (part >= 0.0f) {
            const float shift = part * 512.0f * (1.0f - f);
            for (size_t i = 0; i < group; i++) v[i].x = ox + (v[i].x - ox) * f + shift;
            if (block) cut_to_block(v, group, ox, f);
            continue;
        }
        if (layer) {
            u32 st[2];
            memcpy(st, &v[0].s, 8);
            g_wide_2d.push_back({(u32)(first + at), (u32)group, x0, x1, y0, y1, ox, data, g_texture ^ st[0] * 31 ^ st[1] * 131, edges, block, who, g_texture});
            continue;
        }
        float mid = (x0 + x1) / 2;                          // in the view (the sun, a spark): narrowed where it is
        for (size_t i = 0; i < group; i++) v[i].x = ox + mid + (v[i].x - ox - mid) * f;
    }
}

// Where the middle of a line goes. Standing still, by the part of the screen it is in. A line that moves (a message sliding in from an
// edge) would jump as its middle passes from one part to the next, so while it moves the two parts' places are blended over 64 pixels.
static float wide_place(float m, bool edges, bool moving, float f)
{
    const float centre = 256 + (m - 256) * f;
    if (!edges) return centre;
    const float left = m * f, right = 512 - (512 - m) * f;
    if (!moving) return m < 150 ? left : m > 352 ? right : centre;
    if (m < 118) return left;
    if (m < 182) return left + (centre - left) * (m - 118) / 64;
    if (m <= 320) return centre;
    if (m <= 384) return centre + (right - centre) * (m - 320) / 64;
    return right;
}

// What holds a piece of the HUD in its place (the user, 2026-11-25: "when the player gets the stars of a pursuit the table at
// the top left jerks and loses its place ... let us close the HUD's problems once and for all, this one and whatever others
// there may be"; the song's name at a race's start was the same kind of thing a day before).
//
// A piece's place across a wide picture is one number: x' = x * f + k * 512 * (1 - f), k 0 by the left edge, 0.5 in the
// middle, 1 by the right edge, and between them for what is on its way. That number was worked out anew in every frame, for
// every piece, from what happened to be drawn around it: the lines are found by what lies near what (below), so a thing
// passing by (a pursuit's star flying from the middle of the screen to its panel on the right) made one line of two for a
// few frames, the line's middle was somewhere else, and the pieces that had stood there all along were put by it: the list
// of racers went towards the middle and back.
//
// So the number is the game object's, kept from frame to frame (g_wide_held, by the Flailer object whose strip made the
// quad: g_packet_who, as the pictures between two frames know their objects):
//  - an object that stands where it stood keeps its number, whatever is drawn around it now. Standing: its span across is what
//    it was; or it is a text that got longer or shorter (as tall as it was, one end moved, or both apart: its middle by no
//    more than half the change of its width). NOT one that grows or shrinks, taller or lower as well as wider: the count
//    before a race, 3 2 1, comes in large and shrinks to its place with its left edge where it is, so the 1 was born with
//    its middle in the right part of the screen and, held to that, stayed by the right edge, far from the 2 (the user's
//    picture of the same evening: "the 1 is too far"). What changes its size is put anew in each frame until it rests;
//  - an object that is moving (both ends of its span went the same way since the frame before) is no part of the lines of what
//    stands, neither one of them nor a bridge between two; the moving ones make lines among themselves (a message of several
//    words slides in as one) and are put by their line's middle, with the parts' places blended, as a moving line always was.
//    When it comes to rest it keeps the number it arrived with;
//  - an object that is new (or was put somewhere else at once) gets its number from the lines, as before; in a line with
//    objects that stand and agree on theirs it takes theirs (a new row of the list, a new letter of a number), with ones that
//    disagree it goes by its own middle;
//  - an object whose pieces are in different parts of the screen (one strip's pieces far apart) has no number of its own: its
//    pieces go by the lines, as before. So does everything with no object (drawn outside the Flailer's strips).
// A text on a panel is taken into the panel's line only if most of the text's own span lies on the panel: a thing passing
// over a wide backdrop is not written on it.
// hp2.ini's hud_steady=0: every piece by the lines of each frame, as it was.
struct WideHeld {
    float lo, hi, top, bottom, k;           // the object's span a frame ago, across and down, and its number
    u32 frame;
    bool split;
    u8 rule;                                // how it got the number: 0 new (by the lines), 1 held, 2 moving, 3 split
    u32 told;                               // the frame speed.log was last told of it
};
static std::unordered_map<u64, WideHeld> g_wide_held;

static void resolve_wide_2d()
{
    if (g_wide_2d.empty()) return;
    const float f = native_narrow();
    const size_t n = g_wide_2d.size();
    const float room = 512.0f * (1.0f - f);
    const bool hold = g_cfg.hud_steady && room > 0.01f;
    // the objects of this frame: their spans, and which of them stand, which move
    struct Obj {
        float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f, k = 0.5f, kmin = 1e9f, kmax = -1e9f;
        bool moving = false, standing = false, split = false;
        u32 tex = 0;                                                    // (for the log: its first quad's texture and line)
        int line = -1;
    };
    std::unordered_map<u64, Obj> objs;
    std::vector<Obj *> obj_of(n, nullptr);
    if (hold) {
        for (const Wide2D &q : g_wide_2d)
            if (q.who && q.edges && !q.block) {             // (a block's pieces have one place, there is nothing to hold)
                Obj &o = objs[q.who];
                o.lo = std::min(o.lo, q.x0), o.hi = std::max(o.hi, q.x1);
                o.top = std::min(o.top, q.y0), o.bottom = std::max(o.bottom, q.y1);
                if (!o.tex) o.tex = q.tex;
            }
        for (size_t i = 0; i < n; i++)
            if (g_wide_2d[i].who && g_wide_2d[i].edges && !g_wide_2d[i].block) obj_of[i] = &objs[g_wide_2d[i].who];
        for (auto &e : objs) {
            Obj &o = e.second;
            const auto was = g_wide_held.find(e.first);
            if (was == g_wide_held.end()) continue;
            const WideHeld &h = was->second;
            const float dlo = o.lo - h.lo, dhi = o.hi - h.hi;
            const bool same = std::fabs(dlo) <= 0.25f && std::fabs(dhi) <= 0.25f;
            const bool as_tall = std::fabs((o.bottom - o.top) - (h.bottom - h.top)) <= 0.5f;
            const bool text_changed = as_tall && std::fabs((o.lo + o.hi) - (h.lo + h.hi)) / 2 <= std::fabs((o.hi - o.lo) - (h.hi - h.lo)) / 2 + 0.5f;
            if (g_frame_no - h.frame <= 2 && std::fabs(dlo) > 0.25f && std::fabs(dhi) > 0.25f && (dlo > 0) == (dhi > 0)) o.moving = true;
            else if (!h.split && (same || text_changed)) o.standing = true, o.k = h.k;
        }
    }
    std::vector<char> mover(n, 0);
    for (size_t i = 0; i < n; i++) mover[i] = obj_of[i] && obj_of[i]->moving;
    // a letter's quad: the HUD's fonts are under 40 pixels a glyph, a message growing in can be larger for a moment
    auto letter = [](const Wide2D &q) { return q.x1 - q.x0 <= 64 && q.y1 - q.y0 <= 64; };
    std::vector<int> order(n), up(n);
    for (size_t i = 0; i < n; i++) order[i] = up[i] = (int)i;
    std::sort(order.begin(), order.end(), [](int a, int b) { return g_wide_2d[a].x0 < g_wide_2d[b].x0; });
    auto root = [&](int i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    // letters within a word's gap of each other across, and on the same line (or touching the next): one line. The gap goes by the letters'
    // height, so that a large font's wider spaces are still spaces. Only letters make a line: a panel or a bar is no word of one. What
    // moves and what stands make no line together.
    for (size_t a = 0; a < n; a++) {
        const Wide2D &i = g_wide_2d[order[a]];
        if (!letter(i)) continue;
        for (size_t b = a + 1; b < n; b++) {
            const Wide2D &j = g_wide_2d[order[b]];
            if (j.x0 - i.x1 >= 64) break;
            if (!letter(j) || j.y0 > i.y1 + 4 || i.y0 > j.y1 + 4) continue;
            if (j.x0 - i.x1 >= std::max(32.0f, 0.9f * std::max(i.y1 - i.y0, j.y1 - j.y0))) continue;
            if (mover[order[a]] != mover[order[b]]) continue;
            up[root(order[b])] = root(order[a]);
        }
    }
    // A panel and what is written on it are one thing. A backdrop (a piece that is no letter) takes in every letter whose middle
    // lies on it, and with the letters their lines: the song's name as a race begins is four lines on a panel that fades out
    // far to the right, so the lines' middles were in the screen's left part and the panel's own in the middle one, and on a
    // wide picture the text went to the left edge while its panel stayed where 4:3 has it (the user's picture, 2026-11-25:
    // "the text is shifted"). The whole is placed by its letters, the panel with them. Not a sheet 400 wide or more: that is no
    // panel of one thing, and what lies on it keeps its own places. A letter of an object most of which is off the panel is
    // not written on it (above).
    for (size_t p = 0; p < n; p++) {
        const Wide2D &panel = g_wide_2d[p];
        if (letter(panel) || panel.x1 - panel.x0 >= 400) continue;
        for (size_t j = 0; j < n; j++) {
            const Wide2D &q = g_wide_2d[j];
            if (!letter(q) || mover[p] != mover[j]) continue;
            const float mx = (q.x0 + q.x1) / 2, my = (q.y0 + q.y1) / 2;
            if (mx < panel.x0 || mx > panel.x1 || my < panel.y0 || my > panel.y1) continue;
            if (const Obj *o = obj_of[j]) {
                const float on = std::min(o->hi, panel.x1) - std::max(o->lo, panel.x0);
                if (on < 0.75f * (o->hi - o->lo)) continue;
            }
            up[root((int)j)] = root((int)p);
        }
    }
    struct Line {
        float lo = 1e9f, hi = -1e9f, top = 1e9f;
        int count = 0, panels = 0;                                      // its letters; the backdrops they lie on
        u32 mark = 0;
        float mark_x = 1e9f;
        bool moving = false;
        int seniors = 0;                                                // standing objects in it: 0 none, 1 all of one number, 2 of several
        float senior_k = 0;
    };
    std::vector<Line> lines(n);
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        Line &l = lines[root((int)i)];
        if (const Obj *o = obj_of[i]; o && o->standing) {
            if (!l.seniors) l.seniors = 1, l.senior_k = o->k;
            else if (std::fabs(l.senior_k - o->k) > 0.01f) l.seniors = 2;
        }
        if (mover[i]) l.moving = true;
        if (!letter(q)) {
            l.panels++;                                                 // (placed by the letters, its own span is no part of theirs)
            continue;
        }
        l.lo = std::min(l.lo, q.x0), l.hi = std::max(l.hi, q.x1), l.top = std::min(l.top, q.y0);
        l.count++;
        if (q.x0 < l.mark_x) l.mark_x = q.x0, l.mark = q.mark;          // the line's first letter
    }
    // Does the line move? What has an object says so itself (above). The rest is known from one frame to the next by its first letter,
    // its length and its row; once seen moving it is a moving line for as long as it is there, so that it does not jump where it comes
    // to rest either.
    struct Seen {
        float mid;
        bool moving;
    };
    static std::unordered_map<u64, Seen> seen, now;
    now.clear();
    for (size_t i = 0; i < n; i++) {
        Line &l = lines[i];
        if (l.count < 2 || root((int)i) != (int)i) continue;
        const u64 key = (u64)l.mark << 32 | (u32)l.count << 8 | ((u32)(l.top / 64) & 255);
        const float mid = (l.lo + l.hi) / 2;
        auto was = seen.find(key);
        l.moving = l.moving || (was != seen.end() && (was->second.moving || std::fabs(was->second.mid - mid) > 0.25f));
        now[key] = {mid, l.moving};
    }
    seen.swap(now);
    // every quad's number by the lines of this frame
    std::vector<float> shift(n), middle(n);
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        const Line &l = lines[root((int)i)];
        const float mid = (q.x0 + q.x1) / 2;
        float whole = mid;
        if (l.count >= 2 || (l.count == 1 && l.panels)) {
            whole = (l.lo + l.hi) / 2;                                  // a line, or what is written on a panel and the panel itself
        } else {
            // a piece on its own: its strip's span, as the game's objects have it (a panel in several parts)
            auto spans = g_packet_spans.find(q.packet);
            if (spans != g_packet_spans.end())
                for (const StripSpan &sp : spans->second)
                    if (mid >= sp.x0 && mid <= sp.x1) whole = sp.whole;
        }
        middle[i] = whole;
        shift[i] = wide_place(whole, q.edges && !q.block, l.moving, f) - whole * f;
        if (Obj *o = obj_of[i]) {
            const float k = shift[i] / room;
            o->kmin = std::min(o->kmin, k), o->kmax = std::max(o->kmax, k);
            if (o->line < 0) o->line = root((int)i);
        }
    }
    // the objects' own numbers
    if (hold) {
        // (a new object in a line with standing ones: all its lines' standing objects agree, or they do not)
        std::unordered_map<Obj *, int> agree;                           // 1 one number, 2 several
        std::unordered_map<Obj *, float> agreed;
        for (size_t i = 0; i < n; i++) {
            Obj *o = obj_of[i];
            if (!o || o->standing || o->moving) continue;
            const Line &l = lines[root((int)i)];
            if (!l.seniors) continue;
            int &a = agree[o];
            if (l.seniors == 2 || (a == 1 && std::fabs(agreed[o] - l.senior_k) > 0.01f)) a = 2;
            else if (!a) a = 1, agreed[o] = l.senior_k;
        }
        for (auto &e : objs) {
            Obj &o = e.second;
            if (!o.standing) {
                const auto a = agree.find(&o);
                if (o.kmax - o.kmin > 0.01f) o.split = true;            // (its pieces are in different lines, with different numbers)
                else if (a != agree.end() && a->second == 1) o.k = agreed[&o];
                else if (a != agree.end()) o.k = (wide_place((o.lo + o.hi) / 2, true, true, f) - (o.lo + o.hi) / 2 * f) / room;
                else o.k = o.kmin;
            }
            // speed.log: an object on the screen that was put somewhere else than a frame ago (the user, 2026-11-26, after a
            // word of a message came in at a wrong place and nobody had a picture of it: "yes, add it"). Its number changed by
            // more than 2 of the picture's 512 while it did not simply go on moving: what it is (the Flailer object's name,
            // a text's words, the texture), where it stood and stands in the game's 4:3 numbers, the numbers and how each was
            // come by, and the line it was put with. An object once in 20 frames, 600 lines a run.
            const u8 rule = o.split ? 3 : o.moving ? 2 : o.standing ? 1 : 0;
            u32 told = 0;
            if (const auto was = g_wide_held.find(e.first); was != g_wide_held.end()) {
                const WideHeld &h = was->second;
                told = h.told;
                static int lines_told;
                const float jump = (o.k - h.k) * room;
                if (!h.split && !o.split && g_frame_no - h.frame <= 2 && !(h.rule == 2 && rule == 2) && std::fabs(jump) > 2.0f &&
                    g_frame_no - h.told >= 20 && lines_told < 600) {
                    lines_told++;
                    told = g_frame_no;
                    static const char *const kRule[4] = {"new, by the lines", "held", "moving", "split"};
                    const u32 kind = (u32)(e.first >> 60), object = (u32)e.first;
                    char name[25] = "", words[41] = "";
                    if (kind == 1 && object >= 0x100000 && object < 0x2000000 - 160) {
                        for (int c = 0; c < 24; c++) {
                            const u8 ch = *host(object + 16 + (u32)c);
                            if (!ch) break;
                            name[c] = ch >= 32 && ch < 127 ? (char)ch : '?', name[c + 1] = 0;
                        }
                        if ((s8)*host(object + 40) == 1)
                            for (int c = 0; c < 40; c++) {
                                const u8 ch = *host(object + 100 + (u32)c);
                                if (!ch) break;
                                words[c] = ch >= 32 && ch < 127 ? (char)ch : '?', words[c + 1] = 0;
                            }
                    }
                    const Line *l = o.line >= 0 ? &lines[(size_t)o.line] : nullptr;
                    fprintf(stderr, "hud: frame %u: %s%s%s%s (texture %s) was put %.1f of 512 %s: x %.1f..%.1f -> %.1f..%.1f, y %.1f..%.1f -> %.1f..%.1f, "
                                    "number %.3f (%s) -> %.3f (%s), line of %d letters %.1f..%.1f%s%s, narrowed %.3f\n",
                            g_frame_no, kind == 2 ? "the track map" : name[0] ? name : "an object", words[0] ? " \"" : "", words, words[0] ? "\"" : "",
                            o.tex ? (const char *)host(o.tex + 8) : "-", std::fabs(jump), jump > 0 ? "to the right" : "to the left", h.lo, h.hi, o.lo, o.hi,
                            h.top, h.bottom, o.top, o.bottom, h.k, kRule[h.rule & 3], o.k, kRule[rule], l ? l->count : 0, l ? l->lo : 0.0f, l ? l->hi : 0.0f,
                            l && l->moving ? ", moving" : "", l && l->seniors ? (l->seniors == 1 ? ", with held ones of one number" : ", with held ones of several numbers") : "", f);
                }
            }
            g_wide_held[e.first] = {o.lo, o.hi, o.top, o.bottom, o.k, g_frame_no, o.split, rule, told};
        }
        if ((g_frame_no & 511) == 0)
            for (auto it = g_wide_held.begin(); it != g_wide_held.end();) it = g_frame_no - it->second.frame > 3600 ? g_wide_held.erase(it) : std::next(it);
    }
    // A band of a screen that is over the race (the windows after a race and the questions of the pause menu: a title's bar with
    // its red line, the sheet under the text): a backdrop that runs off the picture's right edge in 4:3. Narrowed to the
    // middle with the rest of the screen it began a long way in from the wide picture's left edge, and a title's bar, which
    // ends at the 4:3 edge, stopped short of the right one too (the user's pictures, 2026-11-25: "from edge to edge, with no
    // empty room on the left and on the right"). Such a band goes across the whole wide picture: from its left end at the
    // left edge to its right end where it was, or at the right edge. A band: every quad of one object (or of one packet,
    // where no object is known), none of them a letter's size, 200 across or more together, ending within 4 of the right
    // edge or past it. Not while the HUD is up: its parts keep to their edges. The texts on a band stay with the screen.
    struct Band {
        float lo = 1e9f, hi = -1e9f;
        bool plain = true;
    };
    std::unordered_map<u64, Band> bands;
    const auto band_of = [](const Wide2D &q) { return q.who ? q.who : (u64)q.packet | 1ull << 63; };
    for (const Wide2D &q : g_wide_2d) {
        if (q.edges) continue;
        Band &b = bands[band_of(q)];
        b.lo = std::min(b.lo, q.x0), b.hi = std::max(b.hi, q.x1);
        if (letter(q)) b.plain = false;
    }
    for (size_t i = 0; i < n; i++) {
        const Wide2D &q = g_wide_2d[i];
        const Line &l = lines[root((int)i)];
        const Obj *o = obj_of[i];
        const float s = o && !o->split ? o->k * room : shift[i];
        if (!q.edges) {
            const Band &b = bands[band_of(q)];
            // (not one that begins at the left edge: a sheet across the whole 4:3 picture that is narrowed on purpose, the
            // replay's bar of buttons, stays as it is)
            if (b.plain && b.lo > 0.5f && b.hi >= 508.0f && b.hi - b.lo >= 200.0f) {
                const float to = std::max(512.0f, b.hi) / (b.hi - b.lo);
                NativeVertex *v = &g_frame.vertices[q.first];
                for (u32 k = 0; k < q.count; k++) v[k].x = q.ox + (v[k].x - q.ox - b.lo) * to;
                if (dumping())
                    fprintf(g_hle_log, "dump 2D quad %zu x %.1f..%.1f y %.1f..%.1f a band %.1f..%.1f -> across the picture\n", i, q.x0, q.x1, q.y0, q.y1, b.lo, b.hi);
                continue;
            }
        }
        {   // TEMP HP2_HUDLOG=1: a piece of the top right corner that is not put by the right edge
            static const bool on = getenv("HP2_HUDLOG") != nullptr;
            static int told;
            static u32 last_frame;
            if (on && q.y0 < 90 && q.x0 > 352 && room - s > 2 && told < 200 && pc_racing()) {
                if (last_frame != g_frame_no) told++, last_frame = g_frame_no;
                fprintf(g_hle_log, "hudlog: frame %u quad x %.1f..%.1f y %.1f..%.1f line %.1f..%.1f of %d%s edges %d mode %u: middle %.1f, shift %.1f of %.1f%s%c", g_frame_no, q.x0, q.x1,
                        q.y0, q.y1, l.lo, l.hi, l.count, l.moving ? " moving" : "", q.edges, pc_input_mode(), middle[i], s, room,
                        !o ? "" : o->standing ? " (held)" : o->moving ? " (its object moves)" : " (new)", 10);
            }
        }
        NativeVertex *v = &g_frame.vertices[q.first];
        for (u32 k = 0; k < q.count; k++) v[k].x = q.ox + (v[k].x - q.ox) * f + s;
        if (q.block) cut_to_block(v, q.count, q.ox, f);
        if (dumping())
            fprintf(g_hle_log, "dump 2D quad %zu x %.1f..%.1f y %.1f..%.1f %s line %d of %d, %.1f..%.1f%s -> middle %.1f, shift %.1f%s\n", i, q.x0, q.x1, q.y0, q.y1,
                    letter(q) ? "letter" : "piece", root((int)i), l.count, l.lo, l.hi, l.moving ? " moving" : "", middle[i], s,
                    !o ? "" : o->standing ? " held" : o->moving ? " moving object" : o->split ? " split object" : " new object");
    }
    g_wide_2d.clear();
}
// A Flailer poly's box: the polys are a list at +36 of a strip, their vertices' x and y at +0x10 and +0x14 of each 16 bytes
struct PolyBox {
    u32 poly;
    float x0, x1, y0, y1;
};
static PolyBox poly_box(u32 p)
{
    PolyBox b = {p, 1e9f, -1e9f, 1e9f, -1e9f};
    for (int i = 0; i < 4; i++) {
        float x, y;
        memcpy(&x, host(p + 0x10 + i * 16), 4);
        memcpy(&y, host(p + 0x14 + i * 16), 4);
        b.x0 = std::min(b.x0, x), b.x1 = std::max(b.x1, x);
        b.y0 = std::min(b.y0, y), b.y1 = std::max(b.y1, y);
    }
    return b;
}

// The lines of text on the screen: one message is often several objects, a word each ("LED" "A LAP" "+1000"), and each is a strip of
// its own. Narrowed one by one, the words of a line sat at different anchors (the screen's middle and its right edge) and came apart. So
// the polys of all strips, of every layer, are put together into lines first, as a frame's first RenderLayer comes: polys within
// 32 pixels across and touching up and down are one line, and every poly gets the middle of its line.
static std::unordered_map<u32, float> g_poly_line;

// a letter's quad: the HUD's fonts are well under 40 pixels a glyph
static bool glyph(const PolyBox &b) { return b.x1 - b.x0 <= 40 && b.y1 - b.y0 <= 40; }
static u32 g_lines_frame = ~0u;

static void find_lines(u32 manager)
{
    std::vector<PolyBox> boxes;
    for (int layer = 0; layer < 29; layer++) {
        u32 head = manager + layer * 8;
        int strips = 0;
        for (u32 st = LW(head); st != head && st && strips < 4096; st = LW(st), strips++) {
            u32 polys = st + 36;
            int n = 0;
            for (u32 p = LW(polys); p != polys && p && n < 4096; p = LW(p), n++) boxes.push_back(poly_box(p));
        }
    }
    // union-find over the boxes, sorted by x so that only neighbours across are looked at
    std::sort(boxes.begin(), boxes.end(), [](const PolyBox &a, const PolyBox &b) { return a.x0 < b.x0; });
    std::vector<int> up(boxes.size());
    for (size_t i = 0; i < up.size(); i++) up[i] = (int)i;
    auto root = [&](int i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    };
    for (size_t i = 0; i < boxes.size(); i++)
        for (size_t j = i + 1; j < boxes.size() && boxes[j].x0 - boxes[i].x1 < 32; j++) {
            // a gap in x under 32 (or overlap), and in y no more than 4: the same line, or the line under it
            if (boxes[j].y0 > boxes[i].y1 + 4 || boxes[i].y0 > boxes[j].y1 + 4) continue;
            // only letters make a line: a backdrop, a bar or a panel is no word of one, and through it the lights under the mirror took the
            // right edge's anchor from the panel beside them
            if (!glyph(boxes[i]) || !glyph(boxes[j])) continue;
            up[root((int)j)] = root((int)i);
        }
    std::vector<float> lo(boxes.size(), 1e9f), hi(boxes.size(), -1e9f);
    for (size_t i = 0; i < boxes.size(); i++) {
        int r = root((int)i);
        lo[r] = std::min(lo[r], boxes[i].x0), hi[r] = std::max(hi[r], boxes[i].x1);
    }
    g_poly_line.clear();
    for (size_t i = 0; i < boxes.size(); i++) {
        if (!glyph(boxes[i])) continue;                     // the rest keeps its strip's own span, as before
        int r = root((int)i);
        g_poly_line[boxes[i].poly] = (lo[r] + hi[r]) / 2;
    }
}

// ---- smooth 2D on a larger picture (issue 83 of the release repo, 2026-12-20) ----------------------------------------------
// The track map and its arrows, the gauges' needles went in steps (gen.py SITE_TEXT has the two places in the game's code):
//  - ePoly::Render put every corner of a poly on a whole PS2 pixel, three pixels of 1920 or six of 3840. Flailer's polys (the
//    interface, the track map: ScaleCoordinates) keep the GS's sixteenths of a pixel now; the rest (the mirror, the letterboxes,
//    the trail, the filters, the sun) is as the PS2 has it.
//  - A Flailer bitmap is turned by whole degrees (SetRotation, 0x141258, keeps the float's whole part at +64, and the strip is made
//    anew only when that changes): a needle's tip moved by about a PS2 pixel a step. The float is kept here by its object, the strip
//    made anew whenever it changes, and RenderSingleFlailerBitmap (0x142d50) turns by it: (int)(angle * 65536 / 360), as the game
//    does with the whole degrees. Only while +64 still holds that float's whole part: an object whose +64 came another way (its
//    file, or another object at the same address since) is turned as the game turns it. The needles (Player::RenderHud: speed,
//    revolutions) and the steering wheel of the controller's calibration are the only ones the game turns as it goes.
// HP2_NATIVEEXACT=1: both as the PS2 has them.
bool g_fine_2d = !getenv("HP2_NATIVEEXACT");
static std::unordered_map<u32, float> g_fine_angle;         // a Flailer bitmap's angle as SetRotation was given it, by the object
s32 hp2_needle_angle(u32 chunk, s32 whole)
{
    if (!g_fine_2d) return whole;
    const auto at = g_fine_angle.find(chunk);
    if (at == g_fine_angle.end() || !std::isfinite(at->second) || (s32)at->second != (s32)LW(chunk + 64)) return whole;
    return (s32)((double)at->second * 65536.0 / 360.0);
}
void HOOK_SetRotation__18FlailerBitmapChunkf(Ctx &c, void (*orig)(Ctx &))
{
    const u32 chunk = c.r[4].w[0];
    const float angle = c.f[12].f;
    orig(c);
    if (!g_fine_2d) return;
    const auto [at, fresh] = g_fine_angle.try_emplace(chunk, angle);
    if (!fresh && at->second == angle) return;
    at->second = angle;
    SB(chunk + 43, 9);                                      // made anew, as SetRotation marks it when the whole degrees change
}
