// The one object of the importer that works while the game runs: music, speech and the sound of movies as plain samples. It keeps one
// chunk of the file, 64 KB at most, and nothing else.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "import/sound/adpcm.h"
#include "import/sound/byte_source.h"
#include "world/streams.h"

namespace disc {

struct StreamLayout {
    int rate = 0;                       // Hz
    int channels = 1;                   // stereo: a chunk of the left channel, one of the right, and so on
    std::size_t channel_bytes = 0;      // of sound in one channel; 0: not known, to the end of the source
    // In the last pair of chunks the right one begins here; 0: where it always does.
    std::size_t last_right_at = 0;
};

class DiscStream final : public world::SoundStream {
public:
    static constexpr std::size_t kChunkBytes = 0x8000;                  // of one channel

    DiscStream(std::unique_ptr<ByteSource> source, const StreamLayout &layout);

    int rate() const override { return layout_.rate; }
    int channels() const override { return layout_.channels; }
    std::size_t read(std::span<std::int16_t> into) override;
    bool rewind() override;
    double length_seconds() const override;

private:
    bool next_chunk();
    bool next_block();

    std::unique_ptr<ByteSource> source_;
    StreamLayout layout_;
    std::vector<std::byte> chunk_;
    std::size_t chunk_at_ = 0, chunk_end_ = 0;                          // bytes of one channel in the chunk
    std::size_t right_at_ = 0;                                          // where the right channel's part of it begins
    std::size_t channel_at_ = 0;                                        // bytes of one channel before the chunk
    AdpcmDecoder decoders_[2];
    std::int16_t samples_[2][kBlockSamples] = {};
    std::size_t sample_at_ = kBlockSamples;
};

} // namespace disc
