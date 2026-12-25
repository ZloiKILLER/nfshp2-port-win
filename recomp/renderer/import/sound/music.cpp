// The jukebox: one file with a list of tunes at its head.
#include <algorithm>
#include <array>
#include <cstdint>
#include <format>

#include "core/bytes.h"
#include "import/sound/disc_stream.h"
#include "import/sound/part_header.h"
#include "import/sound/text.h"
#include "import/sounds.h"

namespace disc {
namespace {

constexpr std::string_view kFile = "SOUND/JUKEBOXM.JBC";
constexpr std::size_t kHeadBytes = 32, kGroupBytes = 64, kTuneBytes = 96, kTuneName = 12;
constexpr std::size_t kSector = 2048;

struct Tune {
    std::string name;
    std::size_t at = 0, size = 0;
};

core::Result<std::vector<Tune>> read_list(core::FileReader &file)
{
    std::array<std::byte, kHeadBytes> start;
    if (file.read(0, start) != start.size()) return core::Error{"the jukebox is empty"};
    const std::size_t groups = *core::read_at<std::uint32_t>(start, 12), list_bytes = *core::read_at<std::uint32_t>(start, 16);
    if (list_bytes < kHeadBytes || list_bytes > file.size() || list_bytes > 1 << 20) return core::Error{"the jukebox has no list"};
    core::Bytes list(list_bytes);
    if (file.read(0, list) != list.size()) return core::Error{"the jukebox's list is cut short"};
    std::vector<Tune> tunes;
    std::size_t at = kHeadBytes;
    for (std::size_t g = 0; g < groups; ++g) {
        const auto count = core::read_at<std::uint32_t>(list, at);
        if (!count) return core::Error{"the jukebox's list is cut short"};
        at += kGroupBytes;
        for (std::uint32_t t = 0; t < *count; ++t, at += kTuneBytes) {
            if (at + kTuneBytes > list.size()) return core::Error{"the jukebox's list is cut short"};
            Tune tune;
            tune.at = *core::read_at<std::uint32_t>(list, at);
            tune.size = *core::read_at<std::uint32_t>(list, at + 4);
            const std::size_t marks = *core::read_at<std::uint32_t>(list, at + 8);          // beat marks lie before the sound
            if (marks) tune.at += marks / kSector * kSector + kSector;
            tune.name = fixed_text(std::span<const std::byte>(list).subspan(at + kTuneName, kTuneBytes - kTuneName));
            tunes.push_back(std::move(tune));
        }
    }
    return tunes;
}

// "Artist-Title-Album-Genre-Mode"
std::string field(std::string_view name, int which)
{
    for (; which > 0; --which) {
        const std::size_t cut = name.find('-');
        if (cut == std::string_view::npos) return {};
        name.remove_prefix(cut + 1);
    }
    name = name.substr(0, name.find('-'));
    while (name.starts_with(' ')) name.remove_prefix(1);
    while (name.ends_with(' ')) name.remove_suffix(1);
    return std::string(name);
}

} // namespace

std::vector<MusicInfo> list_music(const core::FileTree &data)
{
    std::vector<MusicInfo> music;
    const auto file = data.open(kFile);
    if (!file) return music;
    const auto tunes = read_list(*file);
    if (!tunes) return music;
    for (const Tune &t : *tunes) {
        MusicInfo info;
        info.number = static_cast<int>(music.size());
        info.artist = field(t.name, 0);
        info.title = field(t.name, 1);
        music.push_back(std::move(info));
    }
    return music;
}

core::Result<std::unique_ptr<world::SoundStream>> open_music(const core::FileTree &data, int number)
{
    auto file = data.open(kFile);
    if (!file) return core::Error{std::format("no file {}", kFile)};
    const auto tunes = read_list(*file);
    if (!tunes) return core::Error{tunes.error()};
    if (number < 0 || static_cast<std::size_t>(number) >= tunes->size()) return core::Error{std::format("the jukebox has no tune {}", number)};
    const Tune &tune = (*tunes)[static_cast<std::size_t>(number)];
    const auto header = read_part_header(*file, tune.at);
    if (!header || tune.size <= kPartHeaderBytes) return core::Error{std::format("tune {} ({}) has no sound", number, tune.name)};

    const std::size_t stored = tune.size - kPartHeaderBytes, pair = DiscStream::kChunkBytes * 2;
    StreamLayout layout;
    layout.rate = header->rate;
    layout.channels = 2;
    layout.channel_bytes = std::min(header->bytes, stored) / 2;          // what is stored behind it is padding
    const std::size_t rest = stored % pair;                             // chunks of the last pair may be packed closer
    if (rest) layout.last_right_at = rest / 2 / kBlockBytes * kBlockBytes;
    return std::unique_ptr<world::SoundStream>(
        std::make_unique<DiscStream>(make_stretch(std::move(file), tune.at + kPartHeaderBytes, stored), layout));
}

} // namespace disc
