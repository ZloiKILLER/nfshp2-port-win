// The jukebox (Options > Audio > JukeBox Music) without the game's limits (the user, 2026-12-03: "the tool + the limits in the port").
//
// How the game does it (retail SLUS_203.62). The music is one cartridge, SOUND\JUKEBOXM.JBC (cJukeboxPlayer Jukebox, 0x3115d0): categories
// of tunes, each tune a name of fields split on '-' (ExtractJukeboxTrackStrings, 0x1aed90): artist, title, album, genre, mode. The
// playlist (DataAudioOptionsScreen in Fred, 0x2fc0e4) is every tune in the cartridge's order, a row {category, tune, mode, genre} each,
// 32 rows at most (SetAudioDataFromSound, 0x1eef60), with the genre shown (+0xae) and a genre's on/off as a bit of one byte (+0xaf). The
// genres are made each time from the names, in the order they first come (GenreMgr::Populate, 0x1ef240): six at most, twenty tunes a
// genre at most, in arrays of the screen's (and of InitWithDefaults' stack, where a seventh genre writes over the saved return
// address). A tune plays where its mode says (a table of six modes by three places, 0x2b6300: menus, races, races with cops) and its
// genre is on (sound::jukebox::SetSelection, 0x1af050).
//
// Here the port keeps the list: every tune of the cartridge (128 is the cartridge's own room), any number of genres and of tunes in a
// genre. The choices (a tune's mode, a genre on or off, the genre shown) are the profile's jukebox.ini, by the tunes' and genres' names,
// so that they stay with their tunes when a mod changes the cartridge; Fred's playlist is kept as the game's (its first 32 rows, the
// first 8 genres' bits) for the save, and is where the choices come from while a profile has no jukebox.ini yet. The jukebox screen is
// the game's, its objects and its handling as the game's code has them (ShowPlaylist 0x1f0478, HandleEvent 0x1f0d10), on the port's list.
// With the stock cartridge (23 tunes, two genres) all of it does what the game did.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "pcmenu.h"
#include "ps2.h"

std::string pc_profile_dir_now();       // pcsettings.cpp: the profile in use's folder, empty with none
std::string pc_profile_dir_last();      // pcsettings.cpp: the folder of the profile played last

namespace {

const u32 kJukebox = 0x3115d0;          // cJukeboxPlayer: +0 categories, +4 [16] the categories, +0x48 [128] the tunes
const u32 kFred = 0x2fc050, kAudio = kFred + 0x94;  // FrontendDatabase, its DataAudioOptionsScreen
const u32 kAudioSize = 0xb0;
// DataAudioOptionsScreen: +0x1c [32] {s8 category, s8 tune, s8 mode, s8 genre}, +0x9c count, +0xa0 the tune chosen in the genre,
// +0xa4 the menus' first tune (the screen's footer), +0xae the genre shown, +0xaf the genres' bits
const u32 kList = 0x1c, kCount = 0x9c, kFav = 0xa4, kGenreShown = 0xae, kGenreBits = 0xaf;
const int kListRoom = 32;
const u32 kSelectTable = 0x2b6300;      // 6 modes x (menus, races, races with cops)
const u32 kModeLabels = 0x2b9d30;       // the six modes' LanguageIDs
// A mode of the port's (issue 89): the races, with cops or without, and not the menus; the game's six have none like it, its Menu/Racing
// leaves out the races with cops. It is in jukebox.ini only: a save's row of such a tune says 5, everywhere, as the game reads a mode's
// number past its table; a cartridge's name has the game's six too.
const int kBothRaces = 6, kSavedAs = 5;
const int kModeOrder[] = {0, 1, 2, kBothRaces, 3, 4, 5};    // as Left and Right go through them
const u32 kRowKeys = 0x31ae00;          // the five rows' objects: titles, artists, modes, two markers; 6 words a kind
const u32 kMaxCops = 0x31aaf4;          // TheRaceParameters.nMaxCops
const u32 kAutosaveName = 0x2b9c98, kFmtS = 0x331690, kFmtSS = 0x331698;    // "Autosave", "%s", "%s (%s)"
// the game's functions
const u32 fSetCategory = 0x1b01e0, fSetTuneOn = 0x27e7d8, fSetTuneOff = 0x27e900, fStartTune = 0x27d6a8, fStartAny = 0x27d640,
          fStop = 0x27d868, fUpdate = 0x27dff8, fIsFading = 0x1b0200, fTrackName = 0x1aee90, fTrackArtist = 0x1aeee0,
          fPrintf = 0x143e70, fSetLanguageID = 0x1449a8, fSetVisibility = 0x144968, fSetTextColor = 0x143f88,
          fPushScreen = 0x1f5c28, fSetSelection = 0x1af050, fDifferentData = 0x1ee688;
// the jukebox screen (0x240 bytes): +0x64 the preview's start (RealTimer), +0x68 a preview waits, +0x6c the list has the focus,
// +0x70 its copy of Fred's DataAudioOptionsScreen (the tune chosen at +0x110), +0x120 the list's top row
const u32 sTicks = 0x64, sPending = 0x68, sFocus = 0x6c, sData = 0x70, sChosen = sData + 0xa0, sTop = 0x120;

u32 gp() { return g_pc_ctx->r[28].w[0]; }
u32 gpw(int off) { return LW(gp() + (u32)off); }

// ---- the list ---------------------------------------------------------------------------------------------------------------
struct Tune {
    int cat, tune;
    std::string name;
    int genre;          // -1: the name has none
    int mode;           // the name's, the default
};
std::vector<Tune> g_tunes;                      // the playlist: the cartridge's tunes in its order
std::vector<std::string> g_genres;              // in the order they first come
std::vector<std::vector<int>> g_genre_tunes;    // a genre's tunes, in the playlist's order

struct Choice {
    std::vector<int> mode;      // a tune's
    std::vector<char> on;       // a genre's
    int shown = 0;
    bool shuffle = false;       // the next tune at random, the port's (issue 61)
    bool operator==(const Choice &o) const { return mode == o.mode && on == o.on && shown == o.shown && shuffle == o.shuffle; }
};
Choice g_saved;                 // Fred's, as the game has it
Choice g_edit;                  // the jukebox screen's, until it is left
u32 g_edit_screen;
bool g_built;
std::string g_built_dir;
u64 g_built_sig;
bool g_snapshot;                // a save was just loaded: a profile with no jukebox.ini gets one, from it

// Shuffle's memory (HOOK_PickNextTune), tunes as category << 8 | tune: this round's, the one heard last (~0u none yet: the game's
// own record of it, the player's +8836 / +8840, is 0 / 0 then, a real tune's), and how many it has picked
std::vector<u32> g_played;
u32 g_heard = ~0u;
u32 g_picks;

// The fields of a tune's name as ExtractJukeboxTrackStrings makes them: a '-' ends one; at the end it starts none, and "--" makes an
// empty one.
std::vector<std::string> fields(const std::string &name)
{
    std::vector<std::string> f(1);
    for (size_t i = 0; i < name.size(); i++) {
        if (name[i] != '-') f.back() += name[i];
        else if (i + 1 < name.size()) f.emplace_back();
    }
    return f;
}

// bStrToLong (0x2537d0): the digits at the start, into the row's byte
int mode_of(const std::string &s, int last = 5)
{
    u32 v = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9') break;
        v = v * 10 + (u32)(ch - '0');
    }
    const int m = (s8)(u8)v;
    return m >= 0 && m <= last ? m : 0;         // the game would read past its tables
}

