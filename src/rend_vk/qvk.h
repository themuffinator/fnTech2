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

#pragma once

#include <stdbool.h>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#if defined(_WIN32)
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if USE_X11
#ifndef VK_USE_PLATFORM_XLIB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#endif
#include <X11/Xlib.h>
#endif

#if USE_WAYLAND
#ifndef VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_WAYLAND_KHR
#endif
#include <wayland-client.h>
#endif

#include <vulkan/vulkan.h>

#define QVK_GLOBAL_FUNCS(X) \
    X(vkCreateInstance) \
    X(vkEnumerateInstanceExtensionProperties)

#define QVK_INSTANCE_FUNCS(X) \
    X(vkDestroyInstance) \
    X(vkEnumeratePhysicalDevices) \
    X(vkEnumerateDeviceExtensionProperties) \
    X(vkGetPhysicalDeviceFeatures) \
    X(vkGetPhysicalDeviceFormatProperties) \
    X(vkGetPhysicalDeviceImageFormatProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkDestroySurfaceKHR) \
    X(vkCreateDevice) \
    X(vkGetDeviceProcAddr)

#define QVK_DEVICE_FUNCS(X) \
    X(vkAcquireNextImageKHR) \
    X(vkAllocateCommandBuffers) \
    X(vkAllocateDescriptorSets) \
    X(vkAllocateMemory) \
    X(vkBeginCommandBuffer) \
    X(vkBindBufferMemory) \
    X(vkBindImageMemory) \
    X(vkCmdBeginQuery) \
    X(vkCmdBeginRenderPass) \
    X(vkCmdBindDescriptorSets) \
    X(vkCmdBindIndexBuffer) \
    X(vkCmdBindPipeline) \
    X(vkCmdBindVertexBuffers) \
    X(vkCmdBlitImage) \
    X(vkCmdClearAttachments) \
    X(vkCmdClearColorImage) \
    X(vkCmdCopyBuffer) \
    X(vkCmdUpdateBuffer) \
    X(vkCmdCopyBufferToImage) \
    X(vkCmdCopyImage) \
    X(vkCmdCopyImageToBuffer) \
    X(vkCmdDispatch) \
    X(vkCmdDraw) \
    X(vkCmdDrawIndexed) \
    X(vkCmdDrawIndexedIndirect) \
    X(vkCmdEndQuery) \
    X(vkCmdEndRenderPass) \
    X(vkCmdExecuteCommands) \
    X(vkCmdFillBuffer) \
    X(vkCmdPipelineBarrier) \
    X(vkCmdPushConstants) \
    X(vkCmdResetQueryPool) \
    X(vkCmdSetDepthBias) \
    X(vkCmdSetLineWidth) \
    X(vkCmdSetScissor) \
    X(vkCmdSetViewport) \
    X(vkCmdWriteTimestamp) \
    X(vkCreateBuffer) \
    X(vkCreateCommandPool) \
    X(vkCreateComputePipelines) \
    X(vkCreateDescriptorPool) \
    X(vkCreateDescriptorSetLayout) \
    X(vkCreateFence) \
    X(vkCreateFramebuffer) \
    X(vkCreateGraphicsPipelines) \
    X(vkCreateImage) \
    X(vkCreateImageView) \
    X(vkCreatePipelineCache) \
    X(vkCreatePipelineLayout) \
    X(vkCreateQueryPool) \
    X(vkCreateRenderPass) \
    X(vkCreateSampler) \
    X(vkCreateSemaphore) \
    X(vkCreateShaderModule) \
    X(vkCreateSwapchainKHR) \
    X(vkDestroyBuffer) \
    X(vkDestroyCommandPool) \
    X(vkDestroyDescriptorPool) \
    X(vkDestroyDescriptorSetLayout) \
    X(vkDestroyDevice) \
    X(vkDestroyFence) \
    X(vkDestroyFramebuffer) \
    X(vkDestroyImage) \
    X(vkDestroyImageView) \
    X(vkDestroyPipeline) \
    X(vkDestroyPipelineCache) \
    X(vkDestroyPipelineLayout) \
    X(vkDestroyQueryPool) \
    X(vkDestroyRenderPass) \
    X(vkDestroySampler) \
    X(vkDestroySemaphore) \
    X(vkDestroyShaderModule) \
    X(vkDestroySwapchainKHR) \
    X(vkDeviceWaitIdle) \
    X(vkEndCommandBuffer) \
    X(vkFreeCommandBuffers) \
    X(vkFreeDescriptorSets) \
    X(vkFreeMemory) \
    X(vkGetBufferMemoryRequirements) \
    X(vkGetDeviceQueue) \
    X(vkGetFenceStatus) \
    X(vkGetImageMemoryRequirements) \
    X(vkGetPipelineCacheData) \
    X(vkGetQueryPoolResults) \
    X(vkGetSwapchainImagesKHR) \
    X(vkMapMemory) \
    X(vkMergePipelineCaches) \
    X(vkQueuePresentKHR) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkResetCommandBuffer) \
    X(vkResetCommandPool) \
    X(vkResetFences) \
    X(vkUnmapMemory) \
    X(vkUpdateDescriptorSets) \
    X(vkWaitForFences)

