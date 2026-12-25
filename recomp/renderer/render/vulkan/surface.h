// Where the renderer meets the system: the Vulkan library and the window's surface. One file a system implements it.
#pragma once
#include "core/native_window.h"
#include "render/vulkan/functions.h"

namespace render::vulkan {

PFN_vkGetInstanceProcAddr open_vulkan_library();        // null: no Vulkan on this machine
const char *surface_extension();
VkResult create_surface(PFN_vkGetInstanceProcAddr get, VkInstance instance, const core::NativeWindow &window, VkSurfaceKHR &surface);

} // namespace render::vulkan
