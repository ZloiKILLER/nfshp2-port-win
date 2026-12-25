#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "render/vulkan/surface.h"

#include <vulkan/vulkan_win32.h>

namespace render::vulkan {

PFN_vkGetInstanceProcAddr open_vulkan_library()
{
    static const HMODULE library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return library ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr")) : nullptr;
}

const char *surface_extension() { return VK_KHR_WIN32_SURFACE_EXTENSION_NAME; }

VkResult create_surface(PFN_vkGetInstanceProcAddr get, VkInstance instance, const core::NativeWindow &window, VkSurfaceKHR &surface)
{
    const auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(get(instance, "vkCreateWin32SurfaceKHR"));
    if (!create || window.system != core::WindowSystem::windows) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkWin32SurfaceCreateInfoKHR info{.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = static_cast<HINSTANCE>(window.instance);
    info.hwnd = static_cast<HWND>(window.window);
    return create(instance, &info, nullptr, &surface);
}

} // namespace render::vulkan
