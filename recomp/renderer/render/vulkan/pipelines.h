// The pipes as Vulkan's pipelines, all made before the first picture, on the threads of the job pool: nothing is compiled while driving.
#pragma once
#include <array>
#include <filesystem>

#include "core/jobs.h"
#include "render/card/commands.h"
#include "render/card/frame.h"
#include "render/vulkan/device.h"

namespace render::vulkan {

class TextureTable;

class Pipelines {
public:
    Pipelines(Device &device, const TextureTable &textures) : device_(device), table_(textures) {}
    ~Pipelines();
    Pipelines(const Pipelines &) = delete;
    Pipelines &operator=(const Pipelines &) = delete;

    core::Result<bool> make_layouts();  // and the samplers: before anything else
    core::Result<bool> make(const PictureFormats &formats, core::JobPool *jobs, bool tell_costs, const std::filesystem::path &cache_folder);
    // The ones that draw into the finished picture and the window, once more for formats of another kind. The card must be done with them.
    bool change_window(const PictureFormats &formats);

    VkPipeline handle(Pipe pipe) const { return pipes_[static_cast<std::size_t>(pipe)]; }
    VkPipeline handle(ComputePipe pipe) const { return computes_[static_cast<std::size_t>(pipe)]; }
    VkPipelineLayout layout_of(Sees sees) const;
    VkPipelineLayout layout_of(ComputePipe pipe) const;
    VkPipelineLayout layout_of(SetKind kind) const;     // that a set of this kind is bound with
    VkDescriptorSetLayout set_layout_of(SetKind kind) const { return sets_[static_cast<std::size_t>(kind)]; }
    VkSampler sampler(Filter filter) const { return filter == Filter::linear ? linear_ : nearest_; }
    VkDescriptorSet textures() const;   // the texture table

private:
    VkResult make_graphics(Pipe pipe, const PictureFormats &formats, bool tell_costs);
    VkResult make_compute(ComputePipe pipe, bool tell_costs);
    void note_costs(const char *name, VkPipeline pipeline);
    void open_cache(const std::filesystem::path &folder);
    void save_cache();

    Device &device_;
    const TextureTable &table_;
    std::array<VkDescriptorSetLayout, static_cast<std::size_t>(SetKind::count)> sets_{};
    VkPipelineLayout surfaces_ = VK_NULL_HANDLE, quads_ = VK_NULL_HANDLE, cast_ = VK_NULL_HANDLE, screen_ = VK_NULL_HANDLE, lamps_ = VK_NULL_HANDLE;
    VkPipelineLayout cull_ = VK_NULL_HANDLE, image_ = VK_NULL_HANDLE, skin_ = VK_NULL_HANDLE;
    VkSampler linear_ = VK_NULL_HANDLE, nearest_ = VK_NULL_HANDLE;
    VkPipelineCache cache_ = VK_NULL_HANDLE;
    std::filesystem::path cache_file_;
    std::array<VkPipeline, static_cast<std::size_t>(Pipe::count)> pipes_{};
    std::array<VkPipeline, static_cast<std::size_t>(ComputePipe::count)> computes_{};
};

} // namespace render::vulkan
