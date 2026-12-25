// Runs a world::Envelope for one voice, sample by sample.
#pragma once
#include <cstdint>
#include <span>

#include "world/sound.h"

namespace audio {

class EnvelopeRun {
public:
    void begin(const world::Envelope &envelope, int rate);
    void change(const world::Envelope &envelope);       // goes on from the level it is at
    void release();
    void fill(std::span<float> levels);                 // the next levels; 0 once it is over
    bool over() const { return stage_ == Stage::over; }
    bool released() const { return stage_ == Stage::release || over(); }
    float level() const { return level_; }

private:
    enum class Stage { attack, decay, fade, release, over };
    void enter(Stage stage);
    void next_stage();

    world::Envelope envelope_;
    int rate_ = 48000;
    Stage stage_ = Stage::over;
    float level_ = 0, from_ = 0, to_ = 0;
    std::int64_t at_ = 0, frames_ = 0;                  // of the stage; below 0: it holds
    bool curved_ = false;
    float curve_ = 1, keep_ = 1;                        // a curved stage's way still to go, and how much of it each sample leaves
};

} // namespace audio
