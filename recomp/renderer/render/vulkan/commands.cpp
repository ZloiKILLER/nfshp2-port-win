#include "render/vulkan/commands.h"

#include <algorithm>

#include "render/records.h"
#include "render/vulkan/pipelines.h"

namespace render::vulkan {
namespace {

constexpr VkPipelineStageFlags2 kShaders = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr VkPipelineStageFlags2 kDepth = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
constexpr VkAccessFlags2 kWrites = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;

ImageState state_for(Use use)
{
    switch (use) {
    case Use::color_target:
        return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
    case Use::depth_target:
        return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepth,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    case Use::depth_read:
        return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, kDepth | kShaders,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    case Use::sampled: return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kShaders, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    case Use::stored:
        return {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    case Use::copied_from: return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT};
    case Use::copied_to: return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
    case Use::shown: return {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_NONE, 0};
    }
    return {};
}

// One level into the next.
constexpr ImageState kCopiedWithin{VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};

VkImageSubresourceLayers level_of(const Image &image, std::uint32_t level)
{
    const VkImageAspectFlags part = image.info().format == Format::depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    return {part, level, 0, 1};
}

} // namespace

void Commands::start(VkCommandBuffer handle)
{
    handle_ = handle;
    images_.clear();
    memory_.clear();
    layout_ = textures_for_ = VK_NULL_HANDLE;
}

void Commands::use(render::Image &image, Use next, bool forget) { change(own(image), state_for(next), forget); }

void Commands::change(Image &image, const ImageState &want, bool forget)
{
    ImageState &is = image.state;
    if (is.layout == want.layout && ((is.access | want.access) & kWrites) == 0) return;         // read before, read again
    for (VkImageMemoryBarrier2 &waiting : images_)
        if (waiting.image == image.handle()) {          // changed again before anything used it: one change, to the later use
            waiting.dstStageMask = want.stages;
            waiting.dstAccessMask = want.access;
            waiting.newLayout = want.layout;
            if (forget) waiting.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            is = want;
            return;
        }
    VkImageMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = is.stages;
    b.srcAccessMask = is.access & kWrites;
    b.dstStageMask = want.stages;
    b.dstAccessMask = want.access;
    b.oldLayout = forget ? VK_IMAGE_LAYOUT_UNDEFINED : is.layout;
    b.newLayout = want.layout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image.handle();
    b.subresourceRange = {image.aspect(), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    images_.push_back(b);
    is = want;
}

void Commands::wait(Wait what)
{
    VkMemoryBarrier2 b{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    constexpr VkPipelineStageFlags2 kDraw = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT |
                                            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    constexpr VkAccessFlags2 kDrawReads = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                                          VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    switch (what) {
    case Wait::copy_to_any:
        b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        break;
    case Wait::compute_to_compute:
        b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        break;
    case Wait::compute_to_draw:
        b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.dstStageMask = kDraw;
        b.dstAccessMask = kDrawReads;
        break;
    case Wait::any_to_compute:
        b.srcStageMask = kDraw | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        break;
    case Wait::any_to_copy:
        b.srcStageMask = kDraw | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        b.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        break;
    case Wait::compute_to_read_back:
        b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        b.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        break;
    case Wait::copy_to_read_back:
        b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        b.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        break;
    }
    memory_.push_back(b);
}

void Commands::flush()
{
    if (images_.empty() && memory_.empty()) return;
    VkDependencyInfo info{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = static_cast<std::uint32_t>(memory_.size());
    info.pMemoryBarriers = memory_.data();
    info.imageMemoryBarrierCount = static_cast<std::uint32_t>(images_.size());
    info.pImageMemoryBarriers = images_.data();
    vkCmdPipelineBarrier2(handle_, &info);
    images_.clear();
    memory_.clear();
}

void Commands::begin_pass(const PassInfo &pass)
{
    flush();
    VkRenderingAttachmentInfo colors[4];
    std::uint32_t count = 0;
    for (const ColorTarget &c : pass.colors) {
        VkRenderingAttachmentInfo &a = colors[count++];
        a = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = own(*c.image).view_of(0, c.layer);
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = c.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : c.forget ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.clearValue.color = {{0, 0, 0, c.alpha}};
    }
    VkRenderingAttachmentInfo depth{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingInfo info{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO};
    const PixelRect area = pass.area.size.width > 0 ? pass.area : PixelRect{0, 0, pass.extent};
    info.renderArea = {{area.x, area.y}, {area.size.width, area.size.height}};
    info.layerCount = 1;
    info.colorAttachmentCount = count;
    info.pColorAttachments = colors;
    if (pass.depth) {
        depth.imageView = own(*pass.depth).view_of(0, 0);
        depth.imageLayout = pass.writes_depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        depth.loadOp = pass.clear_depth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        depth.storeOp = !pass.writes_depth ? VK_ATTACHMENT_STORE_OP_NONE
                        : pass.keep_depth  ? VK_ATTACHMENT_STORE_OP_STORE
                                           : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.clearValue.depthStencil = {0.0f, 0};                      // far away
        info.pDepthAttachment = &depth;
        info.pStencilAttachment = &depth;
    }
    vkCmdBeginRendering(handle_, &info);
    view(pass.extent);
    clip(area.x, area.y, area.size.width, area.size.height);
}

void Commands::end_pass() { vkCmdEndRendering(handle_); }

void Commands::view(float x, float y, float width, float height, float near_depth, float far_depth)
{
    const VkViewport v{x, y, width, height, near_depth, far_depth};
    vkCmdSetViewport(handle_, 0, 1, &v);
}

void Commands::clip(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height)
{
    const VkRect2D r{{x, y}, {width, height}};
    vkCmdSetScissor(handle_, 0, 1, &r);
}

void Commands::dispatch(std::uint32_t x, std::uint32_t y, std::uint32_t z)
{
    flush();
    vkCmdDispatch(handle_, x, y, z);
}

void Commands::dispatch_told(const BufferPlace &groups)
{
    flush();
    vkCmdDispatchIndirect(handle_, handle_of(groups.buffer), groups.at);
}

void Commands::bind(Pipe pipe)
{
    vkCmdBindPipeline(handle_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.handle(pipe));
    const Recipe &r = recipe(pipe);
    layout_ = pipelines_.layout_of(r.sees);
    stages_ = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    if (!r.reads_textures() || textures_for_ == layout_) return;
    const VkDescriptorSet textures = pipelines_.textures();
    vkCmdBindDescriptorSets(handle_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &textures, 0, nullptr);
    textures_for_ = layout_;
}

void Commands::bind(ComputePipe pipe)
{
    vkCmdBindPipeline(handle_, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_.handle(pipe));
    layout_ = pipelines_.layout_of(pipe);
    stages_ = VK_SHADER_STAGE_COMPUTE_BIT;
}

void Commands::bind(const Set &set)
{
    const auto handle = reinterpret_cast<VkDescriptorSet>(set.value);
    const VkPipelineLayout layout = pipelines_.layout_of(set.kind);
    switch (set.kind) {
    case SetKind::view: {
        const VkDescriptorSet both[] = {pipelines_.textures(), handle};
        vkCmdBindDescriptorSets(handle_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, both, 0, nullptr);
        textures_for_ = layout;
        break;
    }
    case SetKind::screen:
    case SetKind::lamps:
        vkCmdBindDescriptorSets(handle_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &handle, 0, nullptr);
        textures_for_ = VK_NULL_HANDLE; // it took their place
        break;
    case SetKind::cull:
    case SetKind::image:
    case SetKind::skin: vkCmdBindDescriptorSets(handle_, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &handle, 0, nullptr); break;
    case SetKind::gather:               // CardTraits::merges_draws: not of this half
    case SetKind::count: break;
    }
}

void Commands::constants(std::span<const std::byte> bytes) { vkCmdPushConstants(handle_, layout_, stages_, 0, static_cast<std::uint32_t>(bytes.size()), bytes.data()); }

void Commands::depth(bool tests, bool writes)
{
    vkCmdSetDepthTestEnable(handle_, tests);
    vkCmdSetDepthWriteEnable(handle_, writes);
}

void Commands::stencil(bool tests, std::uint8_t value)
{
    vkCmdSetStencilTestEnable(handle_, tests);
    vkCmdSetStencilReference(handle_, VK_STENCIL_FACE_FRONT_AND_BACK, value);
}

void Commands::vertices(std::span<const BufferPlace> buffers)
{
    VkBuffer handles[2];
    VkDeviceSize at[2];
    const std::uint32_t count = static_cast<std::uint32_t>(std::min(buffers.size(), std::size(handles)));
    for (std::uint32_t i = 0; i < count; ++i) handles[i] = handle_of(buffers[i].buffer), at[i] = buffers[i].at;
    vkCmdBindVertexBuffers(handle_, 0, count, handles, at);
}

void Commands::indices(const BufferPlace &place, bool wide) { vkCmdBindIndexBuffer(handle_, handle_of(place.buffer), place.at, wide ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16); }
void Commands::draw(std::uint32_t count, std::uint32_t instances, std::uint32_t first_instance) { vkCmdDraw(handle_, count, instances, 0, first_instance); }

void Commands::draw_indexed(std::uint32_t count, std::uint32_t first_index, std::int32_t first_vertex, std::uint32_t first_instance)
{
    vkCmdDrawIndexed(handle_, count, 1, first_index, first_vertex, first_instance);
}

void Commands::draw_commands(const BufferPlace &commands, std::uint32_t count, const BufferPlace &counted)
{
    if (counted.buffer) vkCmdDrawIndexedIndirectCount(handle_, handle_of(commands.buffer), commands.at, handle_of(counted.buffer), counted.at, count, sizeof(DrawCommand));
    else vkCmdDrawIndexedIndirect(handle_, handle_of(commands.buffer), commands.at, count, sizeof(DrawCommand));
}

void Commands::copy(const render::Buffer &from, std::uint64_t from_at, render::Buffer &to, std::uint64_t to_at, std::uint64_t size)
{
    flush();
    const VkBufferCopy region{from_at, to_at, size};
    vkCmdCopyBuffer(handle_, handle_of(from), handle_of(to), 1, &region);
}

void Commands::copy(const render::Buffer &from, std::uint64_t from_at, render::Image &to)
{
    flush();
    VkBufferImageCopy region{};
    region.bufferOffset = from_at;
    region.imageSubresource = level_of(own(to), 0);
    region.imageExtent = {to.info().width, to.info().height, 1};
    vkCmdCopyBufferToImage(handle_, handle_of(from), own(to).handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void Commands::copy(render::Image &from, render::Buffer &to)
{
    flush();
    VkBufferImageCopy region{};
    region.imageSubresource = level_of(own(from), 0);
    region.imageExtent = {from.info().width, from.info().height, 1};
    vkCmdCopyImageToBuffer(handle_, own(from).handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, handle_of(to), 1, &region);
}

void Commands::copy(render::Image &from, render::Image &to)
{
    flush();
    VkImageCopy region{};
    region.srcSubresource = level_of(own(from), 0);
    region.dstSubresource = level_of(own(to), 0);
    region.extent = {from.info().width, from.info().height, 1};
    vkCmdCopyImage(handle_, own(from).handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, own(to).handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void Commands::fill(render::Buffer &buffer, std::uint64_t at, std::uint64_t size, std::uint32_t value)
{
    flush();
    vkCmdFillBuffer(handle_, handle_of(buffer), at, size, value);
}

void Commands::smaller_levels(render::Image &image, Extent used)
{
    Image &i = own(image);
    change(i, kCopiedWithin, false);
    const auto side = [](std::uint32_t whole, std::uint32_t level) { return static_cast<std::int32_t>(std::max(whole >> level, 1u)); };
    for (std::uint32_t level = 1; level < i.info().levels; ++level) {
        flush();
        VkImageBlit blit{};
        blit.srcSubresource = level_of(i, level - 1);
        blit.dstSubresource = level_of(i, level);
        blit.srcOffsets[1] = {side(used.width, level - 1), side(used.height, level - 1), 1};
        blit.dstOffsets[1] = {side(used.width, level), side(used.height, level), 1};
        vkCmdBlitImage(handle_, i.handle(), VK_IMAGE_LAYOUT_GENERAL, i.handle(), VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
        VkMemoryBarrier2 done{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        done.srcStageMask = done.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        done.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        done.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        memory_.push_back(done);
    }
    use(image, Use::sampled, false);
}

} // namespace render::vulkan
