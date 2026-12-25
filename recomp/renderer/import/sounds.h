// Sounds of the disc: banks while loading, streams at any time. A stream holds a bounded buffer of its own and its file, no more.
#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/files.h"
#include "core/result.h"
#include "import/loading.h"
#include "world/sound.h"
#include "world/streams.h"

namespace disc {

std::vector<std::string> list_sound_banks(const core::FileTree &data);
core::Result<world::SoundBank> load_sound_bank(Loading &loading, std::string_view name);

struct MusicInfo {
    int number = 0;
    std::string title, artist;                          // empty if the disc does not say
};
std::vector<MusicInfo> list_music(const core::FileTree &data);
core::Result<std::unique_ptr<world::SoundStream>> open_music(const core::FileTree &data, int number);

// A recorded stretch of a speech file: the game's own tables say which.
core::Result<std::unique_ptr<world::SoundStream>> open_speech(const core::FileTree &data, std::string_view file, std::size_t offset,
                                                              std::size_t size);

} // namespace disc
