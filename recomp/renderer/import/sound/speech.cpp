// Speech: parts of sentences, one after another in one file a language.
#include <algorithm>
#include <format>

#include "import/sound/disc_stream.h"
#include "import/sound/part_header.h"
#include "import/sounds.h"

namespace disc {
namespace {
constexpr int kUsualRate = 24000;
}

core::Result<std::unique_ptr<world::SoundStream>> open_speech(const core::FileTree &data, std::string_view name, std::size_t offset,
                                                              std::size_t size)
{
    auto file = data.open(name);
    if (!file) return core::Error{std::format("no file {}", name)};
    if (offset >= file->size() || size > file->size() - offset) return core::Error{std::format("{}: no speech at {}", name, offset)};
    StreamLayout layout;
    layout.rate = kUsualRate;
    layout.channel_bytes = size;
    if (const auto header = read_part_header(*file, offset)) {           // a stretch may be given with its header or without
        if (size < kPartHeaderBytes) return core::Error{std::format("{}: no speech at {}", name, offset)};
        layout.rate = header->rate;
        layout.channel_bytes = std::min(header->bytes, size - kPartHeaderBytes);
        offset += kPartHeaderBytes;
    }
    if (layout.channel_bytes < kBlockBytes) return core::Error{std::format("{}: no speech at {}", name, offset)};
    return std::unique_ptr<world::SoundStream>(std::make_unique<DiscStream>(make_stretch(std::move(file), offset, layout.channel_bytes), layout));
}

} // namespace disc
