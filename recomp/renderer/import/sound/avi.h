// The container of the disc's movies: pictures and sound in chunks, one after another.
#pragma once
#include <array>
#include <cstddef>
#include <memory>
#include <optional>

#include "core/files.h"
#include "core/result.h"
#include "import/sound/byte_source.h"

namespace disc {

struct AviInfo {
    int width = 0, height = 0;
    double pictures_per_second = 0;
    std::array<char, 4> coding = {};    // of the pictures
    bool has_sound = false;
    std::size_t from = 0, to = 0;       // where the chunks lie
};
core::Result<AviInfo> read_avi(core::FileReader &file);

struct AviChunk {
    std::size_t at = 0, size = 0;
};
enum class AviKind { picture, sound };

// Walks the chunks of one kind.
class AviWalk {
public:
    AviWalk(const AviInfo &info, AviKind kind) : at_(info.from), from_(info.from), to_(info.to), kind_(kind) {}
    std::optional<AviChunk> next(core::FileReader &file);
    void rewind() { at_ = from_; }

private:
    std::size_t at_, from_, to_;
    AviKind kind_;
};

// All the sound chunks as one stretch.
std::unique_ptr<ByteSource> make_avi_sound(std::unique_ptr<core::FileReader> file, const AviInfo &info);

} // namespace disc
