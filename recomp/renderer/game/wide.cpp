#include "game/wide_rules.inc"

#include "native.h"
#include "photomode.h"

#include "game/map_colours.h"
#include "game/views.h"

static bool pc_fixes() { return game::picture_fixes(); }

// ---- what the menus ask of single pieces ---------------------------------------------------------------------------------------------

// A running line (pcmenu.cpp, HOOK_BlurbAnimate; issue 45): the game prints the whole line and leaves the object where it is; all its
// letters are moved at once by whole pixels of the picture and cut to the line's place, so it runs as one piece.
struct RunningLine {
    u32 object, frame;
    float gone, place;                  // pixels of the picture
    float home;                         // where the line starts, in the menus' 640 across
    float lo, hi;                       // a window by the menus' 640 across, hi 0: none
    float left = 0;                     // where its first letter stands this frame
    u32 left_frame = ~0u;
};
static std::vector<RunningLine> g_running;

void native_hud_whole(u32 object, float, float gone, float place, float home, float lo, float hi)
{
    for (RunningLine &h : g_running)
        if (h.object == object) {
            h.frame = g_frame_no, h.gone = gone, h.place = place, h.home = home, h.lo = lo, h.hi = hi;
            return;
        }
    std::erase_if(g_running, [](const RunningLine &h) { return h.frame + 2 < g_frame_no; });
    g_running.push_back({object, g_frame_no, gone, place, home, lo, hi});
}

// What an object shows, for one that shows one thing after another: a long list of the port's menus is seven objects whose texts change as it
// moves, and the highlight's pulse goes from row to row. Told each frame.
struct Named {
    u32 what, frame;
};
static std::unordered_map<u32, Named> g_named;

void native_hud_shows(u32 object, u32 what)
{
    if (g_named.size() > 256) std::erase_if(g_named, [](const auto &n) { return n.second.frame + 2 < g_frame_no; });
    g_named[object] = {what, g_frame_no};
}

static void run_line(u32 object, NativeVertex *v, float ox)
{
    const int across = native_vk_width43();
    const float target_w = (float)LW(g_target_ptr + 0x1c);
    if (across <= 0 || !(target_w > 0)) return;
    for (RunningLine &h : g_running) {
        if (h.object != object || h.frame + 2 < g_frame_no || h.place <= 0) continue;
        const float per_px = target_w / (float)across;
        float x0 = v[0].x, x1 = v[0].x, s0 = v[0].s, s1 = v[0].s;
        for (int i = 1; i < 4; i++) {
            if (v[i].x < x0) x0 = v[i].x, s0 = v[i].s;
            if (v[i].x > x1) x1 = v[i].x, s1 = v[i].s;
        }
        if (h.left_frame != g_frame_no) h.left = x0, h.left_frame = g_frame_no;
        float left = h.left, right = left + h.place * per_px;
        if (h.hi > h.lo) left = ox + h.lo * (target_w / 640.0f), right = ox + h.hi * (target_w / 640.0f);
        const float way = h.gone * per_px, s_per_x = x1 > x0 ? (s1 - s0) / (x1 - x0) : 0;
        for (int i = 0; i < 4; i++) {
            const float x = v[i].x - way, to = std::clamp(x, left, right);
            v[i].s += (to - x) * s_per_x;
            v[i].x = to;
        }
        return;
    }
}

