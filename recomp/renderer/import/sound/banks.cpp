// Sound banks: NAME.MSH says what there is, NAME.MSB holds the blocks.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>

#include "core/bytes.h"
#include "core/log.h"
#include "import/sound/envelope_word.h"
#include "import/sound/sample_blocks.h"
#include "import/sound/text.h"
#include "import/sounds.h"

namespace disc {
namespace {

constexpr std::size_t kHeadBytes = 12, kRecordBytes = 52, kNameBytes = 32;
constexpr float kFullVolume = 0x3fff;

struct Record {
    std::string name;
    float pan = 0;
    unsigned channel = 0;               // of a stereo sound: 0 is the right one, 1 the left one
    bool loops = false;
    int rate = 0;
    float volume = 1, reverb = 0;
    std::uint32_t offset = 0, envelope = 0;
};

bool read_record(std::span<const std::byte> head, std::size_t at, Record &r)
{
    if (at + kRecordBytes > head.size()) return false;
    const std::span<const std::byte> b = head.subspan(at, kRecordBytes);
    r.name = fixed_text(b.first(kNameBytes));
    const auto pan = *core::read_at<std::int8_t>(b, 32);
    const auto kind = *core::read_at<std::uint8_t>(b, 33);
    r.pan = std::clamp(static_cast<float>(pan) / 127.0f, -1.0f, 1.0f);
    r.channel = kind >> 4;
    r.loops = kind & 1;
    r.rate = *core::read_at<std::uint16_t>(b, 34);
    r.volume = std::min(static_cast<float>(*core::read_at<std::uint16_t>(b, 36)) / kFullVolume, 1.0f);
    r.reverb = *core::read_at<std::uint16_t>(b, 38) ? 1.0f : 0.0f;          // the game knows only on and off
    r.offset = *core::read_at<std::uint32_t>(b, 40);
    r.envelope = *core::read_at<std::uint32_t>(b, 44);
    return true;
}

world::Sample make_sample(const Record &r, std::span<const std::byte> body, std::string_view bank)
{
    DecodedSample sound = decode_sample(body, r.offset);
    if (!sound.ended) core::log_warning("sound bank {}: {} runs into the end of the file", bank, r.name);
    if (sound.loops != r.loops) core::log_warning("sound bank {}: {} does not say the same twice about its loop", bank, r.name);
    world::Sample s;
    s.name = r.name;
    s.rate = r.rate;
    s.left = std::move(sound.samples);
    s.loops = sound.loops;
    s.loop_start = sound.loop_start;
    s.loop_end = sound.loop_end;
    s.volume = r.volume;
    s.pan = r.pan;
    s.reverb = r.reverb;
    s.envelope = envelope_from_word(r.envelope);
    return s;
}

// The record after the right channel's holds the left channel and speaks for both.
world::Sample join_channels(world::Sample left, world::Sample right, std::string_view bank)
{
    if (left.loops && (left.loop_start != right.loop_start || left.loop_end != right.loop_end)) {
        // each channel settles after its own first round: both loops are moved to the later one's beginning
        const std::uint32_t round = left.loop_end - left.loop_start;
        if (right.loops && right.loop_end - right.loop_start == round) {
            const std::uint32_t start = std::max(left.loop_start, right.loop_start);
            for (world::Sample *s : {&left, &right}) {
                for (std::uint32_t i = s->loop_start; i < start; ++i) s->left.push_back(s->left[i]);
                s->loop_start = start;
                s->loop_end = start + round;
            }
        } else {
            core::log_warning("sound bank {}: the two channels of {} loop differently", bank, left.name);
        }
    }
    const std::size_t length = std::max(left.left.size(), right.left.size());
    left.left.resize(length);
    right.left.resize(length);
    left.right = std::move(right.left);
    return left;
}

} // namespace

std::vector<std::string> list_sound_banks(const core::FileTree &data)
{
    std::vector<std::string> banks;
    for (const std::string &file : data.list("SOUND", ".MSH")) {
        const std::size_t from = file.rfind('/') + 1;
        banks.push_back(file.substr(from, file.rfind('.') - from));
    }
    return banks;
}

core::Result<world::SoundBank> load_sound_bank(Loading &loading, std::string_view name)
{
    const std::string head_file = std::format("SOUND/{}.MSH", name), body_file = std::format("SOUND/{}.MSB", name);
    const auto head = loading.file(head_file);
    if (!head) return core::Error{head.error()};
    const auto body = loading.file(body_file);
    if (!body) return core::Error{body.error()};
    const auto count = core::read_at<std::uint32_t>(**head, 8);
    if (!count || *count > (**head).size() / kRecordBytes) return core::Error{std::format("sound bank {}: its header is cut short", name)};

    world::SoundBank bank;
    bank.name = name;
    std::vector<Record> records(*count);
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (!read_record(**head, kHeadBytes + i * kRecordBytes, records[i]))
            return core::Error{std::format("sound bank {}: its header is cut short", name)};
        if (records[i].offset >= (**body).size()) return core::Error{std::format("sound bank {}: {} lies outside", name, records[i].name)};
    }
    std::vector<world::Sample> samples(records.size());
    loading.jobs().parallel_for(records.size(), 4, [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last; ++i) samples[i] = make_sample(records[i], **body, name);
    });
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const bool stereo = i + 1 < samples.size() && records[i].channel == 0 && records[i + 1].channel == 1 &&
                            records[i].name == records[i + 1].name;
        if (stereo) {
            bank.samples.push_back(join_channels(std::move(samples[i + 1]), std::move(samples[i]), name));
            ++i;
        } else {
            bank.samples.push_back(std::move(samples[i]));
        }
    }
    loading.drop(head_file);
    loading.drop(body_file);
    return bank;
}

} // namespace disc
