// A movie of the disc: its pictures one by one, its sound as a stream beside them.
#include "import/movies.h"

#include <algorithm>
#include <cstring>
#include <format>

#include "core/log.h"
#include "import/sound/avi.h"
#include "import/sound/disc_stream.h"
#include "import/sound/movie_pictures.h"

namespace disc {
namespace {

// The file does not say. The two long movies are exactly as long as their pictures at this rate.
constexpr int kSoundRate = 44100;

class Movie final : public world::MovieStream {
public:
    Movie(std::unique_ptr<core::FileReader> file, const AviInfo &info, std::unique_ptr<world::SoundStream> sound)
        : file_(std::move(file)), info_(info), walk_(info, AviKind::picture), pictures_(info.width, info.height), sound_(std::move(sound))
    {
    }
    int width() const override { return info_.width; }
    int height() const override { return info_.height; }
    double frames_per_second() const override { return info_.pictures_per_second; }

    bool next_picture(std::span<std::uint8_t> rgba) override
    {
        const auto chunk = walk_.next(*file_);
        const std::size_t largest = static_cast<std::size_t>(info_.width) * static_cast<std::size_t>(info_.height) * 4;
        if (!chunk || chunk->size > largest) return false;
        packed_.resize(chunk->size);
        if (file_->read(chunk->at, packed_) != packed_.size()) return false;
        if (!packed_.empty() && !pictures_.decode(packed_) && !told_) {         // an empty one: the picture before stays
            core::log_warning("a movie has a picture that cannot be read");
            told_ = true;
        }
        pictures_.write_rgba(rgba);
        return true;
    }
    std::unique_ptr<world::SoundStream> take_sound() override { return std::move(sound_); }

private:
    std::unique_ptr<core::FileReader> file_;
    AviInfo info_;
    AviWalk walk_;
    MoviePictures pictures_;
    std::unique_ptr<world::SoundStream> sound_;
    core::Bytes packed_;
    bool told_ = false;
};

} // namespace

core::Result<std::unique_ptr<world::MovieStream>> open_movie(const core::FileTree &data, std::string_view name)
{
    auto file = data.open(name);
    if (!file) return core::Error{std::format("no movie {}", name)};
    const auto info = read_avi(*file);
    if (!info) return core::Error{std::format("{}: {}", name, info.error())};
    if (std::memcmp(info->coding.data(), "MV30", 4) != 0) return core::Error{std::format("{}: pictures of a kind the game does not play", name)};
    if (info->width % 16 || info->height % 16) return core::Error{std::format("{}: a size that is not a multiple of 16", name)};
    std::unique_ptr<world::SoundStream> sound;
    if (info->has_sound) {
        auto again = data.open(name);                   // a file of its own: the mixer reads it from another thread
        if (!again) return core::Error{std::format("no movie {}", name)};
        sound = std::make_unique<DiscStream>(make_avi_sound(std::move(again), *info), StreamLayout{.rate = kSoundRate, .channels = 2});
    }
    return std::unique_ptr<world::MovieStream>(std::make_unique<Movie>(std::move(file), *info, std::move(sound)));
}

} // namespace disc