// The icons of the buttons' sheet: as wide as their scale says (the game scales a glyph's width twice), in the colour a hint under the
// pointer asks for, and the results' two hints by the middle of their words' line.
static void icon(u32 object, NativeVertex *v)
{
    if (pc_fixes() && (s8)LB(object + 40) == 1) {
        const float sx = game::read_float(object + 56);
        if (sx > 0.01f && std::fabs(sx - 1.0f) > 0.001f) {
            float x0 = v[0].x, x1 = v[0].x;
            for (int i = 1; i < 4; i++) x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
            const float mid = (x0 + x1) * 0.5f;
            for (int i = 0; i < 4; i++) v[i].x = mid + (v[i].x - mid) / sx;
        }
    }
    if (const auto ic = g_icon_colour.find(object); ic != g_icon_colour.end())
        for (int i = 0; i < 4; i++) v[i].r = (u8)ic->second, v[i].g = (u8)(ic->second >> 8), v[i].b = (u8)(ic->second >> 16);
    bool pc_photo_hint_object(u32 o);
    if ((s8)LB(object + 40) == 1 && (LW(object + 96) == 200150 || LW(object + 96) == 200151 || pc_photo_hint_object(object))) {
        const float raise = 2.5f * (float)(s32)LW(g_target_ptr + 0x20) / 480.0f;
        for (int i = 0; i < 4; i++) v[i].y -= raise;
    }
}

// The mirror's picture in its frame: the target's last two columns stay out of sight.
static void trim_mirror(NativeVertex *v)
{
    float x0 = v[0].x, x1 = v[0].x;
    for (int i = 1; i < 4; i++) x0 = std::min(x0, v[i].x), x1 = std::max(x1, v[i].x);
    float at_right = 0, at_left = 0;
    for (int i = 0; i < 4; i++) (v[i].x == x1 ? at_right : at_left) = v[i].s;
    if (x1 <= x0 || at_right == at_left) return;
    const float part = 2.0f / 256.0f, width = x1 - x0;
    for (int i = 0; i < 4; i++)
        if (v[i].x == x1) v[i].s += (at_left - at_right) * part, v[i].x -= width * part;
}

// ---- the frame -----------------------------------------------------------------------------------------------------------------------

static float g_view_shift;
static u32 g_track_map;                 // the TrackMap whose Render is on now (HOOK_Render__8TrackMap)
static std::vector<u32> g_map_marks;    // where the places of the marks drawn so far are

// What moves up or down, on every picture: the track map to its place in the lower corner, and the song's window over it (on a wide
// picture unstretch_2d raises that one, which has more to say of its place).
static void raise_2d(u32 object, NativeVertex *v)
{
    float down = 0;                     // of the menus' 480
    if (g_track_map) {
        down = pc_minimap_drop((int)LW(g_track_map + 164));                 // TrackMap::CurrentlyDisplayedMode
    } else if (object && !g_frame.wide) {
        const auto known = g_menu_part.find(object);
        if (known != g_menu_part.end() && known->second > 8.5f) down = -pc_song_window_over_map();
    }
    if (down == 0) return;
    down *= (float)(s32)LW(g_target_ptr + 0x20) / 480.0f;
    for (int i = 0; i < 4; i++) v[i].y += down;
}

