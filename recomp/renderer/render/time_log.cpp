#include "render/time_log.h"

#include <algorithm>
#include <format>
#include <utility>

namespace render {
namespace {

constexpr double kEvery = 10;           // seconds

std::string passes(const FrameTimes &t, double pictures)
{
    std::string out;
    for (const FrameTimes::Pass &p : t.passes) out += std::format(" {} {:.2f}", p.name, p.gpu_ms / pictures);
    return out;
}

std::string smoke(const FrameTimes &t, double pictures) { return std::format("smoke over {:.1f} screens, {:.1f} of them smaller", t.smoke / pictures, t.smoke_smaller / pictures); }

} // namespace

void TimeLog::planned(double ms)
{
    ++steps_;
    plan_ms_ += ms;
    longest_plan_ms_ = std::max(longest_plan_ms_, ms);
}

std::vector<std::string> TimeLog::add(const FrameTimes &t, double now)
{
    if (since_ < 0) since_ = now;
    ++pictures_;
    sum_.cpu_ms += t.cpu_ms;
    sum_.card_wait_ms += t.card_wait_ms;
    sum_.window_wait_ms += t.window_wait_ms;
    sum_.show_ms += t.show_ms;
    sum_.gpu_ms += t.gpu_ms;
    sum_.gpu_free_ms += t.gpu_free_ms;
    sum_.smoke += t.smoke;
    sum_.smoke_smaller += t.smoke_smaller;
    draws_ += t.draws;
    triangles_ += t.triangles;
    for (const FrameTimes::Pass &p : t.passes) {
        const auto it = std::find_if(sum_.passes.begin(), sum_.passes.end(), [&](const FrameTimes::Pass &q) { return q.name == p.name; });
        if (it != sum_.passes.end()) it->gpu_ms += p.gpu_ms;
        else sum_.passes.push_back(p);
    }
    if (pictures_ == 1 || t.gpu_ms > heaviest_.gpu_ms) heaviest_ = t;
    if (now - since_ < kEvery) return {};

    const double n = pictures_, steps = std::max(steps_, 1);
    const FrameTimes &s = sum_, &h = heaviest_;
    std::vector<std::string> lines{
        std::format("{:.0f} pictures a second; processor {:.2f} ms, card {:.2f} ms:{}; {:.0f} draws, {:.0f} triangles", n / (now - since_), s.cpu_ms / n, s.gpu_ms / n, passes(s, n),
                    static_cast<double>(draws_) / n, static_cast<double>(triangles_) / n),
        std::format("  waited {:.2f} for the card, {:.2f} for the window, shown in {:.2f}; a step planned in {:.2f}, at most {:.2f}; the card was free {:.2f} between pictures; {}",
                    s.card_wait_ms / n, s.window_wait_ms / n, s.show_ms / n, plan_ms_ / steps, longest_plan_ms_, s.gpu_free_ms / n, smoke(s, n)),
        std::format("  the heaviest: card {:.2f} ms:{}; processor {:.2f} ms, waited {:.2f} for the card, {:.2f} for the window, shown in {:.2f}; the card was free {:.2f} before it; {}; {} draws, {} triangles",
                    h.gpu_ms, passes(h, 1), h.cpu_ms, h.card_wait_ms, h.window_wait_ms, h.show_ms, h.gpu_free_ms, smoke(h, 1), h.draws, h.triangles)};
    *this = {};
    since_ = now;
    return lines;
}

} // namespace render