int saved_mode(int mode) { return mode == kBothRaces ? kSavedAs : mode; }

// whether a tune of this mode plays there: 0 the menus, 1 races, 2 races with cops
bool plays(int mode, int where)
{
    if (mode == kBothRaces) return where == 1 || where == 2;
    const int at = mode * 3 + where;
    return at >= 0 && at < 18 && LB(kSelectTable + (u32)at);
}

int next_mode(int mode, int d)
{
    const int n = (int)(sizeof kModeOrder / sizeof *kModeOrder);
    int i = 0;
    while (i < n - 1 && kModeOrder[i] != mode) i++;
    return kModeOrder[(i + d + n) % n];
}

u64 cartridge_sig()
{
    u64 h = (u64)gpw(-0x5a08) * 1315423911u;    // MusicEnabled
    const u32 ncat = LW(kJukebox), ntunes = LW(kJukebox + 0x44);
    h = h * 31 + ncat;
    h = h * 31 + ntunes;
    for (u32 i = 0; i < ntunes && i < 128; i++) h = h * 1099511628211ull + LW(kJukebox + 0x48 + i * 4);
    return h;
}

std::string ini_path(const std::string &dir) { return dir.empty() ? std::string() : dir + "/jukebox.ini"; }

// jukebox.ini: "shown=<genre>", "off=<genre>", and a tune's mode and name: 4 "Bush-The People That We Love-Golden State-Rock-4 "
bool read_ini(const std::string &dir, Choice &ch)
{
    const std::string path = ini_path(dir);
    FILE *f = path.empty() ? nullptr : fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<char> seen(g_tunes.size(), 0);
    char line[512];
    while (fgets(line, sizeof line, f)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (s.empty() || s[0] == ';') continue;
        if (s.compare(0, 8, "shuffle=") == 0) {
            ch.shuffle = s.substr(8) == "1";
        } else if (s.compare(0, 6, "shown=") == 0) {
            for (size_t g = 0; g < g_genres.size(); g++)
                if (g_genres[g] == s.substr(6)) ch.shown = (int)g;
        } else if (s.compare(0, 4, "off=") == 0) {
            for (size_t g = 0; g < g_genres.size(); g++)
                if (g_genres[g] == s.substr(4)) ch.on[g] = 0;
        } else if (s[0] >= '0' && s[0] <= '9') {
            const size_t a = s.find('"'), b = s.rfind('"');
            if (a == std::string::npos || b <= a) continue;
            const int m = mode_of(s, kBothRaces);
            const std::string name = s.substr(a + 1, b - a - 1);
            for (size_t i = 0; i < g_tunes.size(); i++)
                if (!seen[i] && g_tunes[i].name == name) {      // the first not yet given: two tunes of one name keep theirs
                    ch.mode[i] = m;
                    seen[i] = 1;
                    break;
                }
        }
    }
    fclose(f);
    return true;
}

