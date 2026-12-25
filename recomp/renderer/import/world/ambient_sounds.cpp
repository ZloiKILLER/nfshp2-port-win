#include "import/world/ambient_sounds.h"

#include <algorithm>
#include <format>

namespace disc {
namespace {

constexpr std::uint32_t kReverb = 0x38010, kLoop = 0x38020, kOneShot = 0x38030;
constexpr std::int32_t kMostInArea = 4096;              // points or triangles: more is a broken record

// Reads a record from its start to its end.
class Line {
public:
    explicit Line(std::span<const std::byte> bytes) : r_(bytes) {}

    std::string text() { return r_.text(step(32), 32); }
    std::int32_t whole() { return r_.s32(step(4)); }
    float number() { return r_.f32(step(4)); }
    core::Vec2 point()
    {
        const float x = number();
        return {x, number()};
    }
    std::int32_t count()
    {
        const std::int32_t n = whole();
        good_ = good_ && n >= 0 && n <= kMostInArea;
        return good_ ? n : 0;
    }
    world::SoundArea area()
    {
        world::SoundArea a;
        for (std::int32_t i = count(); i > 0; --i) a.points.push_back(point());
        for (std::int32_t i = count() * 3; i > 0; --i) {
            const std::int32_t corner = whole();
            good_ = good_ && corner >= 0 && corner < static_cast<std::int32_t>(a.points.size());
            a.triangles.push_back(static_cast<std::uint32_t>(corner));
        }
        return a;
    }
    bool good() const { return good_ && r_.good(); }

private:
    std::size_t step(std::size_t bytes) { return std::exchange(at_, at_ + bytes); }

    Record r_;
    std::size_t at_ = 0;
    bool good_ = true;
};

// Each scenery has a bank of its own; the first digit of a track's number names the scenery.
std::string bank_of_track(int number)
{
    switch (number / 10) {
    case 1: return "PARKLAND";
    case 2: return "DESERT";
    case 3: return "GREECE";
    case 4: return "ALPINE";
    case 6: return "TROPICS";
    default: return {};
    }
}

world::ReverbArea read_reverb(Line &line)
{
    world::ReverbArea reverb;
    reverb.name = line.text();
    reverb.amount = static_cast<float>(line.whole()) / 100.0f;
    reverb.area = line.area();
    for (std::int32_t i = line.count(); i > 0; --i) {
        world::ReverbArea::Whoosh whoosh;
        whoosh.sample = line.text();
        whoosh.period = line.number();
        whoosh.period_spread = line.number();
        reverb.whooshes.push_back(std::move(whoosh));
    }
    return reverb;
}

world::LoopingAmbient read_loop(Line &line)
{
    world::LoopingAmbient loop;
    loop.name = line.text();
    loop.sample = line.text();
    loop.fade_in = line.number();
    loop.fade_out = line.number();
    loop.has_source = line.whole() != 0;
    loop.source = line.point();
    loop.source_falloff = line.number();
    loop.area = line.area();
    if (line.good() && loop.has_source && loop.area.holds(loop.source)) {
        loop.in_ball = true;
        for (core::Vec2 p : loop.area.points) loop.ball_radius = std::max(loop.ball_radius, core::length(p - loop.source));
    }
    return loop;
}

world::OneShotAmbient read_one_shot(Line &line)
{
    world::OneShotAmbient shot;
    shot.name = line.text();
    shot.sample = line.text();
    shot.period = line.number();
    shot.period_spread = line.number();
    shot.octaves = line.number();
    shot.octaves_spread = line.number();
    const float degrees = line.number();
    using From = world::OneShotAmbient::From;
    shot.from = degrees == 0 ? From::ahead : degrees == 360 ? From::both_sides : From::any_side;
    shot.area = line.area();
    return shot;
}

} // namespace

core::Result<world::Soundscape> read_soundscape(const ChunkIndex &file, int track)
{
    world::Soundscape sounds;
    sounds.bank = bank_of_track(track);
    bool good = true;
    auto read_all = [&](std::uint32_t id, auto read, auto &list) {
        for (const Chunk &chunk : file.all(id)) {
            Line line(chunk.body);
            list.push_back(read(line));
            good = good && line.good();
        }
    };
    read_all(kReverb, read_reverb, sounds.reverbs);
    read_all(kLoop, read_loop, sounds.loops);
    read_all(kOneShot, read_one_shot, sounds.one_shots);
    if (!good) return core::Error{"the sounds of the surroundings are cut short"};
    return sounds;
}

} // namespace disc
