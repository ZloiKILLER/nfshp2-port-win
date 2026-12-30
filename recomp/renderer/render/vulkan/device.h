// The card: instance, device and its one queue.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/native_window.h"
#include "core/result.h"
#include "render/card/card.h"
#include "render/vulkan/functions.h"

namespace render::vulkan {

class Device {
public:
    static core::Result<std::unique_ptr<Device>> create(const CardSetup &setup);
    ~Device();
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    // One queue for all threads; the lock is held inside.
    VkResult submit(const VkSubmitInfo2 &info, VkFence fence);
    VkResult present(const VkPresentInfoKHR &info);
    void wait_idle();

    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice handle = VK_NULL_HANDLE;
    std::uint32_t queue_family = 0;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceMemoryProperties memory{};
    DeviceInfo info;
    bool counts_draws = true;           // the number of draws may come from a buffer the card wrote (vkCmdDrawIndexedIndirectCount)
    bool empties_rest = false;          // and the commands past it are made empty: CardTraits
    bool can_tell_shader_costs = false;
    double timestamp_ns = 0;            // of one count; 0: the card has no clock
    std::uint64_t timestamp_mask = 0;

private:
    Device() = default;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::mutex queue_lock_;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
};

Answer answer_of(VkResult result, const char *what);                        // anything but success goes into the log

} // namespace render::vulkan