void write_ini(const Choice &ch)
{
    const std::string dir = pc_profile_dir_now();
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return;
    const std::string path = ini_path(dir), part = path + ".part";
    FILE *f = fopen(part.c_str(), "wb");
    if (!f) return;
    fprintf(f, "; The jukebox's choices of this profile (Options > Audio > JukeBox Music), by the tunes' names in SOUND\\JUKEBOXM.JBC.\n"
               "; A tune's mode: 0 off, 1 races, 2 races with cops, 3 menus, 4 menus and races, 5 everywhere,\n"
               "; 6 races and races with cops.\n"
               "; shuffle=1: the next tune at random.\n");
    if (ch.shuffle) fprintf(f, "shuffle=1\n");
    if (ch.shown >= 0 && ch.shown < (int)g_genres.size()) fprintf(f, "shown=%s\n", g_genres[(size_t)ch.shown].c_str());
    for (size_t g = 0; g < g_genres.size(); g++)
        if (!ch.on[g]) fprintf(f, "off=%s\n", g_genres[g].c_str());
    for (size_t i = 0; i < g_tunes.size(); i++) fprintf(f, "%d \"%s\"\n", ch.mode[i], g_tunes[i].name.c_str());
    const bool ok = fclose(f) == 0;
    if (ok) std::filesystem::rename(part, path, ec);
    if (!ok || ec) std::filesystem::remove(part, ec);
}

Choice defaults()
{
    Choice ch;
    for (const Tune &t : g_tunes) ch.mode.push_back(t.mode);
    ch.on.assign(g_genres.size(), 1);
    ch.shown = 0;
    return ch;
}

// Fred's playlist as the game's code would have it for these choices: its first 32 rows, the first 8 genres' bits (one past them
// stays on, as the game's default), the genre shown. The tunes' own fields (category, tune) are the list's.
void write_list(u32 data, const Choice &ch, bool rows_too)
{
    const int n = (int)g_tunes.size() < kListRoom ? (int)g_tunes.size() : kListRoom;
    if (rows_too) {
        for (int i = 0; i < kListRoom; i++) {
            const u32 row = data + kList + (u32)i * 4;
            if (i >= n) continue;
            SB(row + 0, (u8)g_tunes[(size_t)i].cat);
            SB(row + 1, (u8)g_tunes[(size_t)i].tune);
            SB(row + 2, (u8)saved_mode(ch.mode[(size_t)i]));
            if (g_tunes[(size_t)i].genre >= 0) SB(row + 3, (u8)(g_tunes[(size_t)i].genre < 8 ? g_tunes[(size_t)i].genre : 7));
        }
        SW(data + kCount, (u32)n);
    } else {
        for (int i = 0; i < n && i < (int)LW(data + kCount); i++) SB(data + kList + (u32)i * 4 + 2, (u8)saved_mode(ch.mode[(size_t)i]));
    }
    u8 bits = 0xff;
    for (size_t g = 0; g < g_genres.size() && g < 8; g++)
        if (!ch.on[g]) bits &= (u8)~(1u << g);
    SB(data + kGenreBits, bits);
    SB(data + kGenreShown, (u8)(ch.shown < 128 ? ch.shown : 0));
}