namespace game {

void wide_begin_frame()
{
    g_frame.vertices.clear();
    g_packet_spans.clear();
    g_packet_who.clear();
    g_packet_edge.clear();
    g_hud_times.clear();
    g_wide_2d.clear();
    g_drawn_pieces.clear();
    g_span_last.swap(g_span_now);
    g_span_now.clear();
    g_anchor_now.clear();

    const u32 screen = pc_screen_hash();
    const bool over = pc_popup_screen(screen) || pc_popup_up();         // a window over a screen keeps the screen's frame
    const bool racing = pc_racing();
    g_carsel_2p = !racing && (screen == kCarSelect2P || screen == kCarSelectOther);
    g_carsel_now = !racing && (screen == kCarSelectScreen || g_carsel_2p || (g_carsel_now && over));
    g_tracksel_now = !racing && (screen == kTrackSelectScreen || (g_tracksel_now && (screen == 0xa744ba7b || over)));
    g_wide_menu_now = !racing && (pc_wide_menu(screen) || (g_wide_menu_now && over));
    g_title_now = !racing && ((screen == kTitleScreen && pc_title_waiting()) || pc_loading_screen());
    const float f = native_narrow();
    g_view_shift = g_carsel_2p && f < 1.0f ? -0.192f * f : 0.0f;
    g_frame.wide = f < 1 && (racing || g_carsel_now || g_tracksel_now || g_wide_menu_now || g_title_now);
    g_frame_wide_now = g_frame.wide;
}

void wide_end_frame()
{
    resolve_wide_2d();
    drawn_shifts_end();
    g_aspect_now = pc_aspect();         // the next frame's
}

unsigned wide_square(u32 target, u32 texture, const NativeVertex corners[4], u32 key, SquareOwner &owner)
{
    g_target_ptr = target;
    g_texture = texture;
    const u32 id = LW(target);
    const float ox = 0;
    const u32 first = (u32)g_frame.vertices.size();
    g_frame.vertices.insert(g_frame.vertices.end(), corners, corners + 4);
    NativeVertex *v = &g_frame.vertices[first];
    tag_2d(key);
    const auto who = g_packet_who.find(key);
    owner = who != g_packet_who.end() ? SquareOwner{who->second.group ^ u64{who->second.mark} << 32, who->second.index} : SquareOwner{};
    const u32 object = owner.who >> 60 == 1 ? (u32)owner.who : 0;
    const char *name = texture ? (const char *)host(texture + 8) : "";
    if (pc_fixes() && texture == mirror_texture()) trim_mirror(v);
    if (g_wide_menu_now && grid_texture())              // the main menu's grid a little quieter (the user, 2026-11-27)
        for (int i = 0; i < 4; i++) v[i].a = (u8)(v[i].a * 0.65f + 0.5f);
    if (object && !strcmp(name, "BUTTONSOUT")) icon(object, v);
    if (object && (id == 0 || id == 3)) run_line(object, v, ox);
    raise_2d(object, v);
    if (g_frame.wide) unstretch_2d(first, key, ox);
    if (const auto named = object ? g_named.find(object) : g_named.end(); named != g_named.end() && named->second.frame + 1 >= g_frame_no)
        owner.who = hud_group(4, named->second.what, static_cast<u32>(owner.who >> 32) & 0xfffffff);
    return first;
}

bool picture_fixes()
{
    static const bool on = !getenv("HP2_NATIVEEXACT");
    return on;
}

const std::vector<NativeVertex> &wide_vertices() { return g_frame.vertices; }
bool wide_now() { return g_frame.wide; }
bool wide_car_select() { return g_carsel_now; }
bool wide_grid(u32 texture)
{
    g_texture = texture;
    return grid_texture();
}
bool wide_continues(u32 texture)
{
    g_texture = texture;
    return g_frame.wide && ((g_title_now && title_texture()) || (g_wide_menu_now && blueprint_texture()));
}
float view_shift(int view) { return view == 1 || view == 2 ? g_view_shift : 0; }

} // namespace game

// ---- the game's calls that tell whose a square is ------------------------------------------------------------------------------------

void HOOK_RenderLayer__20FlailerRenderManageriP5eView(Ctx &c, void (*orig)(Ctx &))
{
    if (g_lines_frame != g_frame_no) {
        g_lines_frame = g_frame_no;
        if (g_frame.wide) find_lines(c.r[4].w[0]);
        else g_poly_line.clear();
    }
    pc_loading_no_song();               // (the menus' tick has shown it again by now; hidden before it is drawn)
    bool pc_photo_on();
    void pc_photo_screens(int what);
    if (pc_photo_on()) pc_photo_screens(2);             // Photo Mode: what came up since (a song's window) hidden again
    pc_fonts_remade();                  // (the race's fonts are loaded with the race: no menu tick runs then)
    Phase timed(PH_HUD);
    orig(c);
}

