// A card talked to with Direct3D 11.
#include "render/card/card.h"

#include <array>

#include "render/d3d11/commands.h"
#include "render/d3d11/device.h"
#include "render/d3d11/frame.h"
#include "render/d3d11/memory.h"
#include "render/d3d11/pipes.h"
#include "render/d3d11/slots.h"
#include "render/d3d11/swapchain.h"
#include "render/d3d11/texture_table.h"
#include "render/d3d11/uploader.h"

namespace render::d3d11 {
namespace {

class Direct3DCard final : public Card {
public:
    static core::Result<std::unique_ptr<Card>> create(const CardSetup &setup)
    {
        auto device = Device::create(setup);
        if (!device) return core::Error{device.error()};
        std::unique_ptr<Direct3DCard> c(new Direct3DCard(std::move(*device), setup));
        auto textures = TextureTable::create(c->memory_, c->copies_, setup.anisotropy);
        if (!textures) return core::Error{textures.error()};
        c->textures_ = std::move(*textures);
        c->look_at_window_formats();
        if (c->device_->window) c->window_ = std::make_unique<Swapchain>(c->memory_, c->formats_);
        return std::unique_ptr<Card>(std::move(c));
    }
    ~Direct3DCard() override { wait_idle(); }

    const DeviceInfo &info() const override { return device_->info; }
    CardTraits traits() const override { return {.counts_draws = false, .merges_draws = true}; }
    WindowFormats window_formats() const override { return formats_; }
    void look_at_window_formats() override
    {
        const WindowFormats now = d3d11::window_formats(*device_);
        const Format plain = window_ ? formats_.plain : now.plain;          // the pipes are made for it
        formats_ = now, formats_.plain = plain;
        device_->info.hdr = formats_.bright != Format::none;
        if (window_) window_->can_show(formats_);
    }
    void wait_idle() override
    {
        device_->wait_idle();
        memory_.fetch();
    }
    render::Memory &memory() override { return memory_; }
    render::TextureTable &textures() override { return *textures_; }
    render::Copies &copies() override { return copies_; }
    Window *window() override { return window_.get(); }
    core::Result<bool> make_pipes(const PictureFormats &formats) override
    {
        if (const auto made = pipes_.make(jobs_); !made) return made;
        return warm_up(formats);
    }
    bool change_window(const PictureFormats &) override { return true; }    // a pipe is good for every format here
    core::Result<std::unique_ptr<render::DrawnFrame>> frame(std::shared_ptr<BufferPool> buffers) override { return DrawnFrame::create(memory_, pipes_, *textures_, checks_, std::move(buffers)); }

private:
    Direct3DCard(std::unique_ptr<Device> device, const CardSetup &setup)
        : device_(std::move(device)), memory_(*device_), copies_(memory_), pipes_(*device_), jobs_(setup.jobs), checks_(setup.checks) {}

    // Drivers finish a shader when something is first drawn with it. So something is, that shows nothing: every corner lies in one point.
    core::Result<bool> warm_up(const PictureFormats &formats)
    {
        Commands commands(memory_, pipes_, textures_.get(), false);
        commands.start();
        auto depth = memory_.image({.format = formats.depth, .width = 4, .height = 4, .use = ImageUse::drawn_into});
        if (!depth) return core::Error{depth.error()};
        for (std::size_t i = 0; i < static_cast<std::size_t>(Pipe::count); ++i) {
            const Pipe pipe = static_cast<Pipe>(i);
            auto color = memory_.image({.format = format_of(recipe(pipe).target, formats), .width = 4, .height = 4, .use = ImageUse::drawn_into});
            if (!color) return core::Error{color.error()};
            const ColorTarget target{.image = color->get()};
            commands.begin_pass({.colors = {&target, 1}, .depth = recipe(pipe).target == Target::scene ? depth->get() : nullptr, .extent = {4, 4}});
            commands.bind(pipe);
            commands.depth(true, true);
            commands.stencil(true, 0);
            commands.clip(0, 0, 0, 0);
            commands.draw(3, 1, 0);
            commands.end_pass();
        }
        // With nothing bound the others read zeros and write nowhere. gather.comp looks through a list for its end, which zeros never are.
        const auto ends = memory_.buffer(1024, BufferUse::storage | BufferUse::copied_to, MemoryKind::card);
        if (!ends) return core::Error{ends.error()};
        commands.fill(**ends, 0, (*ends)->size(), 0xffffffffu);
        for (std::size_t i = 0; i < static_cast<std::size_t>(ComputePipe::count); ++i) {
            const ComputePipe pipe = static_cast<ComputePipe>(i);
            if (pipe == ComputePipe::gather) {
                std::array<ID3D11ShaderResourceView *, kReads - kFirstOfSet> lists{};
                lists.fill(own(**ends).readable(0));
                device_->context->CSSetShaderResources(kFirstOfSet, static_cast<UINT>(lists.size()), lists.data());
            }
            commands.bind(pipe);
            commands.dispatch(1, 1, 1);
        }
        device_->context->ClearState();
        device_->wait_idle();
        return true;
    }

    std::unique_ptr<Device> device_;
    Memory memory_;
    Copies copies_;
    std::unique_ptr<TextureTable> textures_;
    Pipes pipes_;
    WindowFormats formats_;
    std::unique_ptr<Swapchain> window_;
    core::JobPool *jobs_;
    bool checks_;
};

} // namespace

core::Result<std::unique_ptr<Card>> make_card(const CardSetup &setup) { return Direct3DCard::create(setup); }

} // namespace render::d3d11