// The list from the cartridge, the choices from Fred and the profile's jukebox.ini.
void build()
{
    g_tunes.clear();
    g_genres.clear();
    g_genre_tunes.clear();
    const bool music = gpw(-0x5a08) != 0;       // MusicEnabled: without it the game's names give no genre and no mode
    const u32 ncat = LW(kJukebox) < 16 ? LW(kJukebox) : 16;
    for (u32 c = 0; c < ncat; c++) {
        const u32 cat = LW(kJukebox + 4 + c * 4);
        if (!cat) continue;
        const u32 n = LW(cat + 4) < 128 ? LW(cat + 4) : 128;
        for (u32 t = 0; t < n; t++) {
            const u32 idx = LW(cat + 0x10 + t * 4);
            const u32 tune = idx < 128 ? LW(kJukebox + 0x48 + idx * 4) : 0;
            Tune u{(int)c, (int)t, tune ? pc_str(LW(tune)) : std::string(), -1, 0};
            const std::vector<std::string> f = fields(u.name);
            if (music && f.size() > 3 && !f[3].empty()) {
                size_t g = 0;
                while (g < g_genres.size() && g_genres[g] != f[3]) g++;
                if (g == g_genres.size()) {
                    g_genres.push_back(f[3]);
                    g_genre_tunes.emplace_back();
                }
                u.genre = (int)g;
                g_genre_tunes[g].push_back((int)g_tunes.size());
            }
            if (music && f.size() > 4) u.mode = mode_of(f[4]);
            g_tunes.push_back(u);
        }
    }
    Choice ch = defaults();
    const int rows = (int)LW(kAudio + kCount) < kListRoom ? (int)LW(kAudio + kCount) : kListRoom;
    for (int i = 0; i < rows && i < (int)g_tunes.size(); i++) {
        const u32 row = kAudio + kList + (u32)i * 4;
        if ((s8)LB(row) == g_tunes[(size_t)i].cat && (s8)LB(row + 1) == g_tunes[(size_t)i].tune) {
            const int m = (s8)LB(row + 2);
            ch.mode[(size_t)i] = m >= 0 && m <= 5 ? m : 0;
        }
    }
    const u8 bits = LB(kAudio + kGenreBits);
    for (size_t g = 0; g < g_genres.size() && g < 8; g++) ch.on[g] = (bits >> g) & 1;
    const int shown = (s8)LB(kAudio + kGenreShown);
    ch.shown = shown >= 0 && shown < (int)g_genres.size() ? shown : 0;
    const std::string dir = pc_profile_dir_now();
    const bool had_ini = read_ini(dir, ch);
    // The opening films seen to their end start the menus' music on the title, where no profile is chosen yet: with Shuffle on in the
    // profile played last its choices are taken there, or the game's fixed first tune would play. Without Shuffle it does.
    if (dir.empty()) {
        Choice last = ch;
        if (read_ini(pc_profile_dir_last(), last) && last.shuffle) ch = last;
    }
    g_saved = ch;
    g_built = true;
    g_built_dir = dir;
    g_built_sig = cartridge_sig();
    g_edit_screen = 0;
    if (g_snapshot && !had_ini) write_ini(g_saved);
    g_snapshot = false;
    fprintf(stderr, "jukebox: %zu tunes, %zu genres%s\n", g_tunes.size(), g_genres.size(), had_ini ? ", jukebox.ini" : "");
}

void sync()
{
    if (!g_built || g_built_dir != pc_profile_dir_now() || g_built_sig != cartridge_sig()) build();
}

bool genre_on(const Choice &ch, int i)
{
    const int g = g_tunes[(size_t)i].genre;
    if (g >= 0) return ch.on[(size_t)g] != 0;
    return g_genres.empty() || ch.on[0];        // a tune of no genre: its row's genre byte is 0 in the game
}

// ---- the jukebox screen -----------------------------------------------------------------------------------------------------
Choice &edit_for(u32 screen)
{
    sync();
    if (g_edit_screen != screen) {
        g_edit = g_saved;
        g_edit_screen = screen;
    }
    if (g_edit.shown < 0 || g_edit.shown >= (int)g_genres.size()) g_edit.shown = 0;
    return g_edit;
}

const std::vector<int> &shown_tunes(const Choice &ch)
{
    static const std::vector<int> none;
    return g_genres.empty() ? none : g_genre_tunes[(size_t)ch.shown];
}

u32 menu_screen()
{
    const u32 ms = gpw(-0x534c), p = ms ? LW(ms + 0x19c) : 0;    // CurrentMenuSystem
    return p ? LW(LW(p + 0x10) + 0x14) : 0;
}

u32 colour(int r_off)       // Highlight (gp-0x5330) or Grayed (gp-0x5324): R, G, B
{
    return 0x80000000u | gpw(r_off) | gpw(r_off + 4) << 8 | gpw(r_off + 8) << 16;
}

u32 row_key(int kind, int slot) { return LW(kRowKeys + (u32)(kind * 6 + slot) * 4); }

// a C string of the port's where the game's functions can read it
u32 guest_text(const std::string &s)
{
    static u32 buf;
    if (!buf) buf = pc_keep(128);
    const size_t n = s.size() < 127 ? s.size() : 127;
    memcpy(host(buf), s.data(), n);
    SB(buf + (u32)n, 0);
    return buf;
}

