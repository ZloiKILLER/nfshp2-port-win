#include <dlfcn.h>

#define VK_USE_PLATFORM_ANDROID_KHR
#include "render/vulkan/surface.h"

namespace render::vulkan {

PFN_vkGetInstanceProcAddr open_vulkan_library()
{
    static void *const library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    return library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr")) : nullptr;
}

const char *surface_extension() { return VK_KHR_ANDROID_SURFACE_EXTENSION_NAME; }

VkResult create_surface(PFN_vkGetInstanceProcAddr get, VkInstance instance, const core::NativeWindow &window, VkSurfaceKHR &surface)
{
    const auto create = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(get(instance, "vkCreateAndroidSurfaceKHR"));
    if (!create || window.system != core::WindowSystem::android) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkAndroidSurfaceCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    info.window = static_cast<ANativeWindow *>(window.window);
    return create(instance, &info, nullptr, &surface);
}

} // namespace render::vulkan