#define QVK_DECL(fn) extern PFN_##fn q##fn;

extern PFN_vkGetInstanceProcAddr qvkGetInstanceProcAddr;

QVK_GLOBAL_FUNCS(QVK_DECL)
QVK_INSTANCE_FUNCS(QVK_DECL)
QVK_DEVICE_FUNCS(QVK_DECL)

#if defined(_WIN32)
extern PFN_vkCreateWin32SurfaceKHR qvkCreateWin32SurfaceKHR;
#endif
#if USE_X11
extern PFN_vkCreateXlibSurfaceKHR qvkCreateXlibSurfaceKHR;
#endif
#if USE_WAYLAND
extern PFN_vkCreateWaylandSurfaceKHR qvkCreateWaylandSurfaceKHR;
#endif

#undef QVK_DECL

/* Lifecycle */
bool QVK_Init(void);
bool QVK_LoadInstanceFunctions(VkInstance instance);
bool QVK_LoadDeviceFunctions(VkInstance instance, VkDevice device);
void QVK_Shutdown(void);
bool QVK_IsLoaded(void);

/* Transparent aliases so ported Vulkan renderer code calls standard vk* names. */
#ifndef QVK_NO_ALIAS_DEFINES
#define vkGetInstanceProcAddr                     qvkGetInstanceProcAddr
#define vkCreateInstance                          qvkCreateInstance
#define vkEnumerateInstanceExtensionProperties    qvkEnumerateInstanceExtensionProperties
#define vkDestroyInstance                         qvkDestroyInstance
#define vkEnumeratePhysicalDevices                qvkEnumeratePhysicalDevices
#define vkEnumerateDeviceExtensionProperties      qvkEnumerateDeviceExtensionProperties
#define vkGetPhysicalDeviceFeatures               qvkGetPhysicalDeviceFeatures
#define vkGetPhysicalDeviceFormatProperties       qvkGetPhysicalDeviceFormatProperties
#define vkGetPhysicalDeviceImageFormatProperties  qvkGetPhysicalDeviceImageFormatProperties
#define vkGetPhysicalDeviceMemoryProperties       qvkGetPhysicalDeviceMemoryProperties
#define vkGetPhysicalDeviceProperties             qvkGetPhysicalDeviceProperties
#define vkGetPhysicalDeviceQueueFamilyProperties  qvkGetPhysicalDeviceQueueFamilyProperties
#define vkGetPhysicalDeviceSurfaceCapabilitiesKHR qvkGetPhysicalDeviceSurfaceCapabilitiesKHR
#define vkGetPhysicalDeviceSurfaceFormatsKHR      qvkGetPhysicalDeviceSurfaceFormatsKHR
#define vkGetPhysicalDeviceSurfacePresentModesKHR qvkGetPhysicalDeviceSurfacePresentModesKHR
#define vkGetPhysicalDeviceSurfaceSupportKHR      qvkGetPhysicalDeviceSurfaceSupportKHR
#define vkDestroySurfaceKHR                       qvkDestroySurfaceKHR
#define vkCreateDevice                            qvkCreateDevice
#define vkGetDeviceProcAddr                       qvkGetDeviceProcAddr
#if defined(_WIN32)
#define vkCreateWin32SurfaceKHR                   qvkCreateWin32SurfaceKHR
#endif
#if USE_X11
#define vkCreateXlibSurfaceKHR                    qvkCreateXlibSurfaceKHR
#endif
#if USE_WAYLAND
#define vkCreateWaylandSurfaceKHR                 qvkCreateWaylandSurfaceKHR
#endif
#define vkAcquireNextImageKHR                     qvkAcquireNextImageKHR
#define vkAllocateCommandBuffers                  qvkAllocateCommandBuffers
#define vkAllocateDescriptorSets                  qvkAllocateDescriptorSets
#define vkAllocateMemory                          qvkAllocateMemory
#define vkBeginCommandBuffer                      qvkBeginCommandBuffer
#define vkBindBufferMemory                        qvkBindBufferMemory
#define vkBindImageMemory                         qvkBindImageMemory
#define vkCmdBeginQuery                           qvkCmdBeginQuery
#define vkCmdBeginRenderPass                      qvkCmdBeginRenderPass
#define vkCmdBindDescriptorSets                   qvkCmdBindDescriptorSets
#define vkCmdBindIndexBuffer                      qvkCmdBindIndexBuffer
#define vkCmdBindPipeline                         qvkCmdBindPipeline
#define vkCmdBindVertexBuffers                    qvkCmdBindVertexBuffers
#define vkCmdBlitImage                            qvkCmdBlitImage
#define vkCmdClearAttachments                     qvkCmdClearAttachments
#define vkCmdClearColorImage                      qvkCmdClearColorImage
#define vkCmdCopyBuffer                           qvkCmdCopyBuffer
#define vkCmdUpdateBuffer                         qvkCmdUpdateBuffer
#define vkCmdCopyBufferToImage                    qvkCmdCopyBufferToImage
#define vkCmdCopyImage                            qvkCmdCopyImage
#define vkCmdCopyImageToBuffer                    qvkCmdCopyImageToBuffer
#define vkCmdDispatch                             qvkCmdDispatch
#define vkCmdDraw                                 qvkCmdDraw
#define vkCmdDrawIndexed                          qvkCmdDrawIndexed
#define vkCmdDrawIndexedIndirect                  qvkCmdDrawIndexedIndirect
#define vkCmdEndQuery                             qvkCmdEndQuery
#define vkCmdEndRenderPass                        qvkCmdEndRenderPass
#define vkCmdExecuteCommands                      qvkCmdExecuteCommands
#define vkCmdFillBuffer                           qvkCmdFillBuffer
#define vkCmdPipelineBarrier                      qvkCmdPipelineBarrier
#define vkCmdPushConstants                        qvkCmdPushConstants
#define vkCmdResetQueryPool                       qvkCmdResetQueryPool
#define vkCmdSetDepthBias                         qvkCmdSetDepthBias
#define vkCmdSetLineWidth                         qvkCmdSetLineWidth
#define vkCmdSetScissor                           qvkCmdSetScissor
#define vkCmdSetViewport                          qvkCmdSetViewport
#define vkCmdWriteTimestamp                       qvkCmdWriteTimestamp
#define vkCreateBuffer                            qvkCreateBuffer
#define vkCreateCommandPool                       qvkCreateCommandPool
#define vkCreateComputePipelines                  qvkCreateComputePipelines
#define vkCreateDescriptorPool                    qvkCreateDescriptorPool
#define vkCreateDescriptorSetLayout               qvkCreateDescriptorSetLayout
#define vkCreateFence                             qvkCreateFence
#define vkCreateFramebuffer                       qvkCreateFramebuffer
#define vkCreateGraphicsPipelines                 qvkCreateGraphicsPipelines
#define vkCreateImage                             qvkCreateImage
#define vkCreateImageView                         qvkCreateImageView
#define vkCreatePipelineCache                     qvkCreatePipelineCache
#define vkCreatePipelineLayout                    qvkCreatePipelineLayout
#define vkCreateQueryPool                         qvkCreateQueryPool
#define vkCreateRenderPass                        qvkCreateRenderPass
#define vkCreateSampler                           qvkCreateSampler
#define vkCreateSemaphore                         qvkCreateSemaphore
#define vkCreateShaderModule                      qvkCreateShaderModule
#define vkCreateSwapchainKHR                      qvkCreateSwapchainKHR
#define vkDestroyBuffer                           qvkDestroyBuffer
#define vkDestroyCommandPool                      qvkDestroyCommandPool
#define vkDestroyDescriptorPool                   qvkDestroyDescriptorPool
#define vkDestroyDescriptorSetLayout              qvkDestroyDescriptorSetLayout
#define vkDestroyDevice                           qvkDestroyDevice
#define vkDestroyFence                            qvkDestroyFence
#define vkDestroyFramebuffer                      qvkDestroyFramebuffer
#define vkDestroyImage                            qvkDestroyImage
#define vkDestroyImageView                        qvkDestroyImageView
#define vkDestroyPipeline                         qvkDestroyPipeline
#define vkDestroyPipelineCache                    qvkDestroyPipelineCache
#define vkDestroyPipelineLayout                   qvkDestroyPipelineLayout
#define vkDestroyQueryPool                        qvkDestroyQueryPool
#define vkDestroyRenderPass                       qvkDestroyRenderPass
#define vkDestroySampler                          qvkDestroySampler
#define vkDestroySemaphore                        qvkDestroySemaphore
#define vkDestroyShaderModule                     qvkDestroyShaderModule
#define vkDestroySwapchainKHR                     qvkDestroySwapchainKHR
#define vkDeviceWaitIdle                          qvkDeviceWaitIdle
#define vkEndCommandBuffer                        qvkEndCommandBuffer
#define vkFreeCommandBuffers                      qvkFreeCommandBuffers
#define vkFreeDescriptorSets                      qvkFreeDescriptorSets
#define vkFreeMemory                              qvkFreeMemory
#define vkGetBufferMemoryRequirements             qvkGetBufferMemoryRequirements
#define vkGetDeviceQueue                          qvkGetDeviceQueue
#define vkGetFenceStatus                          qvkGetFenceStatus
#define vkGetImageMemoryRequirements              qvkGetImageMemoryRequirements
#define vkGetPipelineCacheData                    qvkGetPipelineCacheData
#define vkGetQueryPoolResults                     qvkGetQueryPoolResults
#define vkGetSwapchainImagesKHR                   qvkGetSwapchainImagesKHR
#define vkMapMemory                               qvkMapMemory
#define vkMergePipelineCaches                     qvkMergePipelineCaches
#define vkQueuePresentKHR                         qvkQueuePresentKHR
#define vkQueueSubmit                             qvkQueueSubmit
#define vkQueueWaitIdle                           qvkQueueWaitIdle
#define vkResetCommandBuffer                      qvkResetCommandBuffer
#define vkResetCommandPool                        qvkResetCommandPool
#define vkResetFences                             qvkResetFences
#define vkUnmapMemory                             qvkUnmapMemory
#define vkUpdateDescriptorSets                    qvkUpdateDescriptorSets
#define vkWaitForFences                           qvkWaitForFences
#endif