void show_playlist(u32 self)
{
    Choice &ch = edit_for(self);
    const std::vector<int> &tunes = shown_tunes(ch);
    const int count = (int)tunes.size();
    const int chosen = (s32)LW(self + sChosen);
    int top = (s32)LW(self + sTop);
    while (chosen >= top + 5 && top + 5 < count) top++;
    while (chosen < top && top >= 0) top--;
    SW(self + sTop, (u32)top);
    const bool on = !g_genres.empty() && ch.on[(size_t)ch.shown];
    const bool focus = LW(self + sFocus) != 0;
    const int visible = count < 6 ? count : 5;
    const u32 scr = menu_screen();
    for (int i = top; i < top + visible; i++) {
        const int slot = i - top;
        if (i < 0 || i >= count) continue;
        const Tune &t = g_tunes[(size_t)tunes[(size_t)i]];
        const u32 name = pc_call(fTrackName, (u32)t.cat, (u32)t.tune), artist = pc_call(fTrackArtist, (u32)t.cat, (u32)t.tune);
        pc_call(fPrintf, scr, row_key(1, slot), kFmtS, artist);
        pc_call(fPrintf, scr, row_key(0, slot), kFmtS, name);
        const int mode = on ? ch.mode[(size_t)tunes[(size_t)i]] : 0;
        // (the port's by a LanguageID too: the row's own string has room for nine letters)
        pc_call(fSetLanguageID, scr, row_key(2, slot), mode == kBothRaces ? (u32)PC_TEXT_BOTH_RACES : LW(kModeLabels + (u32)mode * 4));
        u32 c = 0x808080;
        const bool lit = focus && chosen == i;
        pc_call(fSetVisibility, scr, row_key(3, slot), lit);
        pc_call(fSetVisibility, scr, row_key(4, slot), lit);
        if (lit) c = colour(-0x5330);
        else if (!on) c = colour(-0x5324);
        for (int k = 0; k < 3; k++) pc_call(fSetTextColor, scr, row_key(k, slot), c);       // title, artist, mode
        for (int k = 0; k < 3; k++) pc_call(fSetVisibility, scr, row_key(k, slot), 1);
    }
    for (int slot = visible; slot < 5; slot++)
        for (int k = 0; k < 5; k++) pc_call(fSetVisibility, scr, row_key(k, slot), 0);
    pc_call(fSetVisibility, scr, 0xedf2e4eeu, focus && top != 0);
    pc_call(fSetVisibility, scr, 0x20d73d01u, focus && count >= 5 && top != count - 5);
    // the footer: the screen's copy's row of the menus' first tune, as the game's code reads it
    const s32 fav = (s32)LW(self + sData + kFav);
    if (fav >= 0 && fav < kListRoom) {
        const u32 row = self + sData + kList + (u32)fav * 4;
        const u32 cat = (u32)(s32)(s8)LB(row), tune = (u32)(s32)(s8)LB(row + 1);
        const u32 name = pc_call(fTrackName, cat, tune), artist = pc_call(fTrackArtist, cat, tune);
        pc_call(fPrintf, scr, 0x0b41999au, kFmtSS, name, artist);
    }
    pc_call(fPrintf, scr, 0x52e039f3u, kFmtS, guest_text(g_genres.empty() ? std::string() : g_genres[(size_t)ch.shown]));
    pc_call(fSetTextColor, scr, 0x52e039f3u, focus ? 0x808080u : colour(-0x5330));
    pc_call(fSetVisibility, scr, 0xd1cda594u, !focus);
    pc_call(fSetVisibility, scr, 0x9345e4a7u, !focus);
    pc_shuffle_hint(ch.shuffle);
}

void play_chosen(u32 self)
{
    Choice &ch = edit_for(self);
    const std::vector<int> &tunes = shown_tunes(ch);
    const s32 chosen = (s32)LW(self + sChosen);
    if (chosen < 0 || chosen >= (s32)tunes.size()) return;
    const Tune &t = g_tunes[(size_t)tunes[(size_t)chosen]];
    pc_call(fStartTune, kJukebox, (u32)t.cat, (u32)t.tune, 0);
    g_heard = (u32)t.cat << 8 | (u32)t.tune;    // (not this round's: a scroll down the list plays each row a moment)
}

// the screen's copy of the playlist as the game's code would have it now (for the game's own test of a change when it is left)
void mirror_screen(u32 self) { write_list(self + sData, g_edit, false); }

float preview_seconds(u32 self)
{
    float k;
    const u32 w = gpw(-27884);
    memcpy(&k, &w, 4);
    return (float)(s32)(gpw(-0x4c98) - LW(self + sTicks)) * k;      // RealTimer
}