void HOOK_Render__12FlailerStripP5eView(Ctx &c, void (*orig)(Ctx &))
{
    const u32 strip = c.r[4].w[0], head = strip + 36;
    if (pc_flailer_left_out(LW(strip + 8))) {
        // not drawn (Extras: the black bars, a replay's logo): what the game's own code leaves in the strip and in those chained to
        // it is left all the same (+12 to 0, one more time rendered at +20)
        for (u32 s = strip; s; s = LW(s + 32)) SW(s + 12, 0), SW(s + 20, LW(s + 20) + 1);
        return;
    }
    std::vector<StripSpan> polys;
    for (u32 p = LW(head); p != head && p; p = LW(p)) {
        const PolyBox b = poly_box(p);
        const auto line = g_poly_line.find(p);
        polys.push_back({b.x0, b.x1, line != g_poly_line.end() ? line->second : 1e9f});
    }
    std::sort(polys.begin(), polys.end(), [](const StripSpan &a, const StripSpan &b) { return a.x0 < b.x0; });
    g_strip_spans.clear();
    for (const StripSpan &s : polys) {
        // the gaps inside a text are well under this, the lights and the right panel are 60 pixels apart
        if (!g_strip_spans.empty() && s.x0 - g_strip_spans.back().x1 < 32) {
            StripSpan &last = g_strip_spans.back();
            last.x1 = std::max(last.x1, s.x1);
            if (last.whole > 1e8f) last.whole = s.whole;
        } else {
            g_strip_spans.push_back(s);
        }
    }
    for (StripSpan &s : g_strip_spans)
        if (s.whole > 1e8f) s.whole = (s.x0 + s.x1) / 2;                // a strip the lines did not see (drawn outside RenderLayer)
    // whose squares these are: the strip's object; a strip chained to this one renders inside this call and counts on
    const u64 group_was = g_hud_group;
    const u32 index_was = g_hud_index;
    const bool outer = g_hud_strips++ == 0;
    if (outer) {
        const u32 object = LW(strip + 8);
        g_hud_group = hud_group(1, object, g_hud_times[object]++);
        g_hud_index = 0;
        g_hud_x = object ? game::read_float(object + 48) : 0;
    }
    orig(c);
    g_hud_strips--;
    if (outer) g_hud_group = group_was, g_hud_index = index_was;
    g_strip_spans.clear();
}

// The map on the HUD, its pieces and the cars' markers.
void HOOK_Render__8TrackMap(Ctx &c, void (*orig)(Ctx &))
{
    bool pc_photo_on();
    if (pc_photo_on()) return;
    const u64 group_was = g_hud_group;
    const u32 index_was = g_hud_index;
    g_hud_group = hud_group(2, c.r[4].w[0], 0);
    g_hud_index = 0;
    g_track_map = c.r[4].w[0];
    g_map_marks.clear();
    game::colour_map_marks();
    orig(c);
    g_track_map = 0;
    g_hud_group = group_was, g_hud_index = index_was;
}

// Each mark is a thing of its own for the pictures between two steps: one that comes in over the map's edge, whose pieces are then more or
// fewer, does not stop the map and the others. It is known by where the game has its place: a car's own, the same each step; or the
// function's, one after the other for all the road blocks.
void HOOK_DrawMarker__8TrackMapP8bVector3P8bVector2UsT2P20TrackMapMarkerColouriP11TextureInfoUsff(Ctx &c, void (*orig)(Ctx &))
{
    const u32 at = c.r[5].w[0], index_was = g_hud_index;
    const u32 times = (u32)std::count(g_map_marks.begin(), g_map_marks.end(), at);
    g_map_marks.push_back(at);
    g_hud_mark = (at >> 4 & 0xffffff) | (times & 7) << 24;
    g_hud_index = 0;
    game::mark_who_it_is(c);
    orig(c);
    g_hud_mark = 0, g_hud_index = index_was;
}

void HOOK_RenderScreenPrintf(Ctx &c, void (*orig)(Ctx &))
{
    g_printf_now = true;
    orig(c);
    g_printf_now = false;
}
