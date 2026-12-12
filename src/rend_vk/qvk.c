/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#define QVK_NO_ALIAS_DEFINES
#include "shared/shared.h"
#include "common/common.h"
#include "system/system.h"
#include "qvk.h"

#define QVK_DEF(fn) PFN_##fn q##fn;

PFN_vkGetInstanceProcAddr qvkGetInstanceProcAddr;

QVK_GLOBAL_FUNCS(QVK_DEF)
QVK_INSTANCE_FUNCS(QVK_DEF)
QVK_DEVICE_FUNCS(QVK_DEF)

#if defined(_WIN32)
PFN_vkCreateWin32SurfaceKHR qvkCreateWin32SurfaceKHR;
#endif
#if USE_X11
PFN_vkCreateXlibSurfaceKHR qvkCreateXlibSurfaceKHR;
#endif
#if USE_WAYLAND
PFN_vkCreateWaylandSurfaceKHR qvkCreateWaylandSurfaceKHR;
#endif

#undef QVK_DEF

static void *qvk_library;

static void QVK_ClearPointers(void)
{
#define QVK_ZERO(fn) q##fn = NULL;
    qvkGetInstanceProcAddr = NULL;
    QVK_GLOBAL_FUNCS(QVK_ZERO)
    QVK_INSTANCE_FUNCS(QVK_ZERO)
    QVK_DEVICE_FUNCS(QVK_ZERO)
#if defined(_WIN32)
    qvkCreateWin32SurfaceKHR = NULL;
#endif
#if USE_X11
    qvkCreateXlibSurfaceKHR = NULL;
#endif
#if USE_WAYLAND
    qvkCreateWaylandSurfaceKHR = NULL;
#endif
#undef QVK_ZERO
}

bool QVK_Init(void)
{
    if (qvk_library && qvkGetInstanceProcAddr)
        return true;

    QVK_Shutdown();

    static const char *const candidates[] = {
#if defined(_WIN32)
        "vulkan-1.dll",
#elif defined(__APPLE__)
        "@executable_path/../Frameworks/libvulkan.1.dylib",
        "@executable_path/../Frameworks/libMoltenVK.dylib",
        "libvulkan.1.dylib",
        "libvulkan.dylib",
        "libMoltenVK.dylib",
        "/opt/homebrew/lib/libvulkan.1.dylib",
        "/opt/homebrew/lib/libMoltenVK.dylib",
        "/usr/local/lib/libvulkan.1.dylib",
        "/usr/local/lib/libMoltenVK.dylib",
#else
        "libvulkan.so.1",
        "libvulkan.so",
#endif
    };

    void *entry = NULL;
    for (size_t i = 0; i < q_countof(candidates); ++i) {
        entry = Sys_LoadLibrary(candidates[i], "vkGetInstanceProcAddr", &qvk_library);
        if (entry && qvk_library)
            break;
        if (qvk_library) {
            Sys_FreeLibrary(qvk_library);
            qvk_library = NULL;
        }
    }

    if (!entry || !qvk_library) {
        Com_SetLastError(va("Vulkan: failed to load Vulkan loader (%s)", Com_GetLastError()));
        QVK_Shutdown();
        return false;
    }

    qvkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)entry;

#define QVK_LOAD_GLOBAL(fn)                                                     \
    do {                                                                        \
        q##fn = (PFN_##fn)qvkGetInstanceProcAddr(VK_NULL_HANDLE, #fn);          \
        if (!q##fn) {                                                           \
            Com_SetLastError("Vulkan: missing global entry point " #fn);        \
            QVK_Shutdown();                                                     \
            return false;                                                       \
        }                                                                       \
    } while (0);

    QVK_GLOBAL_FUNCS(QVK_LOAD_GLOBAL)
#undef QVK_LOAD_GLOBAL

    return true;
}

bool QVK_LoadInstanceFunctions(VkInstance instance)
{
    if (!qvkGetInstanceProcAddr || !instance) {
        Com_SetLastError("Vulkan: loader or instance unavailable");
        return false;
    }

#define QVK_LOAD_INSTANCE(fn)                                                   \
    do {                                                                        \
        q##fn = (PFN_##fn)qvkGetInstanceProcAddr(instance, #fn);                \
        if (!q##fn) {                                                           \
            Com_SetLastError("Vulkan: missing instance entry point " #fn);      \
            return false;                                                       \
        }                                                                       \
    } while (0);

    QVK_INSTANCE_FUNCS(QVK_LOAD_INSTANCE)
#undef QVK_LOAD_INSTANCE

#if defined(_WIN32)
    qvkCreateWin32SurfaceKHR =
        (PFN_vkCreateWin32SurfaceKHR)qvkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR");
#endif
#if USE_X11
    qvkCreateXlibSurfaceKHR =
        (PFN_vkCreateXlibSurfaceKHR)qvkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR");
#endif
#if USE_WAYLAND
    qvkCreateWaylandSurfaceKHR =
        (PFN_vkCreateWaylandSurfaceKHR)qvkGetInstanceProcAddr(instance, "vkCreateWaylandSurfaceKHR");
#endif

    return true;
}

bool QVK_LoadDeviceFunctions(VkInstance instance, VkDevice device)
{
    if (!qvkGetDeviceProcAddr || !device) {
        Com_SetLastError("Vulkan: device proc loader unavailable");
        return false;
    }

#define QVK_LOAD_DEVICE(fn)                                                     \
    do {                                                                        \
        q##fn = (PFN_##fn)qvkGetDeviceProcAddr(device, #fn);                    \
        if (!q##fn && qvkGetInstanceProcAddr && instance)                       \
            q##fn = (PFN_##fn)qvkGetInstanceProcAddr(instance, #fn);            \
        if (!q##fn) {                                                           \
            Com_SetLastError("Vulkan: missing device entry point " #fn);        \
            return false;                                                       \
        }                                                                       \
    } while (0);

    QVK_DEVICE_FUNCS(QVK_LOAD_DEVICE)
#undef QVK_LOAD_DEVICE

    return true;
}

void QVK_Shutdown(void)
{
    QVK_ClearPointers();
    if (qvk_library) {
        Sys_FreeLibrary(qvk_library);
        qvk_library = NULL;
    }
}

bool QVK_IsLoaded(void)
{
    return qvk_library != NULL && qvkGetInstanceProcAddr != NULL;
}