void handle_event(u32 self, u32 msg, u32 data)
{
    Choice &ch = edit_for(self);
    const int ngenres = (int)g_genres.size();
    const bool on = ngenres && ch.on[(size_t)ch.shown];
    const u32 sound = data + 0xc;
    switch (msg) {
    case 17: {      // left: the copy becomes Fred's, the choices the profile's
        mirror_screen(self);
        const bool changed = pc_call(fDifferentData, self + sData, kAudio, kAudioSize) != 0 || !(g_edit == g_saved);
        if (changed && LW(kAudio - 0x90)) pc_call(fPushScreen, kAutosaveName);     // Fred +4: autosave
        memcpy(host(kAudio), host(self + sData), kAudioSize);
        g_saved = g_edit;
        write_list(kAudio, g_saved, true);
        if (changed) write_ini(g_saved);
        g_edit_screen = 0;
        pc_call(fSetSelection, 5);
        const s32 fav = (s32)LW(kAudio + kFav);
        if (g_saved.shuffle)        // shuffled: no first tune of the footer's, one at random (HOOK_PickNextTune)
            pc_call(fStartAny, kJukebox, 1);
        else if (fav >= 0 && fav < (s32)g_tunes.size() && fav < kListRoom && genre_on(g_saved, fav) && g_saved.mode[(size_t)fav] != 0)
            pc_call(fStartTune, kJukebox, (u32)g_tunes[(size_t)fav].cat, (u32)g_tunes[(size_t)fav].tune, 1);
        else
            pc_call(fStartAny, kJukebox, 1);
        break;
    }
    case 15:        // the genre on or off
        if (!ngenres) {
            SW(sound, 0);
            break;
        }
        ch.on[(size_t)ch.shown] ^= 1;
        if (!ch.on[(size_t)ch.shown]) {
            SW(self + sFocus, 0);
            SW(self + sTop, 0);
            SW(self + sChosen, 0);
        }
        mirror_screen(self);
        SW(sound, 5);
        show_playlist(self);
        break;
    case 6:
    case 7: {       // Left / Right: the chosen tune's mode, or the genre
        const int d = msg == 6 ? -1 : 1;
        if (LW(self + sFocus)) {
            const std::vector<int> &tunes = shown_tunes(ch);
            const s32 chosen = (s32)LW(self + sChosen);
            if (chosen >= 0 && chosen < (s32)tunes.size()) {
                int &m = ch.mode[(size_t)tunes[(size_t)chosen]];
                m = next_mode(m, d);
            }
        } else if (ngenres) {
            int g = ch.shown + d;
            ch.shown = g < 0 ? ngenres - 1 : g >= ngenres ? 0 : g;
            SW(self + sChosen, 0);
        }
        mirror_screen(self);
        SW(sound, msg == 6 ? 1 : 2);
        show_playlist(self);
        break;
    }
    case 8:
    case 9: {       // Up / Down: along the list; up from its first row back to the genre, down from the genre into the list
        const int d = msg == 8 ? -1 : 1;
        if (LW(self + sFocus)) {
            const s32 chosen = (s32)LW(self + sChosen);
            if (msg == 8 && chosen == 0 && LW(self + sTop) == 0) {
                SW(self + sFocus, 0);
                pc_call(fStop, kJukebox);
                show_playlist(self);
                break;
            }
            s32 to = chosen + d;
            if (to < 0 || to >= (s32)shown_tunes(ch).size()) to = chosen;
            if (to == chosen) {
                SW(sound, 0);
                break;
            }
            SW(self + sChosen, (u32)to);
            SW(sound, msg == 8 ? 3 : 4);
            SW(self + sTicks, gpw(-0x4c98));
            SW(self + sPending, 1);
            show_playlist(self);
        } else if (msg == 9) {
            if (on) {
                SW(self + sFocus, 1);
                show_playlist(self);
                SW(self + sPending, 1);
                SW(self + sTicks, gpw(-0x4c98));
            } else {
                SW(sound, 6);
            }
        } else {
            SW(sound, 0);
        }
        break;
    }
    case 18:        // a tick: the chosen tune half a second after the move, and again after 30 s if the player stopped
        if (preview_seconds(self) > 0.5f && LW(self + sPending)) {
            SW(self + sPending, 0);
            play_chosen(self);
        }
        if (preview_seconds(self) > 30.0f) {
            pc_call(fUpdate, kJukebox);
            if (LW(kJukebox + 0x2274) != 2 && !pc_call(fIsFading, kJukebox)) play_chosen(self);
        }
        break;
    case 10:        // Square (X on an Xbox pad, Space on the keyboard, a click on the hint): Shuffle on or off
        ch.shuffle = !ch.shuffle;
        SW(sound, 5);
        show_playlist(self);
        break;
    case 1:
    case 13:
        SW(sound, 0);
        break;
    default:
        break;
    }
}

} // namespace

// A finger's tap on the jukebox's list (pcmenu.cpp, mouse_frame; the user, 2026-12-16: "adapt every place of the menus to a finger"):
// the list's rows are the screen's own, no menu's, so the pointer had only the genre. pc_jukebox_row_key: the objects of a shown
// row (kind 0 its title, 1 its artist; slot 0..4). pc_jukebox_row_step: the press that takes the choice one step towards the row
// shown in `slot` (-1: the genre above the list), as the pad's Up and Down do it here (handle_event 8 / 9): +1 Down, -1 Up,
// 0 there (or no such row, or the genre is off: no list to enter).
unsigned pc_jukebox_row_key(int kind, int slot) { return row_key(kind, slot); }
int pc_jukebox_row_step(int slot)
{
    const u32 self = g_edit_screen;
    if (!self || !g_pc_ctx) return 0;
    const bool focus = LW(self + sFocus) != 0;
    if (slot < 0) return focus ? -1 : 0;
    const int count = (int)shown_tunes(g_edit).size();
    const int top = (s32)LW(self + sTop), chosen = (s32)LW(self + sChosen), target = top + slot;
    if (slot > 4 || target < 0 || target >= count) return 0;
    if (!focus) return !g_genres.empty() && g_edit.on[(size_t)g_edit.shown] ? 1 : 0;
    return target > chosen ? 1 : target < chosen ? -1 : 0;
}

// ---- the hooks ----------------------------------------------------------------------------------------------------------------

