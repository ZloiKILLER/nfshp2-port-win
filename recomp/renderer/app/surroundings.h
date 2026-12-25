// The sounds of a track's surroundings: the sea, a waterfall, birds, and the echo of a tunnel, by where the camera is.
#pragma once
#include <cstdint>
#include <vector>

#include "app/ground_map.h"
#include "audio/mixer.h"
#include "world/soundscape.h"

namespace app {

class Surroundings {
public:
    // All three outlive it. `bank`: the mixer's, of scape.bank.
    Surroundings(audio::Mixer &mixer, audio::BankId bank, const world::Soundscape &scape, const GroundMap &ground);
    ~Surroundings();
    Surroundings(const Surroundings &) = delete;
    Surroundings &operator=(const Surroundings &) = delete;

    void step(core::Vec3 ear, core::Vec3 forward, double seconds);

private:
    struct Loop {
        audio::SampleId sample;
        audio::VoiceId voice;
        bool inside = false;
    };
    struct Shot {
        audio::SampleId sample;
        bool inside = false;
        double left = 0;                                // seconds to the next one
    };
    void step_loop(const world::LoopingAmbient &what, Loop &loop, core::Vec3 ear, core::Vec3 forward);
    void step_shot(const world::OneShotAmbient &what, Shot &shot, core::Vec3 ear, double seconds);
    void call(const world::OneShotAmbient &what, Shot &shot);
    void step_echo(core::Vec3 ear);
    float dice();                                       // 0..1

    audio::Mixer &mixer_;
    const world::Soundscape &scape_;
    const GroundMap &ground_;
    std::vector<Loop> loops_;
    std::vector<Shot> shots_;
    bool echoes_ = false;
    std::uint32_t seed_ = 1;
};

} // namespace app
