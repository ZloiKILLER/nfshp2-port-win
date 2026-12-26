#include "render/card/level_check.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "core/bytes.h"
#include "core/log.h"
#include "render/card/card.h"
#include "render/packed_vertex.h"
#include "render/records.h"

namespace render {
namespace {

// The picture: every level is of one grey, a third of white lighter than the one before, so what is read tells the level.
constexpr std::uint32_t kLevels = 4, kPictureSide = 64;
// What is drawn with it: two rows of squares, each asking for a level a little further on the way from 1 to 2.
constexpr std::uint32_t kSteps = 64, kSquare = 8, kRows = 2;
constexpr Extent kSize{kSteps * kSquare, kRows * kSquare};

core::Result<std::shared_ptr<Image>> grey_levels(Card &card)
{
    auto made = card.memory().image({.width = kPictureSide, .height = kPictureSide, .levels = kLevels, .use = ImageUse::sampled | ImageUse::shown | ImageUse::copied_to});
    if (!made) return made;
    const std::unique_ptr<Uploader> load = card.copies().uploader();
    for (std::uint32_t l = 0; l < kLevels; ++l) {
        const std::size_t side = kPictureSide >> l;
        std::vector<std::byte> pixels(side * side * 4, static_cast<std::byte>(l * 255 / (kLevels - 1)));
        for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = std::byte{255};
        load->to_image(*made, l, pixels);
    }
    if (const auto loaded = load->finish(); !loaded) return core::Error{loaded.error()};
    if (card.copies().wait() != Answer::fine) return core::Error{"loading to the card failed"};
    return made;
}

float wanted_level(std::uint32_t step) { return 1 + (static_cast<float>(step) + 0.5f) / kSteps; }

void add_square(std::vector<QuadVertex> &vertices, std::vector<std::uint32_t> &indices, std::uint32_t texture, std::uint32_t step, std::uint32_t row, float slant)
{
    const float x = static_cast<float>(step * kSquare), y = static_cast<float>(row * kSquare), side = static_cast<float>(kSquare);
    const float v = std::exp2(wanted_level(step)) * side / static_cast<float>(kPictureSide), u = v * slant;
    const std::uint32_t first = static_cast<std::uint32_t>(vertices.size());
    for (std::uint32_t i = 0; i < 4; ++i) {
        const float across = static_cast<float>(i & 1u), down = static_cast<float>(i >> 1);
        vertices.push_back({.position = {x + side * across, y + side * down}, .uv = {u * across, v * down, 1}, .color = {1, 1, 1, 1}, .texture = texture, .covers = 1});
    }
    for (const std::uint32_t i : {0u, 1u, 2u, 2u, 1u, 3u}) indices.push_back(first + i);
}

} // namespace

float LevelShift::correction() const
{
    constexpr float kFinest = 32;                       // steps a level: finer ones are the measuring's own
    const float lacks = std::clamp(std::min(straight, slanted), 0.0f, 0.5f);
    return 0 - std::round(lacks * kFinest) / kFinest;
}

core::Result<LevelShift> measure_levels(Card &card, std::shared_ptr<BufferPool> buffers, const PictureFormats &formats, const SamplerKind &kind)
{
    const bool halves = formats.window == Format::rgba16f;
    if (!halves && formats.window != Format::rgba8 && formats.window != Format::bgra8) return core::Error{"the finished picture is of a format that is not read here"};
    const std::size_t pixel = pixel_bytes(formats.window), row_bytes = kSize.width * pixel;
    const auto picture = grey_levels(card);
    if (!picture) return core::Error{picture.error()};
    const auto to = card.memory().image({.format = formats.window, .width = kSize.width, .height = kSize.height, .use = ImageUse::drawn_into | ImageUse::copied_from});
    if (!to) return core::Error{to.error()};
    const auto back = card.memory().buffer(row_bytes * kSize.height, BufferUse::copied_to, MemoryKind::read_back);
    if (!back) return core::Error{back.error()};
    const auto made = card.frame(std::move(buffers));
    if (!made) return core::Error{made.error()};
    DrawnFrame &frame = **made;

    const auto slot = card.textures().add(*picture, kind);
    if (!slot) return core::Error{slot.error()};
    std::array<std::uint32_t, 1> number{*slot};
    TextureWindow window;
    const bool placed = card.textures().place(window, number);
    std::vector<QuadVertex> vertices;
    std::vector<std::uint32_t> indices;
    const std::array<float, kRows> slants{1, card.textures().anisotropy_of(kind) >= 4 ? 4.0f : 2.0f};
    for (std::uint32_t row = 0; row < kRows; ++row)
        for (std::uint32_t step = 0; step < kSteps; ++step) add_square(vertices, indices, number[0], step, row, slants[row]);

    Commands &commands = frame.begin();
    const Slice v = frame.memory.put(std::span<const QuadVertex>(vertices)), n = frame.memory.put(std::span<const std::uint32_t>(indices));
    const bool draws = placed && v.buffer && n.buffer;
    commands.use(**to, Use::color_target, true);
    const ColorTarget target{.image = to->get(), .clear = true};
    commands.begin_pass({.colors = {&target, 1}, .extent = kSize});
    if (draws) {
        commands.bind(Pipe::quad);
        commands.constants(Vec4{2 / static_cast<float>(kSize.width), 2 / static_cast<float>(kSize.height), 1, 1});                   // quads.cpp
        commands.vertices(v.place());
        commands.indices(n.place(), true);
        commands.view(kSize);
        commands.bind(window);
        commands.clip(0, 0, kSize.width, kSize.height);
        commands.draw_indexed(static_cast<std::uint32_t>(indices.size()));
    }
    commands.end_pass();
    commands.use(**to, Use::copied_from);
    commands.copy(**to, **back);
    commands.wait(Wait::copy_to_read_back);
    const Answer sent = frame.submit(nullptr), finished = sent == Answer::fine ? frame.wait() : sent;
    card.wait_idle();                                   // what the card wrote is there to be read
    card.textures().remove(*slot);
    if (!draws) return core::Error{"no room for the squares"};
    if (finished != Answer::fine) return core::Error{"the card has not drawn the squares"};

    std::array<float, kRows> shift{};
    const std::span<const std::byte> pixels = (*back)->mapped();
    for (std::uint32_t row = 0; row < kRows; ++row) {
        for (std::uint32_t step = 0; step < kSteps; ++step) {
            const std::size_t at = (row * kSquare + kSquare / 2) * row_bytes + (step * kSquare + kSquare / 2) * pixel;
            const float grey = halves ? from_half(core::read_at<std::uint16_t>(pixels, at).value_or(0)) : static_cast<float>(pixels[at]) / 255;
            shift[row] += (grey * (kLevels - 1) - wanted_level(step)) / kSteps;
        }
    }
    return LevelShift{.straight = shift[0], .slanted = shift[1]};
}

void choose_filter(Card &card, std::shared_ptr<BufferPool> buffers, const PictureFormats &formats, TextureFilter filter, int anisotropy)
{
    TextureTable &textures = card.textures();
    textures.set_filter(filter, anisotropy, 0, 0);
    const auto correction_of = [&](const SamplerKind &kind) {
        const float at = textures.anisotropy_of(kind);
        if (at <= 1) return 0.0f;                       // the plain filter does as it is told
        const auto shift = measure_levels(card, buffers, formats, kind);
        if (!shift) {
            core::log_warning("the card's filter is not measured, far things may lack detail: {}", shift.error());
            return 0.0f;
        }
        const float correction = shift->correction();
        const auto hundredths = [](float v) { return std::round(v * 100) / 100 + 0.0f; };    // no "-0.00"
        core::log_info("the card's filter at {:.0f}x shows levels {:.2f} too small from the front, {:.2f} from the side: corrected by {:.2f}", at, hundredths(shift->straight), hundredths(shift->slanted),
                       correction);
        return correction;
    };
    constexpr SamplerKind world{.of_world = true}, flat{};
    const float of_flat = correction_of(flat), of_world = textures.anisotropy_of(world) == textures.anisotropy_of(flat) ? of_flat : correction_of(world);
    textures.set_filter(filter, anisotropy, of_world, of_flat);
}

} // namespace render