// sound::jukebox::SetSelection (0x1af050: 4 races, 5 menus): each tune of the cartridge on or off by its mode and its genre.
void HOOK_SetSelection__Q25sound7jukeboxi(Ctx &c, void (*)(Ctx &))
{
    g_pc_ctx = &c;
    const s32 where = (s32)c.r[4].w[0];
    if (!gpw(-0x5a08)) return;                  // MusicEnabled
    sync();
    pc_call(fSetCategory, kJukebox, (u32)where);
    const int col = where == 4 ? ((s32)LW(kMaxCops) > 0 ? 2 : 1) : where == 5 ? 0 : -1;
    for (size_t i = 0; i < g_tunes.size(); i++) {
        const bool play = plays(g_saved.mode[i], col) && genre_on(g_saved, (int)i);
        pc_call(play ? fSetTuneOn : fSetTuneOff, kJukebox, (u32)g_tunes[i].cat, (u32)g_tunes[i].tune);
    }
}

// sound::jukebox::Start (0x1aeab0, hooked as JukeboxStart in pcsettings.cpp, which calls this): the first tune of the menus or of a
// race is one of Fred's rows (_GetFavouriteTrack: 5, 14 or 7), played if its genre is on and its mode is not 0. The game reads the
// row's genre byte and Fred's genre bits; for the call those say what the port's choices say (a genre past the eighth has no bit),
// and they are put back after it.
// With Shuffle on nothing has a first tune, neither the menus nor the races; with it off all is the game's (the user, 2026-12-24).
void jukebox_start(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (!gpw(-0x5a08)) {
        orig(c);
        return;
    }
    sync();
    u8 kept[kAudioSize];
    memcpy(kept, host(kAudio), kAudioSize);
    const int n = (int)g_tunes.size() < kListRoom ? (int)g_tunes.size() : kListRoom;
    for (int i = 0; i < kListRoom; i++) {
        const u32 row = kAudio + kList + (u32)i * 4;
        if (i < n) {
            SB(row + 0, (u8)g_tunes[(size_t)i].cat);
            SB(row + 1, (u8)g_tunes[(size_t)i].tune);
        }
        // (shuffled: no row is a first tune, so the game starts one of its own, HOOK_PickNextTune's)
        SB(row + 2, i < n && !g_saved.shuffle && genre_on(g_saved, i) && g_saved.mode[(size_t)i] ? 1 : 0);
        SB(row + 3, 0);
    }
    SB(kAudio + kGenreBits, 1);
    // The game's first start with no first tune (once a session: "static bool FirstTime") first Advances bRandom(the tunes' count)
    // times, each a tune started and stopped by the next, and then starts one more. Shuffled, each of those was a tune of the round
    // that nobody heard, and the first round ran short (the stand, 2026-12-08: after 7 of 8, a repeat after 3). The round is kept
    // as it was before the call, with only the tune that plays now added.
    const std::vector<u32> round = g_played;
    const u32 picks = g_picks;
    orig(c);
    if (g_picks - picks > 1 && g_heard != ~0u) {
        const bool again = std::find(round.begin(), round.end(), g_heard) != round.end();
        g_played = again ? std::vector<u32>() : round;      // (a round that ended among them: the new one starts here)
        g_played.push_back(g_heard);
    }
    memcpy(host(kAudio), kept, kAudioSize);
}

// cJukeboxPlayer::PickNextTune (0x27eca8: the player, &category, &tune; true when one is found): the tune after the one that
// played. The game's goes in order: from the category after the current one (+0x22a0), the first that is on (+8), the first tune
// on (the tune's +4) after the category's current one (+12), and those two become the current ones. Every next tune comes from
// here (StartPlaying, from Advance, Start(continuous) and Update at a tune's end), so the menus and the races played the
// cartridge from top to bottom (issue 61, 2026-12-08). With Shuffle on (the jukebox screen's Square) the next is any tune that is
// on in any category that is on, by the host's random numbers (none of the game's are drawn), each once before any comes again,
// and never the one that just played while another can be.
void HOOK_PickNextTune__14cJukeboxPlayerRUiT1(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    if (!g_built || !g_saved.shuffle) {
        orig(c);
        return;
    }
    const u32 self = c.r[4].w[0], out_cat = c.r[5].w[0], out_tune = c.r[6].w[0];
    const u32 ncat = LW(self) < 16 ? LW(self) : 16;
    struct Pick { u32 cat, tune; };
    std::vector<Pick> all;
    for (u32 ci = 0; ci < ncat; ci++) {
        const u32 cat = LW(self + 4 + ci * 4);
        if (!cat || !LW(cat + 8)) continue;
        const u32 n = LW(cat + 4) < 128 ? LW(cat + 4) : 128;
        for (u32 ti = 0; ti < n; ti++) {
            const u32 idx = LW(cat + 16 + ti * 4), tune = idx < 128 ? LW(self + 0x48 + idx * 4) : 0;
            if (tune && LW(tune + 4)) all.push_back({ci, ti});
        }
    }
    if (all.empty()) {
        c.r[2].d[0] = 0;
        return;
    }
    static std::mt19937 rng{std::random_device{}()};
    std::vector<u32> &played = g_played;
    // the one heard last: this hook's last pick, or a tune the jukebox screen played since (play_chosen). Not the game's cursor
    // (+0x22a0, the category's +12), which a tune started by name leaves where it was (the stand: after a preview, the previewed
    // tune came next once in 8).
    const u32 last = g_heard;
    const auto pool = [&](bool skip_played) {
        std::vector<Pick> v;
        for (const Pick &p : all) {
            const u32 key = p.cat << 8 | p.tune;
            if (all.size() > 1 && key == last) continue;
            if (skip_played && std::find(played.begin(), played.end(), key) != played.end()) continue;
            v.push_back(p);
        }
        return v;
    };
    std::vector<Pick> v = pool(true);
    if (v.empty()) {                        // all played: a new round
        played.clear();
        v = pool(false);
    }
    const Pick p = v[std::uniform_int_distribution<size_t>(0, v.size() - 1)(rng)];
    played.push_back(p.cat << 8 | p.tune);
    g_heard = p.cat << 8 | p.tune;
    g_picks++;
    SW(out_cat, p.cat);
    SW(self + 0x22a0, p.cat);
    SW(out_tune, p.tune);
    SW(LW(self + 4 + p.cat * 4) + 12, p.tune);
    c.r[2].d[0] = 1;
}

