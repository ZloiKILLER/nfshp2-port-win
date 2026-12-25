// Music, speech and movies, read while they play. The importer opens them; what reads them sees plain sound and pictures and never the
// file's format. A stream keeps a bounded buffer and is read by one thread at a time.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace world {

class SoundStream {
public:
    virtual ~SoundStream() = default;
    virtual int rate() const = 0;                       // Hz
    virtual int channels() const = 0;                   // 1 or 2
    // Fills `into` with interleaved samples (a multiple of channels()) and says how many it wrote: fewer than asked only at the end.
    virtual std::size_t read(std::span<std::int16_t> into) = 0;
    virtual bool rewind() = 0;                          // to the beginning; false: it cannot
    virtual double length_seconds() const = 0;          // 0: not known
};

class MovieStream {
public:
    virtual ~MovieStream() = default;
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual double frames_per_second() const = 0;
    // The next picture, width x height RGBA, rows from the top. False at the end.
    virtual bool next_picture(std::span<std::uint8_t> rgba) = 0;
    // Its sound, played as any other stream; null: a silent movie. Asked for once.
    virtual std::unique_ptr<SoundStream> take_sound() = 0;
};

} // namespace world
