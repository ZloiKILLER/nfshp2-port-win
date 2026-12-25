// What a track sounds like by place: reverb areas and the sounds of the surroundings.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/math.h"

namespace world {

struct SoundArea {                      // an outline on the ground, and triangles over it
    std::vector<core::Vec2> points;
    std::vector<std::uint32_t> triangles;               // three points each

    bool holds(core::Vec2 p) const
    {
        for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
            const core::Vec2 a = points[triangles[i]], b = points[triangles[i + 1]], c = points[triangles[i + 2]];
            auto side = [p](core::Vec2 from, core::Vec2 to) { return (to.x - from.x) * (p.y - from.y) - (to.y - from.y) * (p.x - from.x); };
            const float x = side(a, b), y = side(b, c), z = side(c, a);
            if ((x >= 0 && y >= 0 && z >= 0) || (x <= 0 && y <= 0 && z <= 0)) return true;
        }
        return false;
    }
};

struct ReverbArea {                     // a tunnel, a canyon
    std::string name;
    float amount = 0;                   // 0..1
    SoundArea area;
    struct Whoosh {                     // a sound played now and then while passing
        std::string sample;
        float period = 0, period_spread = 0;            // seconds
    };
    std::vector<Whoosh> whooshes;
};

struct LoopingAmbient {                 // a waterfall, a crowd: a loop that fades in within its area
    std::string name, sample;
    float fade_in = 0, fade_out = 0;    // seconds
    SoundArea area;
    bool has_source = false;            // it comes from a point, louder nearer to it
    core::Vec2 source;
    float source_falloff = 0;
    bool in_ball = false;               // heard within ball_radius of the source instead of within the area
    float ball_radius = 0;
};

struct OneShotAmbient {                 // a bird, a gull: at random moments, from random sides
    std::string name, sample;
    float period = 0, period_spread = 0;                // seconds; a spread is all told, half of it to either side
    float octaves = 0, octaves_spread = 0;              // higher than recorded
    enum class From : std::uint8_t { ahead, any_side, both_sides } from = From::ahead;
    SoundArea area;
};

struct Soundscape {
    std::string bank;                   // the sound bank its samples are in
    std::vector<ReverbArea> reverbs;
    std::vector<LoopingAmbient> loops;
    std::vector<OneShotAmbient> one_shots;
};

} // namespace world