// GenreMgr::Populate (0x1ef240: the manager, the data): the genres are the port's. The data's rows get their genre bytes as the game
// gives them (the genres past the eighth share the last bit); the manager's arrays are left empty (the screen is the port's).
void HOOK_Populate__8GenreMgrP22DataAudioOptionsScreen(Ctx &c, void (*)(Ctx &))
{
    g_pc_ctx = &c;
    const u32 mgr = c.r[4].w[0], data = c.r[5].w[0];
    sync();
    SW(mgr, 0);
    const int rows = (int)LW(data + kCount) < kListRoom ? (int)LW(data + kCount) : kListRoom;
    for (int i = 0; i < rows && i < (int)g_tunes.size(); i++)
        if (g_tunes[(size_t)i].genre >= 0) SB(data + kList + (u32)i * 4 + 3, (u8)(g_tunes[(size_t)i].genre < 8 ? g_tunes[(size_t)i].genre : 7));
}

// DataAudioOptionsScreen::InitWithDefaults (0x1ef1c8): Fred as a new profile has it; the list is made again from it.
void HOOK_InitWithDefaults__22DataAudioOptionsScreen(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    g_built = false;
}

// MemcardTester::OverwriteFred (0x245d30): a save (or a new profile's Fred) is put in place; its SetSoundFromAudioOptions asks the
// jukebox at once, and the list is made from it. A profile with no jukebox.ini yet gets one, from the save's rows.
void HOOK_OverwriteFred__13MemcardTester(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    g_built = false;
    g_snapshot = true;
    orig(c);
    g_pc_ctx = &c;
    sync();
    g_snapshot = false;
}

// sound::jukebox::SetDefaults (0x1af1e0: data): Audio's Defaults, on the screen's copy of Fred's (it is Fred's when Audio is left, and
// Options has no way to leave without keeping it): every tune's mode its name's, every genre on, the first shown.
void HOOK_JukeboxSetDefaults(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    orig(c);
    sync();
    g_saved = defaults();
    write_ini(g_saved);
}

// The jukebox screen: its constructor (0x1f02d8) copies Fred's data and draws the list; the choices are the port's from here until
// the screen is left.
// Its Help (F1) is the list of LanguageIDs in its FlailerScreenConfig (0x31ae78, +52 HelpMenuItems; the game's list at 0x31a648:
// 802220 select, 802221 adjust, 802223 L1 the genre on / off, 802224 back), here with the port's line for Shuffle before Back
// (the user, 2026-12-08: "add it to Help"). The game's own Square line, 802222 "Designate favorite song", is no part of its list.
void HOOK___18JukeBoxMusicScreeni(Ctx &c, void (*orig)(Ctx &))
{
    g_pc_ctx = &c;
    static u32 help;
    if (!help) {
        help = pc_keep(32);
        const u32 lines[] = {802220, 802221, 802223, (u32)PC_HELP_SHUFFLE, 802224, 0};
        for (u32 i = 0; i < 6; i++) SW(help + i * 4, lines[i]);
    }
    if (LW(0x31ae78 + 12) == 0x1f1220) SW(0x31ae78 + 52, help);      // (the config is the jukebox's: its Callback)
    g_edit_screen = 0;
    edit_for(c.r[4].w[0]);
    orig(c);
}

void HOOK_ShowPlaylist__18JukeBoxMusicScreen(Ctx &c, void (*)(Ctx &))
{
    g_pc_ctx = &c;
    show_playlist(c.r[4].w[0]);
}

void HOOK_PlayCurrentSelectedSong__18JukeBoxMusicScreen(Ctx &c, void (*)(Ctx &))
{
    g_pc_ctx = &c;
    play_chosen(c.r[4].w[0]);
}

void HOOK_HandleEvent__18JukeBoxMusicScreeniP18ScreenCallbackData(Ctx &c, void (*)(Ctx &))
{
    g_pc_ctx = &c;
    handle_event(c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]);
}
