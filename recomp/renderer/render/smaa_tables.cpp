#include "render/smaa_tables.h"

#include "core/image.h"

namespace render {
namespace {

// PNG files as they are; made from the library's AreaTex.h and SearchTex.h.
constexpr std::uint8_t kArea[] = {
#include "render/smaa_area.inc"
};
constexpr std::uint8_t kSearch[] = {
#include "render/smaa_search.inc"
};

core::Result<std::shared_ptr<Image>> load(Memory &memory, Uploader &uploads, std::span<const std::uint8_t> file, Format format, std::size_t channels)
{
    const auto picture = core::decode_png(std::as_bytes(file));
    if (!picture) return core::Error{picture.error()};
    std::vector<std::uint8_t> bytes;
    for (std::size_t i = 0; i < picture->rgba.size(); i += 4) bytes.insert(bytes.end(), picture->rgba.begin() + static_cast<std::ptrdiff_t>(i), picture->rgba.begin() + static_cast<std::ptrdiff_t>(i + channels));
    auto image = memory.image({.format = format, .width = static_cast<std::uint32_t>(picture->width), .height = static_cast<std::uint32_t>(picture->height),
                               .use = ImageUse::sampled | ImageUse::copied_to});
    if (image) uploads.to_image(*image, 0, std::as_bytes(std::span(bytes)));
    return image;
}

} // namespace

core::Result<SmaaTables> load_smaa_tables(Card &card)
{
    const std::unique_ptr<Uploader> uploads = card.copies().uploader();
    auto area = load(card.memory(), *uploads, kArea, Format::rg8, 2);
    if (!area) return core::Error{area.error()};
    auto search = load(card.memory(), *uploads, kSearch, Format::r8, 1);
    if (!search) return core::Error{search.error()};
    if (const auto done = uploads->finish(); !done) return core::Error{done.error()};
    if (card.copies().wait() != Answer::fine) return core::Error{"loading to the card failed"};
    return SmaaTables{*area, *search};
}

} // namespace render
