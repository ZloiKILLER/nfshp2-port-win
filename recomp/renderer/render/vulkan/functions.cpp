#include "render/vulkan/functions.h"

#include <mutex>

#define X(name) PFN_##name name = nullptr;
RENDER_VULKAN_START(X)
RENDER_VULKAN_INSTANCE(X)
RENDER_VULKAN_OPTIONAL(X)
#undef X

namespace render::vulkan {
namespace {

std::mutex g_loading;

template <class F>
void look_up(F &function, PFN_vkGetInstanceProcAddr get, VkInstance instance, const char *name)
{
    const PFN_vkVoidFunction found = get(instance, name);
    if (found) function = reinterpret_cast<F>(found);
}

} // namespace

bool load_vulkan_start(PFN_vkGetInstanceProcAddr get)
{
    std::lock_guard hold(g_loading);
    bool all = true;
#define X(name) look_up(name, get, nullptr, #name); all = all && name;
    RENDER_VULKAN_START(X)
#undef X
    return all;
}

bool load_vulkan_instance(PFN_vkGetInstanceProcAddr get, VkInstance instance)
{
    std::lock_guard hold(g_loading);
    bool all = true;
#define X(name) look_up(name, get, instance, #name); all = all && name;
    RENDER_VULKAN_INSTANCE(X)
#undef X
#define X(name) look_up(name, get, instance, #name);
    RENDER_VULKAN_OPTIONAL(X)
#undef X
    return all;
}

const char *result_text(VkResult result)
{
    switch (result) {
    case VK_SUCCESS: return "success";
    case VK_NOT_READY: return "not ready";
    case VK_TIMEOUT: return "timeout";
    case VK_INCOMPLETE: return "incomplete";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "out of memory";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "out of the card's memory";
    case VK_ERROR_INITIALIZATION_FAILED: return "initialization failed";
    case VK_ERROR_DEVICE_LOST: return "the card is lost";
    case VK_ERROR_MEMORY_MAP_FAILED: return "memory could not be mapped";
    case VK_ERROR_LAYER_NOT_PRESENT: return "a layer is not installed";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "an extension is missing";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "a feature is missing";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "the driver does not fit";
    case VK_ERROR_TOO_MANY_OBJECTS: return "too many objects";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "a format is not supported";
    case VK_ERROR_SURFACE_LOST_KHR: return "the window's surface is lost";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "the window is in use by another program part";
    case VK_SUBOPTIMAL_KHR: return "the window's pictures do not fit it well";
    case VK_ERROR_OUT_OF_DATE_KHR: return "the window has changed";
    case VK_ERROR_OUT_OF_POOL_MEMORY: return "a pool is full";
    default: return "an unnamed error";
    }
}

} // namespace render::vulkan
