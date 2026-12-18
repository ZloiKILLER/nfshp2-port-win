// The engine's pitch as the car's own table has it (the mod tool's Underground engines, the user 2026-12-04: "the engines' pitch
// and rate, that will not do").
//
// How the game does it (retail SLUS_203.62). PlayerEngineSound::UpdateEngine (0x210bf8) plays each of the car's twelve engine
// voices (load/coast x engine/exhaust x three rpm bands) at
//     cents = bias (+472) + detune[voice] (+6944 + 20 * voice) + (((n - 64) * scale (+468)) >> 6),   n = (s8)(idx * 127 / 440)
// over the sample's own rate, pitch = cents / 1200 octaves (SetPitch 0x20fc18 -> bSample::SetPitch, CalcPitch from the patch's
// rate), idx (+462, which UpdateEngine copies to +464 first) the engine's rpm as 0..440 of the car type's MaxRPM (+696). Init
// (0x20ffc0) copies scale, bias and the detunes from the car type (+868, +870, +872); nothing else reads those fields.
//
// A line in cents over rpm: HP2's own engines were recorded for it. Another game's engine is not: Underground's pitch is a line in
// ratio over rpm, and the best line in cents misses it by about a semitone. So when the car's bank has a table next to it,
// data\SOUND\<bank>.PIT ("HP2P", u16 version 1, voices 12, points, step in rpm, then voices x points s16 cents from 0 rpm; the
// mod tool writes it, hp2u1engine.py), the port sets scale and bias to 0 and each voice's detune to the table's cents at the
// engine's rpm for the call, so that the game's own code plays that pitch; the fields go back as they were after it. Without a
// table, and for every car of the game's own, nothing changes. The PS2 never reads the table.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "host.h"
#include "ps2.h"

namespace {

const u32 kCar = 32, kIdx = 462, kScale = 468, kBias = 472, kDetune = 6944, kVoiceStride = 20;
const u32 kTypeOfCar = 12, kBankName = 816, kMaxRpm = 696;
const int kVoices = 12, kIdxTop = 440;

struct Table {
    int points = 0, step = 0;
    std::vector<s16> cents;     // voices x points
    std::filesystem::file_time_type when;
    std::chrono::steady_clock::time_point seen;     // when the file's time was last looked at
};

std::mutex g_lock;
std::map<std::string, Table> g_tables;      // by bank name; points 0 = none

std::filesystem::path table_path(const std::string &bank)
{
    return std::filesystem::path(host_exe_dir()) / "data" / "SOUND" / (bank + ".PIT");
}

Table load(const std::string &bank)
{
    Table t;
    std::error_code ec;
    const auto path = table_path(bank);
    t.when = std::filesystem::last_write_time(path, ec);
    if (ec) return t;
    std::ifstream f(path, std::ios::binary);
    u8 head[12];
    u16 ver = 0, voices = 0, points = 0, step = 0;
    if (f.read((char *)head, 12) && !memcmp(head, "HP2P", 4)) {
        memcpy(&ver, head + 4, 2), memcpy(&voices, head + 6, 2), memcpy(&points, head + 8, 2), memcpy(&step, head + 10, 2);
        if (ver == 1 && voices == kVoices && points >= 2 && step > 0) {
            std::vector<s16> c((size_t)voices * points);
            if (f.read((char *)c.data(), (std::streamsize)(2 * c.size()))) t.points = points, t.step = step, t.cents = std::move(c);
        }
    }
    if (!t.points) fprintf(stderr, "engine pitch: %s is not a pitch table, not used\n", path.string().c_str());
    return t;
}

// The car's table, or null; the file's time looked at again every two seconds (a conversion while the game runs)
const Table *table_for(const std::string &bank)
{
    std::lock_guard<std::mutex> hold(g_lock);
    const auto now = std::chrono::steady_clock::now();
    auto it = g_tables.find(bank);
    if (it != g_tables.end() && now - it->second.seen > std::chrono::seconds(2)) {
        it->second.seen = now;
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(table_path(bank), ec);
        if (ec ? it->second.points != 0 : when != it->second.when) g_tables.erase(it), it = g_tables.end();
    }
    if (it == g_tables.end()) {
        it = g_tables.emplace(bank, load(bank)).first;
        it->second.seen = now;
        if (it->second.points) fprintf(stderr, "engine pitch: %s plays its own pitch table\n", bank.c_str());
    }
    return it->second.points ? &it->second : nullptr;
}

} // namespace

void HOOK_UpdateEngine__17PlayerEngineSound(Ctx &c, void (*orig)(Ctx &))
{
    const u32 self = c.r[4].w[0];
    const u32 car = self ? LW(self + kCar) : 0;
    const u32 type = car ? LW(car + kTypeOfCar) : 0;
    char name[33] = {};
    if (type) memcpy(name, host(type + kBankName), 32);
    const Table *t = name[0] ? table_for(name) : nullptr;
    if (!t) {
        orig(c);
        return;
    }
    float max_rpm;
    const u32 w = LW(type + kMaxRpm);
    memcpy(&max_rpm, &w, 4);
    int idx = (s16)LH(self + kIdx);
    idx = idx < 0 ? 0 : idx > kIdxTop ? kIdxTop : idx;
    const float at = std::fmax(0.0f, idx / (float)kIdxTop * max_rpm / t->step);
    const int k = std::min((int)at, t->points - 2);
    const float f = std::fmin(at - k, 1.0f);
    const u32 scale = LW(self + kScale), bias = LW(self + kBias);
    u32 detune[kVoices];
    SW(self + kScale, 0);
    SW(self + kBias, 0);
    for (int v = 0; v < kVoices; v++) {
        const u32 a = self + kDetune + kVoiceStride * (u32)v;
        detune[v] = LW(a);
        const s16 *row = &t->cents[(size_t)v * t->points];
        SW(a, (u32)(s32)std::lround(row[k] + (row[k + 1] - row[k]) * f));
    }
    orig(c);
    SW(self + kScale, scale);
    SW(self + kBias, bias);
    for (int v = 0; v < kVoices; v++) SW(self + kDetune + kVoiceStride * (u32)v, detune[v]);
}
