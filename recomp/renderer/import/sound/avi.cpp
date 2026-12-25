#include "import/sound/avi.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "core/bytes.h"

namespace disc {
namespace {

struct Chunk {
    std::array<char, 4> tag = {};
    std::size_t body = 0, size = 0;
    std::size_t next() const { return body + size + (size & 1); }
};

bool is(const std::array<char, 4> &tag, const char (&name)[5]) { return std::memcmp(tag.data(), name, 4) == 0; }

std::optional<Chunk> read_chunk(core::FileReader &file, std::size_t at)
{
    std::array<std::byte, 8> b;
    if (file.read(at, b) != b.size()) return std::nullopt;
    Chunk c;
    std::memcpy(c.tag.data(), b.data(), 4);
    c.body = at + 8;
    c.size = *core::read_at<std::uint32_t>(b, 4);
    return c;
}

template <class T>
T read_value(core::FileReader &file, std::size_t at)            // 0 past the end
{
    std::array<std::byte, sizeof(T)> b = {};
    file.read(at, b);
    return *core::read_at<T>(b, 0);
}

// Goes through a list and the lists in it. `stream`: the kind of the stream whose description comes next.
void walk(core::FileReader &file, std::size_t at, std::size_t to, int depth, std::array<char, 4> &stream, AviInfo &info)
{
    while (at + 8 <= to) {
        const auto c = read_chunk(file, at);
        if (!c) return;
        if (is(c->tag, "LIST")) {
            const auto kind = read_value<std::array<char, 4>>(file, c->body);
            if (is(kind, "movi")) {
                info.from = c->body + 4;
                info.to = std::min(c->body + c->size, file.size());
            } else if (depth < 4) {
                walk(file, c->body + 4, std::min(c->body + c->size, to), depth + 1, stream, info);
            }
        } else if (is(c->tag, "strh")) {
            stream = read_value<std::array<char, 4>>(file, c->body);
            if (is(stream, "auds")) info.has_sound = true;
            const auto scale = read_value<std::uint32_t>(file, c->body + 20), rate = read_value<std::uint32_t>(file, c->body + 24);
            if (is(stream, "vids") && scale) info.pictures_per_second = static_cast<double>(rate) / scale;
        } else if (is(c->tag, "strf") && is(stream, "vids")) {
            info.width = read_value<std::int32_t>(file, c->body + 4);
            info.height = std::abs(read_value<std::int32_t>(file, c->body + 8));
            info.coding = read_value<std::array<char, 4>>(file, c->body + 16);
        }
        at = c->next();
    }
}

class AviSound final : public ByteSource {
public:
    AviSound(std::unique_ptr<core::FileReader> file, const AviInfo &info) : file_(std::move(file)), walk_(info, AviKind::sound) {}

    std::size_t read(std::span<std::byte> into) override
    {
        std::size_t done = 0;
        while (done < into.size()) {
            if (chunk_.size == 0) {
                const auto next = walk_.next(*file_);
                if (!next) break;
                chunk_ = *next;
                continue;
            }
            const std::size_t got = file_->read(chunk_.at, into.subspan(done, std::min(into.size() - done, chunk_.size)));
            if (got == 0) break;
            chunk_.at += got;
            chunk_.size -= got;
            done += got;
        }
        return done;
    }
    void rewind() override
    {
        walk_.rewind();
        chunk_ = {};
    }

private:
    std::unique_ptr<core::FileReader> file_;
    AviWalk walk_;
    AviChunk chunk_;
};

} // namespace

core::Result<AviInfo> read_avi(core::FileReader &file)
{
    const auto whole = read_chunk(file, 0);
    if (!whole || !is(whole->tag, "RIFF") || !is(read_value<std::array<char, 4>>(file, 8), "AVI ")) return core::Error{"not a movie"};
    AviInfo info;
    std::array<char, 4> stream = {};
    walk(file, 12, file.size(), 0, stream, info);
    if (info.width <= 0 || info.height <= 0 || info.width > 4096 || info.height > 4096) return core::Error{"a movie without a size"};
    if (info.pictures_per_second <= 0 || info.from == 0) return core::Error{"a movie without pictures"};
    return info;
}

std::optional<AviChunk> AviWalk::next(core::FileReader &file)
{
    while (at_ + 8 <= to_) {
        const auto c = read_chunk(file, at_);
        if (!c || c->body + c->size > file.size()) return std::nullopt;
        if (is(c->tag, "LIST")) {                                       // its own chunks follow
            at_ = c->body + 4;
            continue;
        }
        at_ = c->next();
        const char a = c->tag[2], b = c->tag[3];
        const bool wanted = kind_ == AviKind::sound ? a == 'w' && b == 'b' : a == 'd' && (b == 'b' || b == 'c');
        if (wanted) return AviChunk{c->body, c->size};
    }
    return std::nullopt;
}

std::unique_ptr<ByteSource> make_avi_sound(std::unique_ptr<core::FileReader> file, const AviInfo &info)
{
    return std::make_unique<AviSound>(std::move(file), info);
}

} // namespace disc
