#include "audio/room.h"

#include <algorithm>
#include <cmath>

namespace audio {
namespace {

constexpr double kDesignRate = 24000;                   // Hz: the places below are counted at it
constexpr float kAnswer = 0.5f;                         // of the room at volume 1
constexpr std::size_t kLongest = 32768;                 // samples of the farthest place

// Places in samples, left and right. A sound goes in at `same` (its own side) and `cross` (the other one) and comes back off the wall
// from `..._from`; `echo` reads four times; `smear` are the two last stages.
struct Plan {
    int same[2], same_from[2], cross[2], cross_from[2];
    int echo[4][2];
    int smear[2][2], smear_back[2];
    float echo_gain[4], smear_gain[2];
    float softness, wall;                               // 1: nothing is lost; how much the wall gives back, turned over if below 0
};

constexpr Plan kRoom = {{4952, 3276}, {3288, 1756}, {3284, 1752}, {3280, 1748}, {{4032, 2204}, {3536, 1980}, {3280, 1748}, {3280, 1748}},
                        {{1744, 1240}, {736, 368}}, {500, 364}, {0.6619f, -0.5093f, 0, 0}, {0.6875f, 0.6484f}, 0.8555f, -0.543f};
constexpr Plan kStudioSmall = {{3984, 3180}, {3184, 2420}, {2416, 1592}, {1596, 724}, {{3728, 2748}, {3528, 2456}, {2236, 1236}, {1864, 732}},
                               {{720, 512}, {304, 152}}, {204, 148}, {0.6223f, -0.5244f, 0.5317f, -0.4927f}, {0.6445f, 0.6152f}, 0.8823f, -0.7812f};
constexpr Plan kStudioMedium = {{9232, 7596}, {7600, 6068}, {6064, 4280}, {4284, 2452}, {{8336, 6524}, {7816, 6232}, {5180, 3092}, {4488, 2780}},
                                {{2448, 1736}, {1024, 512}}, {708, 508}, {0.6223f, -0.5244f, 0.5396f, -0.5083f}, {0.6445f, 0.6152f}, 0.8823f, -0.5879f};
constexpr Plan kStudioLarge = {{14316, 11616}, {11620, 9064}, {9060, 6052}, {6056, 3188}, {{13348, 10480}, {12132, 9676}, {8112, 4800}, {7100, 3912}},
                               {{3184, 2272}, {1360, 680}}, {908, 676}, {0.6223f, -0.5244f, 0.5396f, -0.5083f}, {0.6758f, 0.6465f}, 0.8701f, -0.6992f};
constexpr Plan kHall = {{22248, 18156}, {18176, 14092}, {14080, 9988}, {9992, 5892}, {{21256, 17140}, {18160, 14084}, {12048, 7940}, {10240, 6964}},
                        {{5888, 4200}, {2512, 1256}}, {1684, 1252}, {0.625f, 0.5938f, -0.5625f, -0.5312f}, {0.75f, 0.7188f}, 0.75f, -0.5f};
constexpr Plan kSpace = {{31576, 26820}, {26824, 22460}, {22456, 16724}, {16728, 11140}, {{29776, 24812}, {28424, 23240}, {19664, 15540}, {18392, 12660}},
                         {{11136, 7816}, {4496, 2248}}, {3316, 2244}, {0.625f, -0.5938f, -0.625f, 0.5938f}, {0.75f, 0.6562f}, 0.9844f, -0.625f};
constexpr Plan kPipe = {{3524, 2748}, {3424, 2472}, {1880, 1144}, {1664, 908}, {{2964, 1916}, {2752, 1884}, {1204, 708}, {1148, 356}},
                        {{352, 256}, {160, 80}}, {92, 76}, {0.6223f, -0.5244f, 0.5396f, -0.5083f}, {0.7461f, 0.6621f}, 0.8823f, -0.9609f};

// Clear repeats, one `delay` after another, each side its own.
Plan make_echo(const Reverb &r)
{
    const int d = std::clamp(static_cast<int>(static_cast<double>(r.delay_seconds) * kDesignRate), 128, static_cast<int>(kLongest) / 2);
    return {{2 * d - 12, d - 12}, {36 + d, 36}, {32764, 32764}, {32760, 32760}, {{36 + d, 36}, {0, 0}, {32760, 32760}, {32760, 32760}},
            {{32 + d, 16 + d}, {32, 16}}, {12, 12}, {1, 0, 0, 0}, {0, 0}, 1, std::clamp(r.feedback, 0.0f, 0.999f)};
}

Plan plan_of(const Reverb &r)
{
    switch (r.kind) {
    case ReverbKind::none: break;
    case ReverbKind::room: return kRoom;
    case ReverbKind::studio_small: return kStudioSmall;
    case ReverbKind::studio_medium: return kStudioMedium;
    case ReverbKind::studio_large: return kStudioLarge;
    case ReverbKind::hall: return kHall;
    case ReverbKind::space: return kSpace;
    case ReverbKind::echo:
    case ReverbKind::delay: return make_echo(r);
    case ReverbKind::pipe: return kPipe;
    }
    return {};
}

bool same_room(const Reverb &a, const Reverb &b)
{
    const bool repeats = a.kind == ReverbKind::echo || a.kind == ReverbKind::delay;
    return a.kind == b.kind && (!repeats || (a.delay_seconds == b.delay_seconds && a.feedback == b.feedback));
}

} // namespace

Room::Room(int rate) : divide_(std::max(1, static_cast<int>(std::lround(rate / kDesignRate)))), swap_frames_(rate / 100)
{
    scale_ = static_cast<double>(rate) / divide_ / kDesignRate;
    memory_.assign(static_cast<std::size_t>(std::ceil(static_cast<double>(kLongest) * scale_)) + 2, 0.0f);
}

void Room::set(const Reverb &wanted, int over_frames)
{
    wanted_ = wanted;
    volume_.set(std::clamp(wanted.volume, 0.0f, 1.0f) * kAnswer, over_frames);
    if (same_room(wanted_, now_)) gate_.set(1, swap_frames_);
    else if (now_.kind == ReverbKind::none) take_wanted();
    else gate_.set(0, swap_frames_);                    // the old room falls silent first
}

void Room::take_wanted()
{
    const Plan p = plan_of(wanted_);
    const auto place = [&](int samples) { return static_cast<std::size_t>(std::lround(samples * scale_)); };
    for (std::size_t s = 0; s < 2; ++s) {
        shape_.same[s] = place(p.same[s]);
        shape_.same_from[s] = place(p.same_from[s]);
        shape_.cross[s] = place(p.cross[s]);
        shape_.cross_from[s] = place(p.cross_from[s]);
        shape_.same_before[s] = shape_.same[s] ? shape_.same[s] - 1 : 0;
        shape_.cross_before[s] = shape_.cross[s] ? shape_.cross[s] - 1 : 0;
        for (std::size_t e = 0; e < 4; ++e) shape_.echo[e][s] = place(p.echo[e][s]);
        for (std::size_t e = 0; e < 2; ++e) {
            shape_.smear[e][s] = place(p.smear[e][s]);
            shape_.smear_from[e][s] = place(p.smear[e][s] - std::min(p.smear_back[e], p.smear[e][s]));
        }
    }
    std::copy_n(p.echo_gain, 4, shape_.echo_gain.begin());
    std::copy_n(p.smear_gain, 2, shape_.smear_gain.begin());
    shape_.softness = p.softness;
    shape_.wall = p.wall;
    std::fill(memory_.begin(), memory_.end(), 0.0f);
    before_ = latest_ = sum_ = {};
    phase_ = 0;
    now_ = wanted_;
    gate_.set(1, 0);
}

float &Room::at(std::size_t place)
{
    place += running_;
    return memory_[place >= memory_.size() ? place - memory_.size() : place];
}

void Room::step(const std::array<float, 2> &in, std::array<float, 2> &out)
{
    // A reflection: what comes in and what the wall gives back, with its quick changes held back.
    const auto reflect = [&](std::size_t to, std::size_t to_before, std::size_t from, float sound) {
        const float before = at(to_before);
        const float value = (sound + at(from) * shape_.wall - before) * shape_.softness + before;
        at(to) = std::abs(value) < 1e-12f ? 0.0f : value;               // a dying room must not end in numbers that are slow to add
    };
    for (std::size_t s = 0; s < 2; ++s) reflect(shape_.same[s], shape_.same_before[s], shape_.same_from[s], -in[s]);
    for (std::size_t s = 0; s < 2; ++s) reflect(shape_.cross[s], shape_.cross_before[s], shape_.cross_from[1 - s], -in[s]);
    for (std::size_t s = 0; s < 2; ++s) {
        float sound = 0;
        for (std::size_t e = 0; e < 4; ++e) sound += at(shape_.echo[e][s]) * shape_.echo_gain[e];
        for (std::size_t e = 0; e < 2; ++e) {
            const float back = at(shape_.smear_from[e][s]);
            sound -= back * shape_.smear_gain[e];
            at(shape_.smear[e][s]) = sound;
            sound = sound * shape_.smear_gain[e] + back;
        }
        out[s] = sound;
    }
    if (++running_ == memory_.size()) running_ = 0;
}

void Room::add(std::span<const float> left_in, std::span<const float> right_in, std::span<float> left, std::span<float> right)
{
    if (gate_.now() == 0 && gate_.target() == 0) take_wanted();
    const int frames = static_cast<int>(left.size());
    const float from = volume_.now() * gate_.now();
    const float gain = volume_.advance(frames) * gate_.advance(frames);
    if (now_.kind == ReverbKind::none) return;
    const float gain_step = (gain - from) / static_cast<float>(frames), part = 1 / static_cast<float>(divide_);
    float g = from;
    for (std::size_t i = 0; i < left.size(); ++i) {
        sum_[0] += left_in[i] * part;
        sum_[1] += right_in[i] * part;
        if (++phase_ == divide_) {
            phase_ = 0;
            before_ = latest_;
            step(sum_, latest_);
            sum_ = {};
        }
        const float way = static_cast<float>(phase_) * part;            // between the last two steps
        g += gain_step;
        left[i] += (before_[0] + (latest_[0] - before_[0]) * way) * g;
        right[i] += (before_[1] + (latest_[1] - before_[1]) * way) * g;
    }
}

} // namespace audio
