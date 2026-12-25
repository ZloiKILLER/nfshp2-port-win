#include "render/vulkan/swapchain.h"

#include <algorithm>

#include "core/log.h"
#include "render/vulkan/frame.h"

namespace render::vulkan {

namespace {

constexpr std::uint64_t kLongest = 1'000'000'000;       // nanoseconds: for the window's next picture

std::vector<VkSurfaceFormatKHR> formats_of(const Device &device)
{
    std::uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(device.physical, device.surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(device.physical, device.surface, &count, formats.data());
    formats.resize(count);
    return formats;
}

} // namespace

// 8 bits a channel for what stays within white; for what goes past it scRGB, else HDR10.
WindowFormats window_formats(const Device &device)
{
    WindowFormats out;
    if (!device.surface) return out;
    const std::vector<VkSurfaceFormatKHR> formats = formats_of(device);
    auto shows = [&](Format format, VkColorSpaceKHR space) {
        return std::any_of(formats.begin(), formats.end(), [&](const VkSurfaceFormatKHR &f) { return f.format == vk_format(format) && f.colorSpace == space; });
    };
    for (const Format f : {Format::rgba8, Format::bgra8})               // the last one there is wins
        if (shows(f, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)) out.plain = f;
    for (const Format f : {Format::bgra10, Format::rgba10})
        if (shows(f, VK_COLOR_SPACE_HDR10_ST2084_EXT)) out.bright = f, out.hdr10 = true;
    if (shows(Format::rgba16f, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT)) out.bright = Format::rgba16f, out.hdr10 = false;
    return out;
}

Swapchain::~Swapchain() { drop(); }

void Swapchain::drop()
{
    device_.wait_idle();
    images_.clear();
    for (VkSemaphore s : drawn_) vkDestroySemaphore(device_.handle, s, nullptr);
    drawn_.clear();
    if (handle_) vkDestroySwapchainKHR(device_.handle, handle_, nullptr);
    handle_ = VK_NULL_HANDLE;
}

void Swapchain::ask(int width, int height, bool vsync)
{
    if (width == width_ && height == height_ && vsync == vsync_) return;
    width_ = width;
    height_ = height;
    vsync_ = vsync;
    stale_ = true;
}

void Swapchain::show_past_white(bool past)
{
    if (past == past_white_) return;
    past_white_ = past;
    stale_ = true;
}

VkResult Swapchain::make()
{
    drop();
    const Format format = past_white_ ? formats_.bright : formats_.plain;
    VkSurfaceCapabilitiesKHR can{};
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device_.physical, device_.surface, &can);
    if (r != VK_SUCCESS) return r;
    VkExtent2D size = can.currentExtent;
    if (size.width == 0xffffffffu)
        size = {std::clamp(static_cast<std::uint32_t>(std::max(width_, 0)), can.minImageExtent.width, can.maxImageExtent.width),
                std::clamp(static_cast<std::uint32_t>(std::max(height_, 0)), can.minImageExtent.height, can.maxImageExtent.height)};
    if (size.width == 0 || size.height == 0) return VK_NOT_READY;

    std::uint32_t count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(device_.physical, device_.surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(device_.physical, device_.surface, &count, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_)
        for (const VkPresentModeKHR wanted : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})         // the last one there is wins
            if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) mode = wanted;

    VkSwapchainCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = device_.surface;
    info.minImageCount = std::max(can.minImageCount, 3u);
    if (can.maxImageCount > 0) info.minImageCount = std::min(info.minImageCount, can.maxImageCount);
    info.imageFormat = vk_format(format);
    info.imageColorSpace = !past_white_ ? VK_COLOR_SPACE_SRGB_NONLINEAR_KHR : formats_.hdr10 ? VK_COLOR_SPACE_HDR10_ST2084_EXT : VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    info.imageExtent = size;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (can.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0 ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : can.currentTransform;
    info.compositeAlpha = (can.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) != 0 ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    r = vkCreateSwapchainKHR(device_.handle, &info, nullptr, &handle_);
    if (r != VK_SUCCESS) return r;
    vkGetSwapchainImagesKHR(device_.handle, handle_, &count, nullptr);
    std::vector<VkImage> images(count);
    vkGetSwapchainImagesKHR(device_.handle, handle_, &count, images.data());
    const VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (VkImage i : images) {
        images_.push_back(std::make_unique<Image>(memory_, ImageInfo{.format = format, .width = size.width, .height = size.height, .use = ImageUse::drawn_into}, i, Allocation{}, false));
        VkSemaphore s = VK_NULL_HANDLE;
        r = vkCreateSemaphore(device_.handle, &semaphore, nullptr, &s);
        if (r != VK_SUCCESS) return r;
        drawn_.push_back(s);
    }
    stale_ = false;
    core::log_info("the window's pictures: {} of {} x {}, {}{}", count, size.width, size.height, past_white_ ? "past white, " : "", mode == VK_PRESENT_MODE_FIFO_KHR ? "in step with the screen" : "as fast as they come");
    return VK_SUCCESS;
}

render::Image *Swapchain::acquire(render::DrawnFrame &frame, Answer &answer)
{
    VkResult result = VK_SUCCESS;
    render::Image *const next = acquire(static_cast<DrawnFrame &>(frame).acquired, result);
    answer = answer_of(result, "the window's next picture");
    return next;
}

render::Image *Swapchain::acquire(VkSemaphore done, VkResult &result)
{
    result = VK_SUCCESS;
    if (width_ <= 0 || height_ <= 0) return nullptr;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (stale_ || !handle_) {
            result = make();
            if (result == VK_NOT_READY) result = VK_SUCCESS;            // minimised
            if (stale_) return nullptr;
        }
        result = vkAcquireNextImageKHR(device_.handle, handle_, kLongest, done, VK_NULL_HANDLE, &index_);
        if (result == VK_TIMEOUT || result == VK_NOT_READY) {           // the screen is off or locked: another time
            result = VK_SUCCESS;
            return nullptr;
        }
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
            if (result == VK_SUBOPTIMAL_KHR) stale_ = true;             // good for this once
            result = VK_SUCCESS;
            images_[index_]->state = {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0};         // after the semaphore's stage
            return images_[index_].get();
        }
        if (result != VK_ERROR_OUT_OF_DATE_KHR) return nullptr;
        stale_ = true;
    }
    result = VK_SUCCESS;                                // the window changes faster than its pictures: another time
    return nullptr;
}

Answer Swapchain::present()
{
    VkPresentInfoKHR info{.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &drawn_[index_];
    info.swapchainCount = 1;
    info.pSwapchains = &handle_;
    info.pImageIndices = &index_;
    const VkResult r = device_.present(info);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
        stale_ = true;
        return Answer::fine;
    }
    return answer_of(r, "showing a picture");
}

} // namespace render::vulkan
