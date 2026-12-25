#include "audio/envelope.h"

#include <algorithm>
#include <cmath>

namespace audio {
namespace {
constexpr float kCurveEnd = 0.001f;                     // what is left of a curved stage's way when it is cut off
}

void EnvelopeRun::begin(const world::Envelope &envelope, int rate)
{
    envelope_ = envelope;
    rate_ = rate;
    level_ = 0;
    enter(Stage::attack);
}

void EnvelopeRun::change(const world::Envelope &envelope)
{
    envelope_ = envelope;
    if (stage_ != Stage::over) enter(stage_ == Stage::fade && level_ > envelope.sustain ? Stage::decay : stage_);
}

void EnvelopeRun::release()
{
    if (!released()) enter(Stage::release);
}

void EnvelopeRun::enter(Stage stage)
{
    stage_ = stage;
    if (stage == Stage::over) {
        level_ = 0;
        return;
    }
    const world::EnvelopeStage &s = stage == Stage::attack ? envelope_.attack
                                    : stage == Stage::decay ? envelope_.decay
                                    : stage == Stage::fade  ? envelope_.fade
                                                            : envelope_.release;
    from_ = level_;
    to_ = stage == Stage::attack ? 1.0f : stage == Stage::decay ? std::clamp(envelope_.sustain, 0.0f, 1.0f) : 0.0f;
    at_ = 0;
    const bool holds = s.seconds < 0 && stage != Stage::release;        // a stopped sound has to end
    frames_ = holds ? -1 : std::llround(static_cast<double>(std::max(s.seconds, 0.0f)) * rate_);
    curved_ = s.curved;
    curve_ = 1;
    keep_ = frames_ > 0 ? std::pow(kCurveEnd, 1.0f / static_cast<float>(frames_)) : 0.0f;
    if (frames_ == 0 || (from_ == to_ && frames_ > 0 && stage != Stage::attack)) next_stage();
}

void EnvelopeRun::next_stage()
{
    level_ = to_;
    if (stage_ == Stage::attack) enter(Stage::decay);
    else if (stage_ == Stage::decay && level_ > 0) enter(Stage::fade);
    else enter(Stage::over);
}

void EnvelopeRun::fill(std::span<float> levels)
{
    std::size_t i = 0;
    while (i < levels.size() && !over()) {
        if (frames_ < 0) {                              // it holds
            std::fill(levels.begin() + static_cast<std::ptrdiff_t>(i), levels.end(), level_);
            return;
        }
        const std::size_t count = std::min(levels.size() - i, static_cast<std::size_t>(frames_ - at_));
        if (curved_) {
            const float whole = (from_ - to_) / (1 - kCurveEnd);
            for (std::size_t k = 0; k < count; ++k) {
                curve_ *= keep_;
                levels[i + k] = to_ + whole * (curve_ - kCurveEnd);
            }
        } else {
            const float step = (to_ - from_) / static_cast<float>(frames_);
            for (std::size_t k = 0; k < count; ++k) levels[i + k] = from_ + step * static_cast<float>(at_ + 1 + static_cast<std::int64_t>(k));
        }
        i += count;
        at_ += static_cast<std::int64_t>(count);
        level_ = std::clamp(levels[i - 1], 0.0f, 1.0f);
        if (at_ == frames_) next_stage();
    }
    std::fill(levels.begin() + static_cast<std::ptrdiff_t>(i), levels.end(), 0.0f);
}

} // namespace audio
