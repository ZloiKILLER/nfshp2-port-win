#include "import/sound/byte_source.h"

#include <algorithm>

namespace disc {
namespace {

class Stretch final : public ByteSource {
public:
    Stretch(std::unique_ptr<core::FileReader> file, std::size_t from, std::size_t size) : file_(std::move(file)), from_(from), size_(size) {}

    std::size_t read(std::span<std::byte> into) override
    {
        const std::size_t want = std::min(into.size(), size_ - at_);
        const std::size_t got = want ? file_->read(from_ + at_, into.first(want)) : 0;
        at_ += got;
        return got;
    }
    void rewind() override { at_ = 0; }

private:
    std::unique_ptr<core::FileReader> file_;
    std::size_t from_, size_, at_ = 0;
};

} // namespace

std::unique_ptr<ByteSource> make_stretch(std::unique_ptr<core::FileReader> file, std::size_t from, std::size_t size)
{
    const std::size_t whole = file->size();
    from = std::min(from, whole);
    return std::make_unique<Stretch>(std::move(file), from, std::min(size, whole - from));
}

} // namespace disc
