// What a card is asked for by itself, without a renderer over it.
#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/bytes.h"
#include "core/log.h"
#include "core/testing.h"
#include "render/card/card.h"
#include "render/card/level_check.h"
#include "render/records.h"
#include "render/vulkan/functions.h"
#include "render/vulkan/memory.h"
#include "test_pictures.h"

namespace {

using core::testing::near;

std::unique_ptr<render::Card> card_of(const render::DeviceInfo &info, render::CardApi api, core::JobPool &jobs, render::PictureFormats &formats, bool empties_rest = false)
{
    const render::CardSetup setup{.gpu = info.name, .jobs = &jobs, .checks = true, .empties_rest = empties_rest};
    auto made = api == render::CardApi::direct3d11 ? render::d3d11::make_card(setup) : render::vulkan::make_card(setup);
    CHECK(made.ok());
    if (!made) return nullptr;
    formats.window = formats.screen = (*made)->window_formats().plain;
    CHECK((*made)->make_pipes(formats).ok());
    return std::move(*made);
}

void test_correction()
{
    const auto correction = [](float straight, float slanted) { return render::LevelShift{.straight = straight, .slanted = slanted}.correction(); };
    CHECK(correction(0, 0) == 0 && correction(0.01f, 0.012f) == 0);     // not more than the measuring is off by
    CHECK(correction(0.2513f, 0.2491f) == -0.25f);
    CHECK(correction(0.25f, 0.4f) == -0.25f && correction(0.4f, 0) == 0);
    CHECK(correction(-0.5f, -0.5f) == 0 && correction(-0.5f, 0.3f) == 0);
    CHECK(correction(3, 3) == -0.5f);
}

// Whatever the card does of its own, the levels are right with the correction; and a card that is late or early is found out.
void test_levels(const render::DeviceInfo &info, render::CardApi api, render::Card &card, render::PictureFormats formats)
{
    constexpr render::SamplerKind kWorld{.of_world = true};
    const char *by = api == render::CardApi::vulkan ? "Vulkan" : "Direct3D 11";
    const auto buffers = std::make_shared<render::BufferPool>(card.memory());
    const auto measured = [&](const render::SamplerKind &kind) {
        const auto s = measure_levels(card, buffers, formats, kind);
        CHECK(s.ok());
        return s ? *s : render::LevelShift{};
    };
    for (const int filter : {2, 4, 8, 16}) {
        card.textures().set_filter(render::TextureFilter::smooth, filter, 0, 0);
        const render::LevelShift before = measured(kWorld), late = measured({.level_bias = 0.375f, .of_world = true});
        CHECK(near(late.straight - before.straight, 0.375f, 0.02f) && near(late.slanted - before.slanted, 0.375f, 0.02f));
        choose_filter(card, buffers, formats, render::TextureFilter::smooth, filter);
        const render::LevelShift after = measured(kWorld);
        std::printf("%s, %s, filter %2dx: levels %.3f and %.3f too small, corrected by %.3f: %.3f and %.3f\n", info.name.c_str(), by, filter, before.straight, before.slanted, before.correction(),
                    after.straight, after.slanted);
        CHECK(near(after.straight, before.straight + before.correction(), 0.02f) && near(after.slanted, before.slanted + before.correction(), 0.02f));
        CHECK(std::min(after.straight, after.slanted) < 0.02f);
    }
    // the plain filter: nothing to correct from the front, and from the side it shows the level of the longer way
    choose_filter(card, buffers, formats, render::TextureFilter::smooth, 1);
    const render::LevelShift plain = measured(kWorld);
    CHECK(near(plain.straight, 0, 0.02f) && near(plain.slanted, 1, 0.02f));
    // flat pictures are read the same way whatever the player chose
    const render::LevelShift flat = measured({});
    CHECK(std::min(flat.straight, flat.slanted) < 0.02f && flat.slanted < 0.5f);
    for (const render::TextureFilter filter : {render::TextureFilter::nearest, render::TextureFilter::own, render::TextureFilter::smooth}) {
        choose_filter(card, buffers, formats, filter, 4);
        const render::LevelShift now = measured({});
        CHECK(near(now.straight, flat.straight, 0.001f) && near(now.slanted, flat.slanted, 0.001f));
    }
    choose_filter(card, buffers, formats, render::TextureFilter::smooth, 1);
    // the same in a picture that shows more than white
    card.wait_idle();
    formats.window = render::Format::rgba16f;
    CHECK(card.change_window(formats));
    const render::LevelShift past_white = measured(kWorld);
    CHECK(near(past_white.straight, plain.straight, 0.02f) && near(past_white.slanted, plain.slanted, 0.02f));
}

// Memory the card and the processor both reach, all gone: it is taken elsewhere, and everything drawn is right.
std::uint32_t g_refused_types = 0;
int g_refusals = 0;
PFN_vkAllocateMemory g_real_allocate = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL allocate_or_refuse(VkDevice device, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *callbacks, VkDeviceMemory *out)
{
    if ((g_refused_types >> info->memoryTypeIndex & 1u) == 0) return g_real_allocate(device, info, callbacks, out);
    ++g_refusals;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

void test_memory_runs_out(const render::DeviceInfo &info, render::Card &card)
{
    const VkPhysicalDeviceMemoryProperties &all = static_cast<render::vulkan::Memory &>(card.memory()).device().memory;
    constexpr VkMemoryPropertyFlags kBoth = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    std::uint32_t both = 0, seen = 0;
    for (std::uint32_t i = 0; i < all.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags has = all.memoryTypes[i].propertyFlags;
        if ((has & kBoth) == kBoth) both |= 1u << i;
        if ((has & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) seen |= 1u << i;
    }
    const int errors = core::logged_errors();
    g_real_allocate = std::exchange(vkAllocateMemory, allocate_or_refuse);
    g_refused_types = both;
    std::vector<std::shared_ptr<render::Buffer>> kept;
    if (both != 0 && both != seen) {                    // a card in the processor has no other
        for (const std::uint64_t size : {std::uint64_t{1} << 20, std::uint64_t{40} << 20, std::uint64_t{50} << 20}) {
            const auto b = card.memory().buffer(size, render::BufferUse::storage, render::MemoryKind::written);
            CHECK(b.ok() && (*b)->mapped().size() == size);
            if (b) kept.push_back(*b);
        }
        CHECK(g_refusals > 0);
        const auto shift = measure_levels(card, std::make_shared<render::BufferPool>(card.memory()), {.window = card.window_formats().plain});
        CHECK(shift.ok());
    }
    const int refusals = std::exchange(g_refusals, 0);
    g_refused_types = seen;                             // none at all: said, not crashed
    CHECK(!card.memory().buffer(std::uint64_t{70} << 20, render::BufferUse::storage, render::MemoryKind::written).ok());
    vkAllocateMemory = g_real_allocate;
    CHECK(card.memory().buffer(std::uint64_t{70} << 20, render::BufferUse::storage, render::MemoryKind::written).ok());
    CHECK(core::logged_errors() == errors);
    std::printf("%s: refused its own memory %d times\n", info.name.c_str(), refusals);
}

// Blocks of memory nothing lies in any more go back to the card, all but one; those that come after take their place.
int g_blocks = 0;
PFN_vkFreeMemory g_real_free = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL allocate_counted(VkDevice device, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *callbacks, VkDeviceMemory *out)
{
    ++g_blocks;
    return g_real_allocate(device, info, callbacks, out);
}
VKAPI_ATTR void VKAPI_CALL free_counted(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *callbacks)
{
    if (memory != VK_NULL_HANDLE) --g_blocks;
    g_real_free(device, memory, callbacks);
}
void test_memory_goes_back(render::Card &card)
{
    g_real_allocate = std::exchange(vkAllocateMemory, allocate_counted), g_real_free = std::exchange(vkFreeMemory, free_counted);
    g_blocks = 0;
    for (int turn = 0; turn < 3; ++turn) {
        std::vector<std::shared_ptr<render::Buffer>> many;
        for (int i = 0; i < 24; ++i) {
            const auto b = card.memory().buffer(std::uint64_t{20} << 20, render::BufferUse::storage, render::MemoryKind::card);
            CHECK(b.ok());
            if (b) many.push_back(*b);
        }
        CHECK(g_blocks >= 6);
        std::swap(many[1], many[22]);                   // given back out of their order
        many.erase(many.begin() + 5, many.begin() + 11);
        many.clear();
        CHECK(g_blocks <= 1);
    }
    vkAllocateMemory = g_real_allocate, vkFreeMemory = g_real_free;
}

// Two threads load at once: what one expects is not taken away when the other begins or ends.
void test_two_loaders(render::Card &card)
{
    const std::vector<render::ImageInfo> pictures(20, {.width = 256, .height = 256, .levels = 1, .use = render::ImageUse::sampled | render::ImageUse::shown | render::ImageUse::copied_to});
    render::Memory &memory = card.memory();
    const std::uint64_t before = memory.used();
    memory.expect(pictures);
    const std::uint64_t expected = memory.used();
    std::thread([&] { memory.expect({}), memory.expect(std::span(pictures).first(3)), memory.expect({}); }).join();
    CHECK(memory.used() >= expected);
    std::vector<std::shared_ptr<render::Image>> made;
    for (const render::ImageInfo &i : pictures) {
        const auto p = memory.image(i);
        CHECK(p.ok());
        if (p) made.push_back(*p);
    }
    if (expected > before) CHECK(memory.used() < expected + (expected - before));       // they are the ones expected, not as many again
    memory.expect({});
    made.clear();
    card.wait_idle();
    memory.expect({});
    CHECK(memory.used() == before);
}

// A list of draws as cull_emit.comp leaves it: in each bucket what is marked, in its order, and past that nothing to draw, or, where the
// number of draws is relied on, what was there before.
void test_draw_list(render::Card &card)
{
    constexpr std::uint32_t kCount = 300, kWords = (kCount + 31) / 32, kOld = 0xcdcdcdcdu;
    constexpr std::array<render::BucketRecord, 5> kBuckets{{{0, 70}, {70, 1}, {71, 1}, {72, 128}, {200, 100}}};
    const auto marked = [](std::uint32_t i) { return i < 70 ? i % 3 == 1 : i == 70 ? false : i < 200 ? true : i * 2654435761u >> 30 == 0; };
    std::vector<render::Candidate> candidates(kCount);
    std::vector<render::SubmeshRecord> submeshes(kCount);
    std::vector<std::uint32_t> marks(kWords * 2 + 1);
    for (std::uint32_t b = 0; b < kBuckets.size(); ++b)
        for (std::uint32_t i = kBuckets[b].first; i < kBuckets[b].first + kBuckets[b].count; ++i) candidates[i].bucket = b;
    for (std::uint32_t i = 0; i < kCount; ++i) {
        candidates[i].submesh = i;
        submeshes[i] = {.first_index = i * 7, .index_count = i * 3 + 3, .first_vertex = static_cast<std::int32_t>(i) - 5};
        if (marked(i)) marks[i / 32] |= 1u << i % 32, ++marks[kWords + i / 32 + 1];
    }
    for (std::uint32_t w = 1; w <= kWords; ++w) marks[kWords + w] += marks[kWords + w - 1];

    render::Memory &memory = card.memory();
    const auto draws = memory.buffer(kCount * sizeof(render::DrawCommand), render::BufferUse::storage, render::MemoryKind::read_back);
    const auto counts = memory.buffer(kBuckets.size() * 4, render::BufferUse::storage, render::MemoryKind::read_back);
    const auto records = memory.buffer(kCount * sizeof(render::DrawRecord), render::BufferUse::storage, render::MemoryKind::card);
    const auto made = card.frame(std::make_shared<render::BufferPool>(memory));
    CHECK(draws.ok() && counts.ok() && records.ok() && made.ok());
    if (!draws || !counts || !records || !made) return;
    std::ranges::fill((*draws)->mapped(), std::byte{kOld & 0xff});
    render::DrawnFrame &frame = **made;
    render::Commands &commands = frame.begin();
    const render::Slice view = frame.memory.put_one(render::CullView{}), objects = frame.memory.put_one(render::ObjectRecord{}), slides = frame.memory.take(256);
    const render::Set set = frame.set(render::SetKind::cull, {
        render::Bound::uniform(0, view), render::Bound::storage(1, frame.memory.put(std::span<const render::Candidate>(candidates))),
        render::Bound::storage(2, frame.memory.put(std::span<const render::SubmeshRecord>(submeshes))), render::Bound::storage(3, objects), render::Bound::storage(4, objects),
        render::Bound::storage(6, frame.memory.put(std::span<const std::uint32_t>(marks))), render::Bound::storage(7, frame.memory.put(std::span<const render::BucketRecord>(kBuckets))),
        render::Bound::storage(8, **counts), render::Bound::storage(9, **draws), render::Bound::storage(10, **records), render::Bound::storage(11, slides),
        render::Bound::storage(13, frame.counted()), render::Bound::storage(14, frame.memory.put_one(render::SubmeshRecord{}))});
    commands.bind(render::ComputePipe::cull_emit);
    commands.bind(set);
    commands.constants(std::array<std::uint32_t, 4>{0, kCount, 0, kWords});
    commands.dispatch((kCount + 63) / 64);
    commands.wait(render::Wait::compute_to_read_back);
    CHECK(frame.submit(nullptr) == render::Answer::fine && frame.wait() == render::Answer::fine);

    int wrong = 0;
    std::uint32_t all = 0;
    const std::uint32_t rest = card.traits().empties_rest ? 0 : kOld;
    for (std::uint32_t b = 0; b < kBuckets.size(); ++b) {
        std::uint32_t to = kBuckets[b].first;
        const auto is = [&](std::array<std::uint32_t, 5> wanted) {
            wrong += core::read_at<std::array<std::uint32_t, 5>>((*draws)->mapped(), to * sizeof(render::DrawCommand)) != wanted;
            ++to;
        };
        for (std::uint32_t i = kBuckets[b].first; i < kBuckets[b].first + kBuckets[b].count; ++i)
            if (marked(i)) is({i * 3 + 3, 1, i * 7, i - 5, to});
        const std::uint32_t count = to - kBuckets[b].first;
        CHECK(core::read_at<std::uint32_t>((*counts)->mapped(), b * 4) == count);
        all += count;
        while (to < kBuckets[b].first + kBuckets[b].count) is({rest, rest, rest, rest, rest});
    }
    CHECK(wrong == 0 && frame.told().draws == all && all > 150 && all < 250);
}

// How far the card has come with a picture can be asked while it is at it, as after it is lost.
void test_last_seen(render::Card &card)
{
    constexpr std::array<const char *, 8> kPasses{"0", "1", "2", "3", "4", "5", "6", "7"};
    const auto buffers = std::make_shared<render::BufferPool>(card.memory());
    const auto to = card.memory().buffer(std::uint64_t{64} << 20, render::BufferUse::storage | render::BufferUse::copied_to, render::MemoryKind::card);
    std::array<std::unique_ptr<render::DrawnFrame>, 2> frames;
    for (auto &f : frames)
        if (auto made = card.frame(buffers); made) f = std::move(*made);
    CHECK(to.ok() && frames[0] && frames[1]);
    if (!to || !frames[0] || !frames[1]) return;
    const auto send = [&](render::DrawnFrame &frame, int fills) {
        render::Commands &commands = frame.begin();
        for (const char *pass : kPasses) {
            for (int i = 0; i < fills; ++i) commands.wait(render::Wait::any_to_copy), commands.fill(**to, 0, (*to)->size(), 0);
            frame.mark(pass);
        }
        CHECK(frame.submit(nullptr) == render::Answer::fine);
    };
    for (auto &f : frames) {
        CHECK(f->last_seen().empty());
        send(*f, 1);
        CHECK(f->wait() == render::Answer::fine && f->last_seen().empty());
    }
    send(*frames[0], 16), send(*frames[1], 1);
    std::vector<std::string> told;                      // of the first
    for (;;) {
        const std::string second = frames[1]->last_seen(), first = frames[0]->last_seen();
        if (told.empty() || told.back() != first) told.push_back(first);
        if (first == "past its last pass") break;
        CHECK(second == "not begun" || second == "before its first pass");
    }
    std::size_t passes = 0;
    for (std::size_t i = 1; i < kPasses.size(); ++i) passes += std::ranges::find(told, "in the pass \"" + std::to_string(i) + "\", " + std::to_string(i) + " of 7") != told.end();
    CHECK(passes >= 2 && std::ranges::is_sorted(told.end() - 1 - static_cast<std::ptrdiff_t>(passes), told.end() - 1) && told.size() <= passes + 3);
    for (auto &f : frames) CHECK(f->wait() == render::Answer::fine);
    CHECK(frames[1]->last_seen().empty());
}

} // namespace

void test_cards(const char *only)
{
    test_correction();
    core::JobPool jobs(5);
    for (const render::CardApi api : {render::CardApi::vulkan, render::CardApi::direct3d11}) {
        const std::string word = api == render::CardApi::vulkan ? "vulkan" : "direct3d11";
        if (only && word != only) continue;
#ifndef _WIN32
        if (api == render::CardApi::direct3d11) continue;
#endif
        const auto cards = render::list_devices(api);
        CHECK(cards.ok());
        if (!cards) continue;
        for (const render::DeviceInfo &info : *cards) {
            if (!info.lacks.empty()) continue;
            const int errors = core::logged_errors();
            render::PictureFormats formats;
            const std::unique_ptr<render::Card> card = card_of(info, api, jobs, formats);
            if (!card) continue;
            if (api == render::CardApi::vulkan) {
                test_memory_runs_out(info, *card), test_memory_goes_back(*card);
                const std::unique_ptr<render::Card> other = card_of(info, api, jobs, formats, true);
                CHECK(other && other->traits().empties_rest && card->traits().empties_rest == (info.vendor == 0x1002));
                if (other) test_draw_list(*card), test_draw_list(*other), test_last_seen(*other);
            }
            test_two_loaders(*card);
            test_levels(info, api, *card, formats);
            CHECK(core::logged_errors() == errors);
        }
    }
}
