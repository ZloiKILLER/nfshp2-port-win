// Extras, Alpha Cameras: how the driver takes the finish. The released game has the driver do two gestures before a race; the build A0.98 had
// eight more for after it, four glad and four upset, for the same skeleton. The game plays a gesture out of two places of the driver
// (AnimationPlayer), one after another, each by a record of what to play (AnimationInfo): both are filled here as the scene after the
// finish begins, with two gestures of one mood, about its six seconds together.
//
// Glad: one of the first three places and not the last one, or alone and in time. Upset: anything else, and knocked out.
#include <random>
#include <utility>
#include <vector>

#include "host.h"

#include "game/alpha_cameras.h"

namespace game {
namespace {

constexpr u32 kAnimation = 0x80034008, kHeader = 0x34009, kTurns = 0x34010, kPlaces = 0x34014;
constexpr u32 kHeaderBytes = 96, kHeaderHash = 64, kHeaderFrames = 68, kBones = 42;                                    // eAnimationSolid
constexpr u32 kInfoBytes = 36, kInfoHash = 8, kInfoFrames = 16, kInfoBlend = 28;                                       // AnimationInfo
constexpr u32 kOwnType = 13;                                            // the last of the game's types: before a race only
constexpr u32 kPlayers = 112, kPlayerBytes = 16;                        // AnimatedDriver's two AnimationPlayers
constexpr u32 kCarDriver = 1204, kCarRacing = 28;                       // Car: pAnimatedDriver, pRacingCar
constexpr u32 kRacingPlace = 12, kRacingReason = 18, kRacingTime = 180, kKnockedOut = 3;                               // RacingCar
constexpr u32 kRaceCars = 24;                                           // Race::NumRacingCars
constexpr u32 kRaceTimeLimit = 36, kRaceDelivery = 40;                  // RaceParameters: TimeTrialTime, Point2Point
constexpr int kOfAMood = 4, kClips = 2 * kOfAMood;                      // in the file: the glad ones, then the upset ones

constexpr u32 kInfos = EXT_BASE + kDriverClipsOff, kChunks = kInfos + 0x200;
static_assert(kClips * kInfoBytes <= kChunks - kInfos);

// The chunks one after another, each an animation: its header on sixteen bytes, the turns of the bones, the places of the root.
bool whole(const std::vector<u8> &file, std::vector<u32> &starts)
{
    const auto word = [&file](std::size_t at) {
        u32 v;
        memcpy(&v, &file[at], 4);
        return v;
    };
    const auto is = [&](std::size_t at, u32 kind, u32 bytes) { return at + 8 <= file.size() && word(at) == kind && word(at + 4) == bytes && at + 8 + bytes <= file.size(); };
    for (std::size_t at = 0; at < file.size();) {
        if (at % 16 || at + 16 + kHeaderBytes > file.size() || word(at) != kAnimation || !is(at + 8, kHeader, kHeaderBytes)) return false;
        const u32 numbers = word(at + 16 + kHeaderFrames), frames = numbers & 0xffff;
        const u32 turns = frames * kBones * 8, places = frames * 16;
        const std::size_t second = at + 16 + kHeaderBytes, third = second + 8 + turns;
        if (numbers >> 16 != kBones || frames < 20 || frames > 1000 || !is(second, kTurns, turns) || !is(third, kPlaces, places)) return false;
        if (word(at + 4) != third + 8 + places - (at + 8)) return false;
        starts.push_back(static_cast<u32>(at));
        at = third + 8 + places;
    }
    return starts.size() == kClips;
}

bool read_clips()
{
    const u8 *carried = nullptr;
    std::size_t bytes = 0;
    if (!host_resource("DRIVER_FINISH", carried, bytes)) return false;
    const std::vector<u8> file(carried, carried + bytes);
    std::vector<u32> starts;
    if (!whole(file, starts) || kChunks - kInfos + file.size() > kDriverClipsRoom || !ext_commit(kDriverClipsOff, kDriverClipsRoom)) {
        fprintf(stderr, "driver: the gestures in the exe are not whole\n");
        return false;
    }
    memset(host(kInfos), 0, kChunks - kInfos);
    memcpy(host(kChunks), file.data(), file.size());
    for (u32 i = 0; i < kClips; ++i) {
        const u32 chunk = kChunks + starts[i], header = chunk + 16, info = kInfos + i * kInfoBytes;
        call(fn::LoaderAnimations, {chunk});                            // from now on the game finds it by its name, for good
        SW(info, kOwnType), SW(info + kInfoHash, LW(header + kHeaderHash));
        SW(info + kInfoFrames, LH(header + kHeaderFrames)), SW(info + kInfoBlend, 1);
    }
    return true;
}

bool ready()
{
    static const bool there = read_clips();
    return there;
}

bool is_glad(u32 racing, u32 cars)
{
    if (LH(racing + kRacingReason) == kKnockedOut) return false;
    if (cars > 1) {
        const s32 place = static_cast<s8>(LB(racing + kRacingPlace));
        return place > 0 && place <= 3 && place < static_cast<s32>(cars);
    }
    const s32 limit = static_cast<s32>(LW(var::TheRaceParameters + kRaceTimeLimit));
    const bool delivery = LW(var::TheRaceParameters + kRaceDelivery) != 0 && limit > 0 && limit != 0x7fffffff;
    return !delivery || static_cast<s32>(LW(racing + kRacingTime)) <= limit;
}

} // namespace

void driver_clips_ready() { (void)ready(); }

void driver_after_finish(u32 car)
{
    const u32 driver = LW(car + kCarDriver), racing = LW(car + kCarRacing), race = LW(var::pCurrentRace);
    if (!driver || !racing || !race || !ready()) return;
    const bool glad = is_glad(racing, LW(race + kRaceCars));
    static std::minstd_rand dice{std::random_device{}()};
    int first = std::uniform_int_distribution<int>(0, kOfAMood - 1)(dice), second = std::uniform_int_distribution<int>(0, kOfAMood - 2)(dice);
    if (second >= first) ++second;
    u32 from = LW(var::WorldTime), player = driver + kPlayers;
    for (const int clip : {first, second}) {
        const u32 info = kInfos + static_cast<u32>(clip + (glad ? 0 : kOfAMood)) * kInfoBytes, till = from + LW(info + kInfoFrames) * 2;
        SW(player, info), SW(player + 4, from), SW(player + 8, till), SW(player + 12, 0);
        from = till, player += kPlayerBytes;
    }
    if (g_hle_log)
        fprintf(g_hle_log, "alpha cameras: the driver is %s, gestures %d and %d\n", glad ? "glad" : "upset", first + 1, second + 1);
}

} // namespace game
