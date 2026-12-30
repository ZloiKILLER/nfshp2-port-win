// A card talked to with Vulkan 1.3.
#include "render/card/card.h"
#include "render/vulkan/device.h"
#include "render/vulkan/frame.h"
#include "render/vulkan/memory.h"
#include "render/vulkan/pipelines.h"
#include "render/vulkan/swapchain.h"
#include "render/vulkan/texture_table.h"
#include "render/vulkan/uploader.h"

namespace render::vulkan {
namespace {

class VulkanCard final : public Card {
public:
    static core::Result<std::unique_ptr<Card>> create(const CardSetup &setup)
    {
        auto device = Device::create(setup);
        if (!device) return core::Error{device.error()};
        std::unique_ptr<VulkanCard> c(new VulkanCard(std::move(*device), setup));
        auto textures = TextureTable::create(c->memory_, c->copies_, setup.anisotropy);
        if (!textures) return core::Error{textures.error()};
        c->textures_ = std::move(*textures);
        c->pipelines_ = std::make_unique<Pipelines>(*c->device_, *c->textures_);
        if (const auto made = c->pipelines_->make_layouts(); !made) return core::Error{made.error()};
        c->look_at_window_formats();
        if (c->device_->surface) c->window_ = std::make_unique<Swapchain>(*c->device_, c->memory_, c->formats_);
        return std::unique_ptr<Card>(std::move(c));
    }
    ~VulkanCard() override { device_->wait_idle(); }

    const DeviceInfo &info() const override { return device_->info; }
    CardTraits traits() const override { return {.counts_draws = device_->counts_draws, .empties_rest = device_->empties_rest}; }
    WindowFormats window_formats() const override { return formats_; }
    void look_at_window_formats() override
    {
        const WindowFormats now = vulkan::window_formats(*device_);
        const Format plain = window_ ? formats_.plain : now.plain;          // the pipes are made for it
        formats_ = now, formats_.plain = plain;
        device_->info.hdr = formats_.bright != Format::none;
        if (window_) window_->can_show(formats_);
    }
    void wait_idle() override { device_->wait_idle(); }
    render::Memory &memory() override { return memory_; }
    render::TextureTable &textures() override { return *textures_; }
    render::Copies &copies() override { return copies_; }
    Window *window() override { return window_.get(); }
    core::Result<bool> make_pipes(const PictureFormats &formats) override { return pipelines_->make(formats, jobs_, shader_costs_, cache_folder_); }
    bool change_window(const PictureFormats &formats) override { return pipelines_->change_window(formats); }
    core::Result<std::unique_ptr<render::DrawnFrame>> frame(std::shared_ptr<BufferPool> buffers) override { return DrawnFrame::create(memory_, *pipelines_, std::move(buffers)); }

private:
    VulkanCard(std::unique_ptr<Device> device, const CardSetup &setup)
        : device_(std::move(device)), memory_(*device_), copies_(memory_), jobs_(setup.jobs), cache_folder_(setup.cache_folder), shader_costs_(setup.shader_costs) {}

    std::unique_ptr<Device> device_;
    Memory memory_;
    Copies copies_;
    std::unique_ptr<TextureTable> textures_;
    std::unique_ptr<Pipelines> pipelines_;
    WindowFormats formats_;
    std::unique_ptr<Swapchain> window_;
    core::JobPool *jobs_;
    std::filesystem::path cache_folder_;
    bool shader_costs_;
};

} // namespace

core::Result<std::unique_ptr<Card>> make_card(const CardSetup &setup) { return VulkanCard::create(setup); }

} // namespace render::vulkan
