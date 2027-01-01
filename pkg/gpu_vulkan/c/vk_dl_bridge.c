// Self-contained LP64/LLP64 Vulkan 1.1+ dlopen/LoadLibrary & indirect proc-addr trampoline.
// Compiles cleanly on macOS, Linux, Android, and Windows (x86_64/arm64) without Vulkan SDK headers.
#ifndef __wasm__
#include "vk_dl_bridge.h"
#include "vk_spv_embed.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#endif
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) && !defined(_WIN64)
#define ZR_VK_CALL __stdcall
#else
#define ZR_VK_CALL
#endif

#ifndef _WIN32
#ifndef RTLD_NODELETE
#define RTLD_NODELETE 0
#endif
#ifndef RTLD_NOLOAD
#define RTLD_NOLOAD 0
#endif
#endif

typedef uint32_t VkBool32;
typedef uint32_t VkFlags;
typedef uint64_t VkDeviceSize;
typedef int32_t VkResult;
typedef int32_t VkStructureType;
typedef int32_t VkFormat;
typedef int32_t VkColorSpaceKHR;
typedef int32_t VkImageLayout;
typedef int32_t VkDescriptorType;
typedef int32_t VkPresentModeKHR;

typedef struct VkInstance_T *VkInstance;
typedef struct VkPhysicalDevice_T *VkPhysicalDevice;
typedef struct VkDevice_T *VkDevice;
typedef struct VkQueue_T *VkQueue;
typedef struct VkCommandBuffer_T *VkCommandBuffer;
typedef uint64_t VkNonDispatchable;

#define VK_FALSE 0u
#define VK_TRUE 1u
#define VK_WHOLE_SIZE (~(uint64_t)0)
#define VK_QUEUE_FAMILY_IGNORED (~(uint32_t)0)
#define VK_SUCCESS 0
#define VK_INCOMPLETE 5
#define VK_ERROR_OUT_OF_HOST_MEMORY (-1)
#define VK_ERROR_INCOMPATIBLE_DRIVER (-9)
#define VK_ERROR_LAYER_NOT_PRESENT (-6)
#define VK_ERROR_EXTENSION_NOT_PRESENT (-7)

#define VK_STYPE_APPLICATION_INFO 0
#define VK_STYPE_INSTANCE_CREATE_INFO 1
#define VK_STYPE_DEVICE_QUEUE_CREATE_INFO 2
#define VK_STYPE_DEVICE_CREATE_INFO 3
#define VK_STYPE_SUBMIT_INFO 4
#define VK_STYPE_MEMORY_ALLOCATE_INFO 5
#define VK_STYPE_MAPPED_MEMORY_RANGE 6
#define VK_STYPE_FENCE_CREATE_INFO 8
#define VK_STYPE_SEMAPHORE_CREATE_INFO 9
#define VK_STYPE_QUERY_POOL_CREATE_INFO 11
#define VK_STYPE_BUFFER_CREATE_INFO 12
#define VK_STYPE_IMAGE_CREATE_INFO 14
#define VK_STYPE_IMAGE_VIEW_CREATE_INFO 15
#define VK_STYPE_SHADER_MODULE_CREATE_INFO 16
#define VK_STYPE_PIPELINE_CACHE_CREATE_INFO 17
#define VK_STYPE_PIPELINE_SHADER_STAGE_CREATE_INFO 18
#define VK_STYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO 19
#define VK_STYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO 20
#define VK_STYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO 22
#define VK_STYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO 23
#define VK_STYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO 24
#define VK_STYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO 26
#define VK_STYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO 27
#define VK_STYPE_GRAPHICS_PIPELINE_CREATE_INFO 28
#define VK_STYPE_COMPUTE_PIPELINE_CREATE_INFO 29
#define VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO 30
#define VK_STYPE_SAMPLER_CREATE_INFO 31
#define VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO 32
#define VK_STYPE_DESCRIPTOR_POOL_CREATE_INFO 33
#define VK_STYPE_DESCRIPTOR_SET_ALLOCATE_INFO 34
#define VK_STYPE_WRITE_DESCRIPTOR_SET 35
#define VK_STYPE_FRAMEBUFFER_CREATE_INFO 37
#define VK_STYPE_RENDER_PASS_CREATE_INFO 38
#define VK_STYPE_COMMAND_POOL_CREATE_INFO 39
#define VK_STYPE_COMMAND_BUFFER_ALLOCATE_INFO 40
#define VK_STYPE_COMMAND_BUFFER_BEGIN_INFO 42
#define VK_STYPE_RENDER_PASS_BEGIN_INFO 43
#define VK_STYPE_BUFFER_MEMORY_BARRIER 44
#define VK_STYPE_IMAGE_MEMORY_BARRIER 45
#define VK_STYPE_SWAPCHAIN_CREATE_INFO_KHR 1000001000
#define VK_STYPE_PRESENT_INFO_KHR 1000001001
#define VK_STYPE_WAYLAND_SURFACE_CREATE_INFO_KHR 1000006000
#define VK_STYPE_ANDROID_SURFACE_CREATE_INFO_KHR 1000008000
#define VK_STYPE_WIN32_SURFACE_CREATE_INFO_KHR 1000009000
#define VK_STYPE_PHYSICAL_DEVICE_FEATURES_2 1000059000
#define VK_STYPE_PHYSICAL_DEVICE_PROPERTIES_2 1000059001
#define VK_STYPE_MEMORY_DEDICATED_REQUIREMENTS 1000127000
#define VK_STYPE_MEMORY_DEDICATED_ALLOCATE_INFO 1000127001
#define VK_STYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT 1000128004
#define VK_STYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2 1000146001
#define VK_STYPE_MEMORY_REQUIREMENTS_2 1000146003
#define VK_STYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES 1000196000
#define VK_STYPE_VALIDATION_FEATURES_EXT 1000247000
#define VK_STYPE_HEADLESS_SURFACE_CREATE_INFO_EXT 1000256000
#define VK_STYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES 1000297000

#define ZR_CAP_SURFACE  (1u << 0)
#define ZR_CAP_WAYLAND  (1u << 1)
#define ZR_CAP_HEADLESS (1u << 2)
#define ZR_CAP_ANDROID  (1u << 3)
#define ZR_CAP_VALIDATION (1u << 4)
#define ZR_CAP_WIN32    (1u << 5)

#define VK_VERSION_1_0 ((1u << 22))
#define VK_VERSION_1_1 ((1u << 22) | (1u << 12))
#define VK_VERSION_1_2 ((1u << 22) | (2u << 12))
#define VK_VERSION_1_3 ((1u << 22) | (3u << 12))

typedef struct { VkStructureType sType; const void *pNext; const char *pApplicationName; uint32_t applicationVersion; const char *pEngineName; uint32_t engineVersion; uint32_t apiVersion; } ZrVkApplicationInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; const ZrVkApplicationInfo *pApplicationInfo; uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames; uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames; } ZrVkInstanceCreateInfo;
typedef struct { char layerName[256]; uint32_t specVersion; uint32_t implementationVersion; char description[256]; } ZrVkLayerProperties;
typedef struct { char extensionName[256]; uint32_t specVersion; } ZrVkExtensionProperties;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; const char *pMessageIdName; int32_t messageIdNumber; const char *pMessage; uint32_t queueLabelCount; const void *pQueueLabels; uint32_t cmdBufLabelCount; const void *pCmdBufLabels; uint32_t objectCount; const void *pObjects; } ZrVkDebugUtilsCallbackData;
typedef VkBool32 (ZR_VK_CALL *ZrPFN_DebugCallback)(uint32_t, VkFlags, const ZrVkDebugUtilsCallbackData *, void *);
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkFlags messageSeverity; VkFlags messageType; ZrPFN_DebugCallback pfnUserCallback; void *pUserData; } ZrVkDebugUtilsMessengerCreateInfoEXT;
typedef struct { VkStructureType sType; const void *pNext; uint32_t enabledValidationFeatureCount; const int32_t *pEnabledValidationFeatures; uint32_t disabledValidationFeatureCount; const int32_t *pDisabledValidationFeatures; } ZrVkValidationFeaturesEXT;

typedef struct { _Alignas(8) uint32_t raw[126]; } ZrVkPhysicalDeviceLimits;
typedef struct { uint32_t apiVersion; uint32_t driverVersion; uint32_t vendorID; uint32_t deviceID; int32_t deviceType; char deviceName[256]; uint8_t pipelineCacheUUID[16]; ZrVkPhysicalDeviceLimits limits; uint32_t sparseProperties[5]; } ZrVkPhysicalDeviceProperties;
typedef struct { VkStructureType sType; void *pNext; ZrVkPhysicalDeviceProperties properties; } ZrVkPhysicalDeviceProperties2;
typedef struct { VkStructureType sType; void *pNext; int32_t driverID; char driverName[256]; char driverInfo[256]; uint8_t conformanceVersion[4]; } ZrVkPhysicalDeviceDriverProperties;
typedef struct { VkBool32 words[55]; } ZrVkPhysicalDeviceFeatures;
typedef struct { VkStructureType sType; void *pNext; ZrVkPhysicalDeviceFeatures features; } ZrVkPhysicalDeviceFeatures2;
typedef struct { VkStructureType sType; void *pNext; VkBool32 pipelineCreationCacheControl; } ZrVkCacheControlFeatures;
typedef struct { VkFlags propertyFlags; uint32_t heapIndex; } ZrVkMemoryType;
typedef struct { VkDeviceSize size; VkFlags flags; } ZrVkMemoryHeap;
typedef struct { uint32_t memoryTypeCount; ZrVkMemoryType memoryTypes[32]; uint32_t memoryHeapCount; ZrVkMemoryHeap memoryHeaps[16]; } ZrVkPhysicalDeviceMemoryProperties;
typedef struct { VkFlags queueFlags; uint32_t queueCount; uint32_t timestampValidBits; uint32_t minImageTransferGranularity[3]; } ZrVkQueueFamilyProperties;
typedef struct { VkFlags linearTilingFeatures; VkFlags optimalTilingFeatures; VkFlags bufferFeatures; } ZrVkFormatProperties;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t queueFamilyIndex; uint32_t queueCount; const float *pQueuePriorities; } ZrVkDeviceQueueCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t queueCreateInfoCount; const ZrVkDeviceQueueCreateInfo *pQueueCreateInfos; uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames; uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames; const ZrVkPhysicalDeviceFeatures *pEnabledFeatures; } ZrVkDeviceCreateInfo;

typedef struct { VkDeviceSize size; VkDeviceSize alignment; uint32_t memoryTypeBits; } ZrVkMemoryRequirements;
typedef struct { VkStructureType sType; void *pNext; ZrVkMemoryRequirements memoryRequirements; } ZrVkMemoryRequirements2;
typedef struct { VkStructureType sType; void *pNext; VkBool32 prefersDedicatedAllocation; VkBool32 requiresDedicatedAllocation; } ZrVkMemoryDedicatedRequirements;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable image; VkNonDispatchable buffer; } ZrVkMemoryDedicatedAllocateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkDeviceSize allocationSize; uint32_t memoryTypeIndex; } ZrVkMemoryAllocateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable memory; VkDeviceSize offset; VkDeviceSize size; } ZrVkMappedMemoryRange;

typedef struct { uint32_t width; uint32_t height; uint32_t depth; } ZrVkExtent3D;
typedef struct { uint32_t width; uint32_t height; } ZrVkExtent2D;
typedef struct { int32_t x; int32_t y; } ZrVkOffset2D;
typedef struct { int32_t x; int32_t y; int32_t z; } ZrVkOffset3D;
typedef struct { ZrVkOffset2D offset; ZrVkExtent2D extent; } ZrVkRect2D;
typedef struct { float x; float y; float width; float height; float minDepth; float maxDepth; } ZrVkViewport;
typedef struct { VkFlags aspectMask; uint32_t baseMipLevel; uint32_t levelCount; uint32_t baseArrayLayer; uint32_t layerCount; } ZrVkImageSubresourceRange;
typedef struct { VkFlags aspectMask; uint32_t mipLevel; uint32_t baseArrayLayer; uint32_t layerCount; } ZrVkImageSubresourceLayers;
typedef struct { int32_t r, g, b, a; } ZrVkComponentMapping;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; int32_t imageType; VkFormat format; ZrVkExtent3D extent; uint32_t mipLevels; uint32_t arrayLayers; int32_t samples; int32_t tiling; VkFlags usage; int32_t sharingMode; uint32_t queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices; VkImageLayout initialLayout; } ZrVkImageCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable image; } ZrVkImageMemoryRequirementsInfo2;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkNonDispatchable image; int32_t viewType; VkFormat format; ZrVkComponentMapping components; ZrVkImageSubresourceRange subresourceRange; } ZrVkImageViewCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkDeviceSize size; VkFlags usage; int32_t sharingMode; uint32_t queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices; } ZrVkBufferCreateInfo;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; int32_t magFilter; int32_t minFilter; int32_t mipmapMode; int32_t addressModeU; int32_t addressModeV; int32_t addressModeW; float mipLodBias; VkBool32 anisotropyEnable; float maxAnisotropy; VkBool32 compareEnable; int32_t compareOp; float minLod; float maxLod; int32_t borderColor; VkBool32 unnormalizedCoordinates; } ZrVkSamplerCreateInfo;
typedef struct { uint32_t binding; VkDescriptorType descriptorType; uint32_t descriptorCount; VkFlags stageFlags; const VkNonDispatchable *pImmutableSamplers; } ZrVkDescriptorSetLayoutBinding;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t bindingCount; const ZrVkDescriptorSetLayoutBinding *pBindings; } ZrVkDescriptorSetLayoutCreateInfo;
typedef struct { VkFlags stageFlags; uint32_t offset; uint32_t size; } ZrVkPushConstantRange;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t setLayoutCount; const VkNonDispatchable *pSetLayouts; uint32_t pushConstantRangeCount; const ZrVkPushConstantRange *pPushConstantRanges; } ZrVkPipelineLayoutCreateInfo;

typedef struct { VkDescriptorType type; uint32_t descriptorCount; } ZrVkDescriptorPoolSize;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t maxSets; uint32_t poolSizeCount; const ZrVkDescriptorPoolSize *pPoolSizes; } ZrVkDescriptorPoolCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable descriptorPool; uint32_t descriptorSetCount; const VkNonDispatchable *pSetLayouts; } ZrVkDescriptorSetAllocateInfo;
typedef struct { VkNonDispatchable sampler; VkNonDispatchable imageView; VkImageLayout imageLayout; } ZrVkDescriptorImageInfo;
typedef struct { VkNonDispatchable buffer; VkDeviceSize offset; VkDeviceSize range; } ZrVkDescriptorBufferInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable dstSet; uint32_t dstBinding; uint32_t dstArrayElement; uint32_t descriptorCount; VkDescriptorType descriptorType; const ZrVkDescriptorImageInfo *pImageInfo; const ZrVkDescriptorBufferInfo *pBufferInfo; const VkNonDispatchable *pTexelBufferView; } ZrVkWriteDescriptorSet;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; size_t codeSize; const uint32_t *pCode; } ZrVkShaderModuleCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; size_t initialDataSize; const void *pInitialData; } ZrVkPipelineCacheCreateInfo;
typedef struct { uint32_t constantID; uint32_t offset; size_t size; } ZrVkSpecializationMapEntry;
typedef struct { uint32_t mapEntryCount; const ZrVkSpecializationMapEntry *pMapEntries; size_t dataSize; const void *pData; } ZrVkSpecializationInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkFlags stage; VkNonDispatchable module; const char *pName; const ZrVkSpecializationInfo *pSpecializationInfo; } ZrVkPipelineShaderStageCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t vertexBindingDescriptionCount; const void *pVertexBindingDescriptions; uint32_t vertexAttributeDescriptionCount; const void *pVertexAttributeDescriptions; } ZrVkPipelineVertexInputStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; int32_t topology; VkBool32 primitiveRestartEnable; } ZrVkPipelineInputAssemblyStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t viewportCount; const ZrVkViewport *pViewports; uint32_t scissorCount; const ZrVkRect2D *pScissors; } ZrVkPipelineViewportStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkBool32 depthClampEnable; VkBool32 rasterizerDiscardEnable; int32_t polygonMode; VkFlags cullMode; int32_t frontFace; VkBool32 depthBiasEnable; float depthBiasConstantFactor; float depthBiasClamp; float depthBiasSlopeFactor; float lineWidth; } ZrVkPipelineRasterizationStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; int32_t rasterizationSamples; VkBool32 sampleShadingEnable; float minSampleShading; const uint32_t *pSampleMask; VkBool32 alphaToCoverageEnable; VkBool32 alphaToOneEnable; } ZrVkPipelineMultisampleStateCreateInfo;
typedef struct { VkBool32 blendEnable; int32_t srcColorBlendFactor; int32_t dstColorBlendFactor; int32_t colorBlendOp; int32_t srcAlphaBlendFactor; int32_t dstAlphaBlendFactor; int32_t alphaBlendOp; VkFlags colorWriteMask; } ZrVkPipelineColorBlendAttachmentState;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkBool32 logicOpEnable; int32_t logicOp; uint32_t attachmentCount; const ZrVkPipelineColorBlendAttachmentState *pAttachments; float blendConstants[4]; } ZrVkPipelineColorBlendStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t dynamicStateCount; const int32_t *pDynamicStates; } ZrVkPipelineDynamicStateCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t stageCount; const ZrVkPipelineShaderStageCreateInfo *pStages; const ZrVkPipelineVertexInputStateCreateInfo *pVertexInputState; const ZrVkPipelineInputAssemblyStateCreateInfo *pInputAssemblyState; const void *pTessellationState; const ZrVkPipelineViewportStateCreateInfo *pViewportState; const ZrVkPipelineRasterizationStateCreateInfo *pRasterizationState; const ZrVkPipelineMultisampleStateCreateInfo *pMultisampleState; const void *pDepthStencilState; const ZrVkPipelineColorBlendStateCreateInfo *pColorBlendState; const ZrVkPipelineDynamicStateCreateInfo *pDynamicState; VkNonDispatchable layout; VkNonDispatchable renderPass; uint32_t subpass; VkNonDispatchable basePipelineHandle; int32_t basePipelineIndex; } ZrVkGraphicsPipelineCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; ZrVkPipelineShaderStageCreateInfo stage; VkNonDispatchable layout; VkNonDispatchable basePipelineHandle; int32_t basePipelineIndex; } ZrVkComputePipelineCreateInfo;

typedef struct { VkFlags flags; VkFormat format; int32_t samples; int32_t loadOp; int32_t storeOp; int32_t stencilLoadOp; int32_t stencilStoreOp; VkImageLayout initialLayout; VkImageLayout finalLayout; } ZrVkAttachmentDescription;
typedef struct { uint32_t attachment; VkImageLayout layout; } ZrVkAttachmentReference;
typedef struct { VkFlags flags; int32_t pipelineBindPoint; uint32_t inputAttachmentCount; const ZrVkAttachmentReference *pInputAttachments; uint32_t colorAttachmentCount; const ZrVkAttachmentReference *pColorAttachments; const ZrVkAttachmentReference *pResolveAttachments; const ZrVkAttachmentReference *pDepthStencilAttachment; uint32_t preserveAttachmentCount; const uint32_t *pPreserveAttachments; } ZrVkSubpassDescription;
typedef struct { uint32_t srcSubpass; uint32_t dstSubpass; VkFlags srcStageMask; VkFlags dstStageMask; VkFlags srcAccessMask; VkFlags dstAccessMask; VkFlags dependencyFlags; } ZrVkSubpassDependency;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t attachmentCount; const ZrVkAttachmentDescription *pAttachments; uint32_t subpassCount; const ZrVkSubpassDescription *pSubpasses; uint32_t dependencyCount; const ZrVkSubpassDependency *pDependencies; } ZrVkRenderPassCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkNonDispatchable renderPass; uint32_t attachmentCount; const VkNonDispatchable *pAttachments; uint32_t width; uint32_t height; uint32_t layers; } ZrVkFramebufferCreateInfo;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; uint32_t queueFamilyIndex; } ZrVkCommandPoolCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable commandPool; int32_t level; uint32_t commandBufferCount; } ZrVkCommandBufferAllocateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; const void *pInheritanceInfo; } ZrVkCommandBufferBeginInfo;
typedef struct { VkStructureType sType; const void *pNext; VkNonDispatchable renderPass; VkNonDispatchable framebuffer; ZrVkRect2D renderArea; uint32_t clearValueCount; const float (*pClearValues)[4]; } ZrVkRenderPassBeginInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags srcAccessMask; VkFlags dstAccessMask; VkImageLayout oldLayout; VkImageLayout newLayout; uint32_t srcQueueFamilyIndex; uint32_t dstQueueFamilyIndex; VkNonDispatchable image; ZrVkImageSubresourceRange subresourceRange; } ZrVkImageMemoryBarrier;
typedef struct { VkStructureType sType; const void *pNext; VkFlags srcAccessMask; VkFlags dstAccessMask; uint32_t srcQueueFamilyIndex; uint32_t dstQueueFamilyIndex; VkNonDispatchable buffer; VkDeviceSize offset; VkDeviceSize size; } ZrVkBufferMemoryBarrier;
typedef struct { VkDeviceSize bufferOffset; uint32_t bufferRowLength; uint32_t bufferImageHeight; ZrVkImageSubresourceLayers imageSubresource; ZrVkOffset3D imageOffset; ZrVkExtent3D imageExtent; } ZrVkBufferImageCopy;
typedef struct { ZrVkImageSubresourceLayers srcSubresource; int32_t srcOffset[3]; ZrVkImageSubresourceLayers dstSubresource; int32_t dstOffset[3]; uint32_t extent[3]; } ZrVkImageCopy;
typedef struct { ZrVkImageSubresourceLayers srcSubresource; int32_t srcOffsets[2][3]; ZrVkImageSubresourceLayers dstSubresource; int32_t dstOffsets[2][3]; } ZrVkImageBlit;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; } ZrVkFenceCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; } ZrVkSemaphoreCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; int32_t queryType; uint32_t queryCount; VkFlags pipelineStatistics; } ZrVkQueryPoolCreateInfo;
typedef struct { VkStructureType sType; const void *pNext; uint32_t waitSemaphoreCount; const VkNonDispatchable *pWaitSemaphores; const VkFlags *pWaitDstStageMask; uint32_t commandBufferCount; const VkCommandBuffer *pCommandBuffers; uint32_t signalSemaphoreCount; const VkNonDispatchable *pSignalSemaphores; } ZrVkSubmitInfo;

typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; void *display; void *surface; } ZrVkWaylandSurfaceCreateInfoKHR;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; } ZrVkHeadlessSurfaceCreateInfoEXT;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; void *window; } ZrVkAndroidSurfaceCreateInfoKHR;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; void *hinstance; void *hwnd; } ZrVkWin32SurfaceCreateInfoKHR;
typedef struct { uint32_t minImageCount; uint32_t maxImageCount; ZrVkExtent2D currentExtent; ZrVkExtent2D minImageExtent; ZrVkExtent2D maxImageExtent; uint32_t maxImageArrayLayers; VkFlags supportedTransforms; VkFlags currentTransform; VkFlags supportedCompositeAlpha; VkFlags supportedUsageFlags; } ZrVkSurfaceCapabilitiesKHR;
typedef struct { VkFormat format; VkColorSpaceKHR colorSpace; } ZrVkSurfaceFormatKHR;
typedef struct { VkStructureType sType; const void *pNext; VkFlags flags; VkNonDispatchable surface; uint32_t minImageCount; VkFormat imageFormat; VkColorSpaceKHR imageColorSpace; ZrVkExtent2D imageExtent; uint32_t imageArrayLayers; VkFlags imageUsage; int32_t imageSharingMode; uint32_t queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices; VkFlags preTransform; VkFlags compositeAlpha; VkPresentModeKHR presentMode; VkBool32 clipped; VkNonDispatchable oldSwapchain; } ZrVkSwapchainCreateInfoKHR;
typedef struct { VkStructureType sType; const void *pNext; uint32_t waitSemaphoreCount; const VkNonDispatchable *pWaitSemaphores; uint32_t swapchainCount; const VkNonDispatchable *pSwapchains; const uint32_t *pImageIndices; VkResult *pResults; } ZrVkPresentInfoKHR;

// Verify LP64 ABI layouts against vk.layout.zig.
_Static_assert(sizeof(ZrVkApplicationInfo) == 48, "VkApplicationInfo size");
_Static_assert(sizeof(ZrVkInstanceCreateInfo) == 64, "VkInstanceCreateInfo size");
_Static_assert(sizeof(ZrVkPhysicalDeviceLimits) == 504, "VkPhysicalDeviceLimits size");
_Static_assert(sizeof(ZrVkPhysicalDeviceProperties) == 824, "VkPhysicalDeviceProperties size");
_Static_assert(sizeof(ZrVkPhysicalDeviceProperties2) == 840, "VkPhysicalDeviceProperties2 size");
_Static_assert(sizeof(ZrVkPhysicalDeviceDriverProperties) == 536, "VkPhysicalDeviceDriverProperties size");
_Static_assert(sizeof(ZrVkPhysicalDeviceFeatures) == 220, "VkPhysicalDeviceFeatures size");
_Static_assert(sizeof(ZrVkPhysicalDeviceFeatures2) == 240, "VkPhysicalDeviceFeatures2 size");
_Static_assert(sizeof(ZrVkPhysicalDeviceMemoryProperties) == 520, "VkPhysicalDeviceMemoryProperties size");
_Static_assert(sizeof(ZrVkDeviceCreateInfo) == 72, "VkDeviceCreateInfo size");
_Static_assert(sizeof(ZrVkImageCreateInfo) == 88, "VkImageCreateInfo size");
_Static_assert(sizeof(ZrVkImageViewCreateInfo) == 80, "VkImageViewCreateInfo size");
_Static_assert(sizeof(ZrVkGraphicsPipelineCreateInfo) == 144, "VkGraphicsPipelineCreateInfo size");
_Static_assert(sizeof(ZrVkComputePipelineCreateInfo) == 96, "VkComputePipelineCreateInfo size");
_Static_assert(sizeof(ZrVkRenderPassCreateInfo) == 64, "VkRenderPassCreateInfo size");
_Static_assert(sizeof(ZrVkWriteDescriptorSet) == 64, "VkWriteDescriptorSet size");
_Static_assert(sizeof(ZrVkSubmitInfo) == 72, "VkSubmitInfo size");
_Static_assert(sizeof(ZrVkWaylandSurfaceCreateInfoKHR) == 40, "VkWaylandSurfaceCreateInfoKHR size");
_Static_assert(sizeof(ZrVkHeadlessSurfaceCreateInfoEXT) == 24, "VkHeadlessSurfaceCreateInfoEXT size");
_Static_assert(sizeof(ZrVkAndroidSurfaceCreateInfoKHR) == 32, "VkAndroidSurfaceCreateInfoKHR size");
_Static_assert(offsetof(ZrVkAndroidSurfaceCreateInfoKHR, window) == 24, "VkAndroidSurfaceCreateInfoKHR.window offset");
_Static_assert(sizeof(ZrVkWin32SurfaceCreateInfoKHR) == 40, "VkWin32SurfaceCreateInfoKHR size");
_Static_assert(offsetof(ZrVkWin32SurfaceCreateInfoKHR, hinstance) == 24, "VkWin32SurfaceCreateInfoKHR.hinstance offset");
_Static_assert(offsetof(ZrVkWin32SurfaceCreateInfoKHR, hwnd) == 32, "VkWin32SurfaceCreateInfoKHR.hwnd offset");
_Static_assert(sizeof(ZrVkSurfaceCapabilitiesKHR) == 52, "VkSurfaceCapabilitiesKHR size");
_Static_assert(sizeof(ZrVkSwapchainCreateInfoKHR) == 104, "VkSwapchainCreateInfoKHR size");
_Static_assert(sizeof(ZrVkPresentInfoKHR) == 64, "VkPresentInfoKHR size");

typedef void (ZR_VK_CALL *ZrPFN_Void)(void);
typedef ZrPFN_Void (ZR_VK_CALL *ZrPFN_vkGetInstanceProcAddr)(VkInstance, const char *);
typedef ZrPFN_Void (ZR_VK_CALL *ZrPFN_vkGetDeviceProcAddr)(VkDevice, const char *);

typedef struct {
    void *dl;
    ZrPFN_vkGetInstanceProcAddr get_instance_proc_addr;
    VkResult (ZR_VK_CALL *vkCreateInstance)(const ZrVkInstanceCreateInfo *, const void *, VkInstance *);
    VkResult (ZR_VK_CALL *vkEnumerateInstanceVersion)(uint32_t *);
    VkResult (ZR_VK_CALL *vkEnumerateInstanceLayerProperties)(uint32_t *, ZrVkLayerProperties *);
    VkResult (ZR_VK_CALL *vkEnumerateInstanceExtensionProperties)(const char *, uint32_t *, ZrVkExtensionProperties *);
} ZrVkLoader;

typedef struct ZrVkInstanceObj {
    struct ZrVkInstanceObj *next;
    uint32_t users, api_version, wish; // how many have it, and what it was asked with
    VkInstance handle;
    ZrPFN_vkGetInstanceProcAddr gipa;
    ZrPFN_vkGetDeviceProcAddr gdpa;
    VkNonDispatchable messenger;
    uint32_t caps_mask;
    void (ZR_VK_CALL *vkDestroyInstance)(VkInstance, const void *);
    VkResult (ZR_VK_CALL *vkEnumeratePhysicalDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceProperties)(VkPhysicalDevice, ZrVkPhysicalDeviceProperties *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceProperties2)(VkPhysicalDevice, ZrVkPhysicalDeviceProperties2 *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceFeatures2)(VkPhysicalDevice, ZrVkPhysicalDeviceFeatures2 *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceMemoryProperties)(VkPhysicalDevice, ZrVkPhysicalDeviceMemoryProperties *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice, uint32_t *, ZrVkQueueFamilyProperties *);
    void (ZR_VK_CALL *vkGetPhysicalDeviceFormatProperties)(VkPhysicalDevice, VkFormat, ZrVkFormatProperties *);
    VkResult (ZR_VK_CALL *vkEnumerateDeviceExtensionProperties)(VkPhysicalDevice, const char *, uint32_t *, ZrVkExtensionProperties *);
    VkResult (ZR_VK_CALL *vkCreateDevice)(VkPhysicalDevice, const ZrVkDeviceCreateInfo *, const void *, VkDevice *);
    VkResult (ZR_VK_CALL *vkCreateDebugUtilsMessengerEXT)(VkInstance, const ZrVkDebugUtilsMessengerCreateInfoEXT *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyDebugUtilsMessengerEXT)(VkInstance, VkNonDispatchable, const void *);
    void (ZR_VK_CALL *vkDestroySurfaceKHR)(VkInstance, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkGetPhysicalDeviceSurfaceSupportKHR)(VkPhysicalDevice, uint32_t, VkNonDispatchable, VkBool32 *);
    VkResult (ZR_VK_CALL *vkGetPhysicalDeviceSurfaceCapabilitiesKHR)(VkPhysicalDevice, VkNonDispatchable, ZrVkSurfaceCapabilitiesKHR *);
    VkResult (ZR_VK_CALL *vkGetPhysicalDeviceSurfaceFormatsKHR)(VkPhysicalDevice, VkNonDispatchable, uint32_t *, ZrVkSurfaceFormatKHR *);
    VkResult (ZR_VK_CALL *vkGetPhysicalDeviceSurfacePresentModesKHR)(VkPhysicalDevice, VkNonDispatchable, uint32_t *, VkPresentModeKHR *);
    VkResult (ZR_VK_CALL *vkCreateWaylandSurfaceKHR)(VkInstance, const ZrVkWaylandSurfaceCreateInfoKHR *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkCreateHeadlessSurfaceEXT)(VkInstance, const ZrVkHeadlessSurfaceCreateInfoEXT *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkCreateAndroidSurfaceKHR)(VkInstance, const ZrVkAndroidSurfaceCreateInfoKHR *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkCreateWin32SurfaceKHR)(VkInstance, const ZrVkWin32SurfaceCreateInfoKHR *, const void *, VkNonDispatchable *);
} ZrVkInstanceObj;

// The buffers of a camera or a video on Android, taken over as they are.
typedef struct {
    VkStructureType sType;
    void *pNext;
    int32_t format;
    uint64_t externalFormat;
    VkFlags formatFeatures;
    uint32_t comp_r, comp_g, comp_b, comp_a;
    uint32_t ycbcr_model;
    uint32_t ycbcr_range;
    uint32_t x_chroma_offset;
    uint32_t y_chroma_offset;
} ZrVkAhbFormatProperties;
typedef struct { VkStructureType sType; void *pNext; VkDeviceSize allocationSize; uint32_t memoryTypeBits; } ZrVkAhbProperties;
typedef struct { VkStructureType sType; const void *pNext; void *buffer; } ZrVkAhbImport;
typedef struct { VkStructureType sType; const void *pNext; VkFlags handleTypes; } ZrVkExternalImage;
#define VK_STYPE_AHB_PROPERTIES 1000129001
#define VK_STYPE_AHB_FORMAT_PROPERTIES 1000129002
#define VK_STYPE_AHB_IMPORT 1000129003
#define VK_STYPE_EXTERNAL_IMAGE 1000072001
#define ZR_VK_HANDLE_AHB 0x400u
#define ZR_VK_QUEUE_FOREIGN (~2u)

typedef struct {
    VkDevice handle;
    VkQueue queue;
    VkResult (ZR_VK_CALL *vkGetAndroidHardwareBufferPropertiesANDROID)(VkDevice, const void *, ZrVkAhbProperties *);
    void (ZR_VK_CALL *vkDestroyDevice)(VkDevice, const void *);
    void (ZR_VK_CALL *vkGetDeviceQueue)(VkDevice, uint32_t, uint32_t, VkQueue *);
    VkResult (ZR_VK_CALL *vkDeviceWaitIdle)(VkDevice);
    VkResult (ZR_VK_CALL *vkAllocateMemory)(VkDevice, const ZrVkMemoryAllocateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkFreeMemory)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkMapMemory)(VkDevice, VkNonDispatchable, VkDeviceSize, VkDeviceSize, VkFlags, void **);
    void (ZR_VK_CALL *vkUnmapMemory)(VkDevice, VkNonDispatchable);
    VkResult (ZR_VK_CALL *vkFlushMappedMemoryRanges)(VkDevice, uint32_t, const ZrVkMappedMemoryRange *);
    VkResult (ZR_VK_CALL *vkInvalidateMappedMemoryRanges)(VkDevice, uint32_t, const ZrVkMappedMemoryRange *);
    VkResult (ZR_VK_CALL *vkCreateBuffer)(VkDevice, const ZrVkBufferCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyBuffer)(VkDevice, VkNonDispatchable, const void *);
    void (ZR_VK_CALL *vkGetBufferMemoryRequirements)(VkDevice, VkNonDispatchable, ZrVkMemoryRequirements *);
    VkResult (ZR_VK_CALL *vkBindBufferMemory)(VkDevice, VkNonDispatchable, VkNonDispatchable, VkDeviceSize);
    VkResult (ZR_VK_CALL *vkCreateImage)(VkDevice, const ZrVkImageCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyImage)(VkDevice, VkNonDispatchable, const void *);
    void (ZR_VK_CALL *vkGetImageMemoryRequirements2)(VkDevice, const ZrVkImageMemoryRequirementsInfo2 *, ZrVkMemoryRequirements2 *);
    VkResult (ZR_VK_CALL *vkBindImageMemory)(VkDevice, VkNonDispatchable, VkNonDispatchable, VkDeviceSize);
    VkResult (ZR_VK_CALL *vkCreateImageView)(VkDevice, const ZrVkImageViewCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyImageView)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateSampler)(VkDevice, const ZrVkSamplerCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroySampler)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateDescriptorSetLayout)(VkDevice, const ZrVkDescriptorSetLayoutCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyDescriptorSetLayout)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreatePipelineLayout)(VkDevice, const ZrVkPipelineLayoutCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyPipelineLayout)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateDescriptorPool)(VkDevice, const ZrVkDescriptorPoolCreateInfo *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkResetDescriptorPool)(VkDevice, VkNonDispatchable, VkFlags);
    void (ZR_VK_CALL *vkDestroyDescriptorPool)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkAllocateDescriptorSets)(VkDevice, const ZrVkDescriptorSetAllocateInfo *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkUpdateDescriptorSets)(VkDevice, uint32_t, const ZrVkWriteDescriptorSet *, uint32_t, const void *);
    VkResult (ZR_VK_CALL *vkCreateShaderModule)(VkDevice, const ZrVkShaderModuleCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyShaderModule)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreatePipelineCache)(VkDevice, const ZrVkPipelineCacheCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyPipelineCache)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkGetPipelineCacheData)(VkDevice, VkNonDispatchable, size_t *, void *);
    VkResult (ZR_VK_CALL *vkCreateGraphicsPipelines)(VkDevice, VkNonDispatchable, uint32_t, const ZrVkGraphicsPipelineCreateInfo *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkCreateComputePipelines)(VkDevice, VkNonDispatchable, uint32_t, const ZrVkComputePipelineCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyPipeline)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateRenderPass)(VkDevice, const ZrVkRenderPassCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyRenderPass)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateFramebuffer)(VkDevice, const ZrVkFramebufferCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyFramebuffer)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateCommandPool)(VkDevice, const ZrVkCommandPoolCreateInfo *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkResetCommandPool)(VkDevice, VkNonDispatchable, VkFlags);
    void (ZR_VK_CALL *vkDestroyCommandPool)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkAllocateCommandBuffers)(VkDevice, const ZrVkCommandBufferAllocateInfo *, VkCommandBuffer *);
    VkResult (ZR_VK_CALL *vkBeginCommandBuffer)(VkCommandBuffer, const ZrVkCommandBufferBeginInfo *);
    VkResult (ZR_VK_CALL *vkEndCommandBuffer)(VkCommandBuffer);
    VkResult (ZR_VK_CALL *vkCreateFence)(VkDevice, const ZrVkFenceCreateInfo *, const void *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkResetFences)(VkDevice, uint32_t, const VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkWaitForFences)(VkDevice, uint32_t, const VkNonDispatchable *, VkBool32, uint64_t);
    void (ZR_VK_CALL *vkDestroyFence)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateSemaphore)(VkDevice, const ZrVkSemaphoreCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroySemaphore)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkCreateQueryPool)(VkDevice, const ZrVkQueryPoolCreateInfo *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroyQueryPool)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkGetQueryPoolResults)(VkDevice, VkNonDispatchable, uint32_t, uint32_t, size_t, void *, VkDeviceSize, VkFlags);
    VkResult (ZR_VK_CALL *vkQueueSubmit)(VkQueue, uint32_t, const ZrVkSubmitInfo *, VkNonDispatchable);
    void (ZR_VK_CALL *vkCmdResetQueryPool)(VkCommandBuffer, VkNonDispatchable, uint32_t, uint32_t);
    void (ZR_VK_CALL *vkCmdWriteTimestamp)(VkCommandBuffer, VkFlags, VkNonDispatchable, uint32_t);
    void (ZR_VK_CALL *vkCmdPipelineBarrier)(VkCommandBuffer, VkFlags, VkFlags, VkFlags, uint32_t, const void *, uint32_t, const ZrVkBufferMemoryBarrier *, uint32_t, const ZrVkImageMemoryBarrier *);
    void (ZR_VK_CALL *vkCmdCopyBufferToImage)(VkCommandBuffer, VkNonDispatchable, VkNonDispatchable, VkImageLayout, uint32_t, const ZrVkBufferImageCopy *);
    void (ZR_VK_CALL *vkCmdCopyImageToBuffer)(VkCommandBuffer, VkNonDispatchable, VkImageLayout, VkNonDispatchable, uint32_t, const ZrVkBufferImageCopy *);
    void (ZR_VK_CALL *vkCmdCopyImage)(VkCommandBuffer, VkNonDispatchable, VkImageLayout, VkNonDispatchable, VkImageLayout, uint32_t, const ZrVkImageCopy *);
    void (ZR_VK_CALL *vkCmdBlitImage)(VkCommandBuffer, VkNonDispatchable, VkImageLayout, VkNonDispatchable, VkImageLayout, uint32_t, const ZrVkImageBlit *, int32_t);
    void (ZR_VK_CALL *vkCmdBeginRenderPass)(VkCommandBuffer, const ZrVkRenderPassBeginInfo *, int32_t);
    void (ZR_VK_CALL *vkCmdEndRenderPass)(VkCommandBuffer);
    void (ZR_VK_CALL *vkCmdBindPipeline)(VkCommandBuffer, int32_t, VkNonDispatchable);
    void (ZR_VK_CALL *vkCmdBindDescriptorSets)(VkCommandBuffer, int32_t, VkNonDispatchable, uint32_t, uint32_t, const VkNonDispatchable *, uint32_t, const uint32_t *);
    void (ZR_VK_CALL *vkCmdPushConstants)(VkCommandBuffer, VkNonDispatchable, VkFlags, uint32_t, uint32_t, const void *);
    void (ZR_VK_CALL *vkCmdSetViewport)(VkCommandBuffer, uint32_t, uint32_t, const ZrVkViewport *);
    void (ZR_VK_CALL *vkCmdSetScissor)(VkCommandBuffer, uint32_t, uint32_t, const ZrVkRect2D *);
    void (ZR_VK_CALL *vkCmdDraw)(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t);
    void (ZR_VK_CALL *vkCmdDispatch)(VkCommandBuffer, uint32_t, uint32_t, uint32_t);
    VkResult (ZR_VK_CALL *vkCreateSwapchainKHR)(VkDevice, const ZrVkSwapchainCreateInfoKHR *, const void *, VkNonDispatchable *);
    void (ZR_VK_CALL *vkDestroySwapchainKHR)(VkDevice, VkNonDispatchable, const void *);
    VkResult (ZR_VK_CALL *vkGetSwapchainImagesKHR)(VkDevice, VkNonDispatchable, uint32_t *, VkNonDispatchable *);
    VkResult (ZR_VK_CALL *vkAcquireNextImageKHR)(VkDevice, VkNonDispatchable, uint64_t, VkNonDispatchable, VkNonDispatchable, uint32_t *);
    VkResult (ZR_VK_CALL *vkQueuePresentKHR)(VkQueue, const ZrVkPresentInfoKHR *);
    atomic_uint pipelines; // that the driver was asked for
} ZrVkDeviceObj;

static void write_detail(uint8_t *buf, uint64_t cap, uint64_t *out_len, const char *s) {
    if (!out_len) return;
    if (!s || !buf || cap == 0) {
        *out_len = 0;
        return;
    }
    uint64_t n = (uint64_t)strlen(s);
    if (n > cap) n = cap;
    memcpy(buf, s, (size_t)n);
    *out_len = n;
}

static char *dup_cstr(const uint8_t *s, uint64_t len) {
    char *p = (char *)malloc((size_t)len + 1u);
    if (!p) return NULL;
    if (len > 0 && s) memcpy(p, s, (size_t)len);
    p[len] = '\0';
    return p;
}

static void copy_fixed_str(uint8_t *dst, uint64_t cap, const char *src) {
    memset(dst, 0, (size_t)cap);
    if (!src) return;
    size_t n = strlen(src);
    if (n > cap) n = (size_t)cap;
    memcpy(dst, src, n);
}

// Validation counter (pure C, never enters Blood runtime from driver threads).
static atomic_uint g_val_count = 0;
static atomic_uchar g_val_first_state = 0; // 0 empty, 1 writing, 2 ready
static uint64_t g_val_first_len = 0;
static uint8_t g_val_first[1024];

void zr_vk_validation_note(const uint8_t *msg, uint64_t msg_len) {
    atomic_fetch_add_explicit(&g_val_count, 1u, memory_order_acq_rel);
    unsigned char expected = 0;
    if (!atomic_compare_exchange_strong_explicit(&g_val_first_state, &expected, 1,
                                                 memory_order_acq_rel, memory_order_acquire)) {
        return;
    }
    uint64_t n = msg_len > sizeof(g_val_first) ? sizeof(g_val_first) : msg_len;
    if (n > 0 && msg) memcpy(g_val_first, msg, (size_t)n);
    g_val_first_len = n;
    atomic_store_explicit(&g_val_first_state, 2, memory_order_release);
}

uint32_t zr_vk_validation_take(uint8_t *out_first, uint64_t out_cap, uint64_t *out_len) {
    uint32_t count = atomic_exchange_explicit(&g_val_count, 0u, memory_order_acq_rel);
    uint64_t n = 0;
    unsigned char expected = 2; // only transition ready(2) -> reading(3); never clobber writer(1)
    if (atomic_compare_exchange_strong_explicit(&g_val_first_state, &expected, 3,
                                                memory_order_acq_rel, memory_order_acquire)) {
        n = g_val_first_len > out_cap ? out_cap : g_val_first_len;
        if (n > 0 && out_first) memcpy(out_first, g_val_first, (size_t)n);
        g_val_first_len = 0;
        atomic_store_explicit(&g_val_first_state, 0, memory_order_release);
    }
    if (out_len) *out_len = n;
    return count;
}

static VkBool32 ZR_VK_CALL debug_messenger_cb(uint32_t severity, VkFlags kind,
                                              const ZrVkDebugUtilsCallbackData *data, void *user) {
    (void)user;
    const uint32_t SEV_ERR = 0x1000u;
    const uint32_t SEV_WARN = 0x0100u;
    const uint32_t TYPE_VAL = 0x0002u;
    int count_it = ((severity & SEV_ERR) != 0u) ||
                   (((severity & SEV_WARN) != 0u) && ((kind & TYPE_VAL) != 0u));
    if (!count_it) return VK_FALSE;
    if (data && data->pMessage) {
        zr_vk_validation_note((const uint8_t *)data->pMessage, (uint64_t)strlen(data->pMessage));
    } else {
        zr_vk_validation_note((const uint8_t *)"", 0u);
    }
    return VK_FALSE;
}

uint32_t zr_vk_android_create_info_size(void) { return (uint32_t)sizeof(ZrVkAndroidSurfaceCreateInfoKHR); }
uint32_t zr_vk_android_create_info_align(void) { return (uint32_t)_Alignof(ZrVkAndroidSurfaceCreateInfoKHR); }
uint32_t zr_vk_android_create_info_window_offset(void) { return (uint32_t)offsetof(ZrVkAndroidSurfaceCreateInfoKHR, window); }

uint64_t zr_vk_default_soname_copy(uint8_t *out, uint64_t out_cap) {
#if defined(__ANDROID__)
    const char *s = "libvulkan.so";
#elif defined(__linux__)
    const char *s = "libvulkan.so.1";
#elif defined(_WIN32)
    const char *s = "vulkan-1.dll";
#else
    const char *s = "";
#endif
    uint64_t n = (uint64_t)strlen(s);
    if (!out || out_cap == 0 || n == 0) return n;
    if (n > out_cap) n = out_cap;
    memcpy(out, s, (size_t)n);
    return n;
}

#if defined(__linux__)
static void pin_if_loaded_linux(const char *soname) {
    void *h = dlopen(soname, RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
    if (h) (void)dlclose(h);
}
#else
static inline void pin_if_loaded_linux(const char *soname) { (void)soname; }
#endif

static void *zr_dl_open(const char *path) {
#ifdef _WIN32
    return (void *)LoadLibraryA(path);
#else
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}

static void *zr_dl_sym(void *dl, const char *name) {
#ifdef _WIN32
    return (void *)(uintptr_t)GetProcAddress((HMODULE)dl, name);
#else
    return dlsym(dl, name);
#endif
}

static void zr_dl_close(void *dl) {
    if (!dl) return;
#ifdef _WIN32
    (void)FreeLibrary((HMODULE)dl);
#else
    (void)dlclose(dl);
#endif
}

int32_t zr_vk_loader_open(const uint8_t *soname, uint64_t soname_len, uint64_t *out_loader,
                          uint8_t *detail_buf, uint64_t detail_cap, uint64_t *out_detail_len) {
    if (!out_loader) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_loader = 0;
    if (out_detail_len) *out_detail_len = 0;
    if (!soname || soname_len == 0) {
        write_detail(detail_buf, detail_cap, out_detail_len, "no Vulkan loader soname on this platform");
        return ZR_VK_BRIDGE_UNAVAILABLE;
    }
    char *path = dup_cstr(soname, soname_len);
    if (!path) return ZR_VK_BRIDGE_OOM;
    void *dl = zr_dl_open(path);
    if (!dl) {
        write_detail(detail_buf, detail_cap, out_detail_len, path);
        free(path);
        return ZR_VK_BRIDGE_UNAVAILABLE;
    }
    free(path);
    ZrPFN_vkGetInstanceProcAddr gipa = (ZrPFN_vkGetInstanceProcAddr)(uintptr_t)zr_dl_sym(dl, "vkGetInstanceProcAddr");
    if (!gipa) {
        zr_dl_close(dl);
        write_detail(detail_buf, detail_cap, out_detail_len, "vkGetInstanceProcAddr");
        return ZR_VK_BRIDGE_MISSING_SYMBOL;
    }
    ZrVkLoader *l = (ZrVkLoader *)calloc(1, sizeof(*l));
    if (!l) {
        zr_dl_close(dl);
        return ZR_VK_BRIDGE_OOM;
    }
    l->dl = dl;
    l->get_instance_proc_addr = gipa;
    l->vkCreateInstance = (VkResult (ZR_VK_CALL *)(const ZrVkInstanceCreateInfo *, const void *, VkInstance *))(uintptr_t)gipa(NULL, "vkCreateInstance");
    l->vkEnumerateInstanceVersion = (VkResult (ZR_VK_CALL *)(uint32_t *))(uintptr_t)gipa(NULL, "vkEnumerateInstanceVersion");
    l->vkEnumerateInstanceLayerProperties = (VkResult (ZR_VK_CALL *)(uint32_t *, ZrVkLayerProperties *))(uintptr_t)gipa(NULL, "vkEnumerateInstanceLayerProperties");
    l->vkEnumerateInstanceExtensionProperties = (VkResult (ZR_VK_CALL *)(const char *, uint32_t *, ZrVkExtensionProperties *))(uintptr_t)gipa(NULL, "vkEnumerateInstanceExtensionProperties");
    if (!l->vkCreateInstance || !l->vkEnumerateInstanceLayerProperties || !l->vkEnumerateInstanceExtensionProperties) {
        const char *miss = !l->vkCreateInstance ? "vkCreateInstance" :
                           !l->vkEnumerateInstanceLayerProperties ? "vkEnumerateInstanceLayerProperties" :
                           "vkEnumerateInstanceExtensionProperties";
        write_detail(detail_buf, detail_cap, out_detail_len, miss);
        free(l);
        // Never dlclose a Vulkan loader that opened: ICDs keep threads/atexit hooks.
        return ZR_VK_BRIDGE_MISSING_GLOBAL;
    }
    *out_loader = (uint64_t)(uintptr_t)l;
    return ZR_VK_BRIDGE_OK;
}

void zr_vk_loader_close(uint64_t loader) {
    ZrVkLoader *l = (ZrVkLoader *)(uintptr_t)loader;
    if (!l) return;
    // Keep l->dl mapped (never unloaded per Vulkan ICD rules); only free wrapper struct.
    free(l);
}

int32_t zr_vk_loader_instance_version(uint64_t loader, uint32_t *out_api) {
    ZrVkLoader *l = (ZrVkLoader *)(uintptr_t)loader;
    if (!l || !out_api) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_api = VK_VERSION_1_0;
    if (l->vkEnumerateInstanceVersion) {
        VkResult r = l->vkEnumerateInstanceVersion(out_api);
        if (r < 0) return r;
    }
    return VK_SUCCESS;
}

int32_t zr_vk_loader_has_layer(uint64_t loader, const uint8_t *name, uint64_t name_len, int32_t *out_has) {
    ZrVkLoader *l = (ZrVkLoader *)(uintptr_t)loader;
    if (!l || !out_has || !name) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_has = 0;
    uint32_t n = 0;
    VkResult r = l->vkEnumerateInstanceLayerProperties(&n, NULL);
    if (r < 0) return r;
    if (n == 0) return VK_SUCCESS;
    ZrVkLayerProperties *props = (ZrVkLayerProperties *)calloc(n, sizeof(*props));
    if (!props) return VK_ERROR_OUT_OF_HOST_MEMORY;
    r = l->vkEnumerateInstanceLayerProperties(&n, props);
    if (r >= 0) {
        for (uint32_t i = 0; i < n; ++i) {
            size_t ln = strlen(props[i].layerName);
            if (ln == name_len && memcmp(props[i].layerName, name, ln) == 0) {
                *out_has = 1;
                break;
            }
        }
    }
    free(props);
    return r >= 0 ? VK_SUCCESS : r;
}

int32_t zr_vk_loader_has_ext(uint64_t loader, const uint8_t *layer, uint64_t layer_len,
                             const uint8_t *name, uint64_t name_len, int32_t *out_has) {
    ZrVkLoader *l = (ZrVkLoader *)(uintptr_t)loader;
    if (!l || !out_has || !name) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_has = 0;
    char *layer_z = (layer && layer_len > 0) ? dup_cstr(layer, layer_len) : NULL;
    if (layer && layer_len > 0 && !layer_z) return VK_ERROR_OUT_OF_HOST_MEMORY;
    uint32_t n = 0;
    VkResult r = l->vkEnumerateInstanceExtensionProperties(layer_z, &n, NULL);
    if (r < 0) { free(layer_z); return r; }
    if (n == 0) { free(layer_z); return VK_SUCCESS; }
    ZrVkExtensionProperties *props = (ZrVkExtensionProperties *)calloc(n, sizeof(*props));
    if (!props) { free(layer_z); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    r = l->vkEnumerateInstanceExtensionProperties(layer_z, &n, props);
    if (r >= 0) {
        for (uint32_t i = 0; i < n; ++i) {
            size_t ln = strlen(props[i].extensionName);
            if (ln == name_len && memcmp(props[i].extensionName, name, ln) == 0) {
                *out_has = 1;
                break;
            }
        }
    }
    free(props);
    free(layer_z);
    return r >= 0 ? VK_SUCCESS : r;
}

static int has_ext_in(const ZrVkExtensionProperties *exts, uint32_t n, const char *name) {
    if (!exts || !name) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(exts[i].extensionName, name) == 0) return 1;
    }
    return 0;
}

#define LOAD_INST(obj, fn) ((obj)->fn = (void *)(uintptr_t)gipa((obj)->handle, #fn))
#define LOAD_DEV(obj, fn) ((obj)->fn = (void *)(uintptr_t)gdpa((obj)->handle, #fn))

static int32_t inst_make(uint64_t loader, uint32_t api_version, int32_t want_validation,
                         int32_t allow_headless, uint64_t *out_inst,
                         uint32_t *out_caps_mask, int32_t *out_vk_result,
                         uint8_t *detail_buf, uint64_t detail_cap, uint64_t *out_detail_len) {
    ZrVkLoader *l = (ZrVkLoader *)(uintptr_t)loader;
    if (!l || !out_inst || !out_caps_mask || !out_vk_result) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_inst = 0; *out_caps_mask = 0; *out_vk_result = VK_SUCCESS;
    if (out_detail_len) *out_detail_len = 0;

    uint32_t loader_ver = VK_VERSION_1_0;
    int32_t vr = zr_vk_loader_instance_version(loader, &loader_ver);
    if (vr < 0) { *out_vk_result = vr; return ZR_VK_BRIDGE_VK_ERROR; }
    if (loader_ver < VK_VERSION_1_1) {
        write_detail(detail_buf, detail_cap, out_detail_len, "the Vulkan loader is below 1.1");
        return ZR_VK_BRIDGE_UNAVAILABLE;
    }
    uint32_t api = loader_ver < api_version ? loader_ver : api_version;

    uint32_t n_inst_ext = 0;
    ZrVkExtensionProperties *inst_exts = NULL;
    if (l->vkEnumerateInstanceExtensionProperties(NULL, &n_inst_ext, NULL) >= 0 && n_inst_ext > 0) {
        inst_exts = (ZrVkExtensionProperties *)calloc(n_inst_ext, sizeof(*inst_exts));
        if (!inst_exts) return ZR_VK_BRIDGE_OOM;
        if (l->vkEnumerateInstanceExtensionProperties(NULL, &n_inst_ext, inst_exts) < 0) {
            free(inst_exts);
            inst_exts = NULL;
            n_inst_ext = 0;
        }
    }

    const char *layers[1] = { "VK_LAYER_KHRONOS_validation" };
    const char *exts[7];
    uint32_t n_ext = 0;
    int32_t ext_surface = 0, ext_wayland = 0, ext_headless = 0, ext_android = 0, ext_win32 = 0;
    const char *k_surf = "VK_KHR_surface";
    const char *k_wl = "VK_KHR_wayland_surface";
    const char *k_hl = "VK_EXT_headless_surface";
#if defined(__ANDROID__)
    const char *k_an = "VK_KHR_android_surface";
#endif
#if defined(_WIN32)
    const char *k_w32 = "VK_KHR_win32_surface";
#endif
    const char *k_du = "VK_EXT_debug_utils";
    const char *k_vf = "VK_EXT_validation_features";
    ext_surface = has_ext_in(inst_exts, n_inst_ext, k_surf);
    if (ext_surface) {
        exts[n_ext++] = k_surf;
        ext_wayland = has_ext_in(inst_exts, n_inst_ext, k_wl);
        if (ext_wayland) exts[n_ext++] = k_wl;
        if (allow_headless) {
            ext_headless = has_ext_in(inst_exts, n_inst_ext, k_hl);
            if (ext_headless) exts[n_ext++] = k_hl;
        }
#if defined(__ANDROID__)
        ext_android = has_ext_in(inst_exts, n_inst_ext, k_an);
        if (ext_android) exts[n_ext++] = k_an;
#endif
#if defined(_WIN32)
        ext_win32 = has_ext_in(inst_exts, n_inst_ext, k_w32);
        if (ext_win32) exts[n_ext++] = k_w32;
#endif
    }
    if (want_validation) {
        int32_t has_layer = 0;
        (void)zr_vk_loader_has_layer(loader, (const uint8_t *)layers[0], strlen(layers[0]), &has_layer);
        if (!has_layer) {
            free(inst_exts);
            write_detail(detail_buf, detail_cap, out_detail_len, layers[0]);
            return ZR_VK_BRIDGE_UNAVAILABLE;
        }
        const char *val_exts[2] = { k_du, k_vf };
        for (int i = 0; i < 2; ++i) {
            int32_t h0 = has_ext_in(inst_exts, n_inst_ext, val_exts[i]);
            int32_t h1 = 0;
            if (!h0) (void)zr_vk_loader_has_ext(loader, (const uint8_t *)layers[0], strlen(layers[0]), (const uint8_t *)val_exts[i], strlen(val_exts[i]), &h1);
            if (!h0 && !h1) {
                free(inst_exts);
                write_detail(detail_buf, detail_cap, out_detail_len, val_exts[i]);
                return ZR_VK_BRIDGE_UNAVAILABLE;
            }
            exts[n_ext++] = val_exts[i];
        }
    }
    free(inst_exts);
    inst_exts = NULL;

    int32_t sync_enable[1] = { 2 }; // VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    ZrVkDebugUtilsMessengerCreateInfoEXT msg_info = {0};
    msg_info.sType = VK_STYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    msg_info.messageSeverity = 0x0100u | 0x1000u;
    msg_info.messageType = 0x1u | 0x2u | 0x4u;
    msg_info.pfnUserCallback = debug_messenger_cb;
    ZrVkValidationFeaturesEXT vf = {0};
    vf.sType = VK_STYPE_VALIDATION_FEATURES_EXT;
    vf.pNext = &msg_info;
    vf.enabledValidationFeatureCount = 1;
    vf.pEnabledValidationFeatures = sync_enable;
    ZrVkApplicationInfo app = {0};
    app.sType = VK_STYPE_APPLICATION_INFO;
    app.pApplicationName = "zrowui";
    app.pEngineName = "zrowui";
    app.apiVersion = api;
    ZrVkInstanceCreateInfo ci = {0};
    ci.sType = VK_STYPE_INSTANCE_CREATE_INFO;
    ci.pNext = want_validation ? &vf : NULL;
    ci.pApplicationInfo = &app;
    ci.enabledLayerCount = want_validation ? 1u : 0u;
    ci.ppEnabledLayerNames = layers;
    ci.enabledExtensionCount = n_ext;
    ci.ppEnabledExtensionNames = exts;

    VkInstance handle = NULL;
    VkResult r = l->vkCreateInstance(&ci, NULL, &handle);
    if (r != VK_SUCCESS) {
        *out_vk_result = r;
        if (r == VK_ERROR_OUT_OF_HOST_MEMORY) return ZR_VK_BRIDGE_OOM;
        if (r == VK_ERROR_LAYER_NOT_PRESENT) write_detail(detail_buf, detail_cap, out_detail_len, layers[0]);
        else if (r == VK_ERROR_INCOMPATIBLE_DRIVER) write_detail(detail_buf, detail_cap, out_detail_len, "VK_ERROR_INCOMPATIBLE_DRIVER");
        else if (r == VK_ERROR_EXTENSION_NOT_PRESENT) write_detail(detail_buf, detail_cap, out_detail_len, "VK_ERROR_EXTENSION_NOT_PRESENT");
        return ZR_VK_BRIDGE_VK_ERROR;
    }
    pin_if_loaded_linux("libGLX_nvidia.so.0");

    ZrPFN_vkGetInstanceProcAddr gipa = l->get_instance_proc_addr;
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)calloc(1, sizeof(*obj));
    if (!obj) {
        void (ZR_VK_CALL *destroy_fn)(VkInstance, const void *) = (void (ZR_VK_CALL *)(VkInstance, const void *))(uintptr_t)gipa(handle, "vkDestroyInstance");
        if (destroy_fn) destroy_fn(handle, NULL);
        return ZR_VK_BRIDGE_OOM;
    }
    obj->handle = handle;
    obj->gipa = gipa;
    obj->gdpa = (ZrPFN_vkGetDeviceProcAddr)(uintptr_t)gipa(handle, "vkGetDeviceProcAddr");
    LOAD_INST(obj, vkDestroyInstance);
    LOAD_INST(obj, vkEnumeratePhysicalDevices);
    LOAD_INST(obj, vkGetPhysicalDeviceProperties);
    LOAD_INST(obj, vkGetPhysicalDeviceProperties2);
    LOAD_INST(obj, vkGetPhysicalDeviceFeatures2);
    LOAD_INST(obj, vkGetPhysicalDeviceMemoryProperties);
    LOAD_INST(obj, vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD_INST(obj, vkGetPhysicalDeviceFormatProperties);
    LOAD_INST(obj, vkEnumerateDeviceExtensionProperties);
    LOAD_INST(obj, vkCreateDevice);
    LOAD_INST(obj, vkCreateDebugUtilsMessengerEXT);
    LOAD_INST(obj, vkDestroyDebugUtilsMessengerEXT);
    LOAD_INST(obj, vkDestroySurfaceKHR);
    LOAD_INST(obj, vkGetPhysicalDeviceSurfaceSupportKHR);
    LOAD_INST(obj, vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    LOAD_INST(obj, vkGetPhysicalDeviceSurfaceFormatsKHR);
    LOAD_INST(obj, vkGetPhysicalDeviceSurfacePresentModesKHR);
    LOAD_INST(obj, vkCreateWaylandSurfaceKHR);
    LOAD_INST(obj, vkCreateHeadlessSurfaceEXT);
    LOAD_INST(obj, vkCreateAndroidSurfaceKHR);
    LOAD_INST(obj, vkCreateWin32SurfaceKHR);

    if (!obj->gdpa || !obj->vkDestroyInstance || !obj->vkEnumeratePhysicalDevices ||
        !obj->vkGetPhysicalDeviceProperties || !obj->vkGetPhysicalDeviceProperties2 ||
        !obj->vkGetPhysicalDeviceFeatures2 || !obj->vkGetPhysicalDeviceMemoryProperties ||
        !obj->vkGetPhysicalDeviceQueueFamilyProperties || !obj->vkGetPhysicalDeviceFormatProperties ||
        !obj->vkEnumerateDeviceExtensionProperties || !obj->vkCreateDevice) {
        if (obj->vkDestroyInstance) obj->vkDestroyInstance(handle, NULL);
        free(obj);
        write_detail(detail_buf, detail_cap, out_detail_len, "instance command missing");
        return ZR_VK_BRIDGE_MISSING_SYMBOL;
    }

    uint32_t caps = 0;
    if (ext_surface && obj->vkDestroySurfaceKHR && obj->vkGetPhysicalDeviceSurfaceSupportKHR &&
        obj->vkGetPhysicalDeviceSurfaceCapabilitiesKHR && obj->vkGetPhysicalDeviceSurfaceFormatsKHR &&
        obj->vkGetPhysicalDeviceSurfacePresentModesKHR) {
        caps |= ZR_CAP_SURFACE;
        if (ext_wayland && obj->vkCreateWaylandSurfaceKHR) caps |= ZR_CAP_WAYLAND;
        if (ext_headless && obj->vkCreateHeadlessSurfaceEXT) caps |= ZR_CAP_HEADLESS;
        if (ext_android && obj->vkCreateAndroidSurfaceKHR) caps |= ZR_CAP_ANDROID;
        if (ext_win32 && obj->vkCreateWin32SurfaceKHR) caps |= ZR_CAP_WIN32;
    }
    if (want_validation) {
        if (!obj->vkCreateDebugUtilsMessengerEXT || !obj->vkDestroyDebugUtilsMessengerEXT) {
            obj->vkDestroyInstance(handle, NULL);
            free(obj);
            write_detail(detail_buf, detail_cap, out_detail_len, "vkCreateDebugUtilsMessengerEXT");
            return ZR_VK_BRIDGE_MISSING_SYMBOL;
        }
        msg_info.pNext = NULL;
        r = obj->vkCreateDebugUtilsMessengerEXT(handle, &msg_info, NULL, &obj->messenger);
        if (r != VK_SUCCESS) {
            obj->vkDestroyInstance(handle, NULL);
            free(obj);
            *out_vk_result = r;
            return r == VK_ERROR_OUT_OF_HOST_MEMORY ? ZR_VK_BRIDGE_OOM : ZR_VK_BRIDGE_VK_ERROR;
        }
        caps |= ZR_CAP_VALIDATION;
    }
    obj->caps_mask = caps;
    *out_inst = (uint64_t)(uintptr_t)obj;
    *out_caps_mask = caps;
    return ZR_VK_BRIDGE_OK;
}

// One instance for the whole process: when the driver of NVIDIA loses one of two, the next frame of a window of the other jumps to 0 in it (seen with
// 595.104 on Wayland). A thread that prepares a device may ask at the same time. A device without a window has the same one, because every caller asks for
// the same; one with another wish would make a second.
#ifdef _WIN32
static SRWLOCK g_inst_lock = SRWLOCK_INIT;
static void inst_lock(void) { AcquireSRWLockExclusive(&g_inst_lock); }
static void inst_unlock(void) { ReleaseSRWLockExclusive(&g_inst_lock); }
#else
static pthread_mutex_t g_inst_lock = PTHREAD_MUTEX_INITIALIZER;
static void inst_lock(void) { (void)pthread_mutex_lock(&g_inst_lock); }
static void inst_unlock(void) { (void)pthread_mutex_unlock(&g_inst_lock); }
#endif
static ZrVkInstanceObj *g_insts; // those that are in use

int32_t zr_vk_inst_create(uint64_t loader, uint32_t api_version, int32_t want_validation,
                          int32_t allow_headless, uint64_t *out_inst,
                          uint32_t *out_caps_mask, int32_t *out_vk_result,
                          uint8_t *detail_buf, uint64_t detail_cap, uint64_t *out_detail_len) {
    const ZrVkLoader *l = (const ZrVkLoader *)(uintptr_t)loader;
    if (!l || !out_inst || !out_caps_mask || !out_vk_result) return ZR_VK_BRIDGE_INVALID_ARG;
    const uint32_t wish = (want_validation ? 1u : 0u) | (allow_headless ? 2u : 0u);
    inst_lock();
    for (ZrVkInstanceObj *o = g_insts; o; o = o->next) {
        if (o->gipa != l->get_instance_proc_addr || o->api_version != api_version || o->wish != wish) continue;
        o->users++;
        *out_inst = (uint64_t)(uintptr_t)o;
        *out_caps_mask = o->caps_mask;
        *out_vk_result = VK_SUCCESS;
        if (out_detail_len) *out_detail_len = 0;
        inst_unlock();
        return ZR_VK_BRIDGE_OK;
    }
    int32_t rc = inst_make(loader, api_version, want_validation, allow_headless, out_inst, out_caps_mask, out_vk_result, detail_buf, detail_cap, out_detail_len);
    if (rc == ZR_VK_BRIDGE_OK) {
        ZrVkInstanceObj *o = (ZrVkInstanceObj *)(uintptr_t)*out_inst;
        o->api_version = api_version;
        o->wish = wish;
        o->users = 1u;
        o->next = g_insts;
        g_insts = o;
    }
    inst_unlock();
    return rc;
}

void zr_vk_inst_destroy(uint64_t inst) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!obj) return;
    // The lock is held until the driver has let go: a thread that asks meanwhile would have the second one.
    inst_lock();
    if (--obj->users == 0u) {
        ZrVkInstanceObj **at = &g_insts;
        while (*at != obj) at = &(*at)->next;
        *at = obj->next;
        if (obj->messenger && obj->vkDestroyDebugUtilsMessengerEXT) obj->vkDestroyDebugUtilsMessengerEXT(obj->handle, obj->messenger, NULL);
        if (obj->vkDestroyInstance) obj->vkDestroyInstance(obj->handle, NULL);
        free(obj);
    }
    inst_unlock();
}

uint32_t zr_vk_inst_caps(uint64_t inst) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    return obj ? obj->caps_mask : 0u;
}

int32_t zr_vk_inst_enum_phys(uint64_t inst, uint64_t *out_phys, uint64_t out_cap, uint32_t *out_count) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!obj || !out_count) return ZR_VK_BRIDGE_INVALID_ARG;
    uint32_t n = 0;
    VkResult r = obj->vkEnumeratePhysicalDevices(obj->handle, &n, NULL);
    if (r < 0) return r;
    *out_count = n;
    if (!out_phys || out_cap == 0 || n == 0) return VK_SUCCESS;
    uint32_t take = n > out_cap ? (uint32_t)out_cap : n;
    VkPhysicalDevice *tmp = (VkPhysicalDevice *)calloc(take, sizeof(*tmp));
    if (!tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    r = obj->vkEnumeratePhysicalDevices(obj->handle, &take, tmp);
    if (r >= 0) {
        for (uint32_t i = 0; i < take; ++i) out_phys[i] = (uint64_t)(uintptr_t)tmp[i];
        *out_count = take;
    }
    free(tmp);
    return r >= 0 ? VK_SUCCESS : r;
}

static inline int has_dev_ext(const ZrVkExtensionProperties *exts, uint32_t n, const char *name) {
    return has_ext_in(exts, n, name);
}

int32_t zr_vk_inst_inspect_phys(uint64_t inst, uint64_t phys,
                                uint32_t *out_u32_16, size_t out_u32_len,
                                uint8_t *out_uuid_16, size_t out_uuid_len,
                                uint8_t *out_name_256, size_t out_name_len,
                                uint8_t *out_driver_name_256, size_t out_driver_name_len,
                                uint8_t *out_driver_info_256, size_t out_driver_info_len,
                                uint32_t *out_limits_u32_4, size_t out_limits_len,
                                float *out_timestamp_period, uint64_t *out_non_coherent_atom,
                                uint64_t *out_max_storage_range, uint32_t *out_queue_count) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    VkPhysicalDevice pd = (VkPhysicalDevice)(uintptr_t)phys;
    if (!obj || !pd || !out_u32_16 || out_u32_len < 16u || !out_uuid_16 || out_uuid_len < 16u ||
        !out_name_256 || out_name_len < 256u || !out_driver_name_256 || out_driver_name_len < 256u ||
        !out_driver_info_256 || out_driver_info_len < 256u || !out_limits_u32_4 || out_limits_len < 4u ||
        !out_timestamp_period || !out_non_coherent_atom || !out_max_storage_range || !out_queue_count) {
        return ZR_VK_BRIDGE_INVALID_ARG;
    }
    ZrVkPhysicalDeviceProperties props = {0};
    obj->vkGetPhysicalDeviceProperties(pd, &props);

    uint32_t n_ext = 0;
    VkResult r = obj->vkEnumerateDeviceExtensionProperties(pd, NULL, &n_ext, NULL);
    if (r < 0) return r;
    ZrVkExtensionProperties *exts = n_ext ? (ZrVkExtensionProperties *)calloc(n_ext, sizeof(*exts)) : NULL;
    if (n_ext && !exts) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (n_ext) {
        r = obj->vkEnumerateDeviceExtensionProperties(pd, NULL, &n_ext, exts);
        if (r < 0) { free(exts); return r; }
    }
    int cc_ext = has_dev_ext(exts, n_ext, "VK_EXT_pipeline_creation_cache_control");
    int dp_ext = has_dev_ext(exts, n_ext, "VK_KHR_driver_properties");
    int sc_ext = has_dev_ext(exts, n_ext, "VK_KHR_swapchain");
    free(exts);

    ZrVkCacheControlFeatures cc = {0};
    cc.sType = VK_STYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES;
    ZrVkPhysicalDeviceFeatures2 f2 = {0};
    f2.sType = VK_STYPE_PHYSICAL_DEVICE_FEATURES_2;
    if (props.apiVersion >= VK_VERSION_1_3 || cc_ext) f2.pNext = &cc;
    obj->vkGetPhysicalDeviceFeatures2(pd, &f2);

    memset(out_driver_name_256, 0, 256);
    memset(out_driver_info_256, 0, 256);
    int32_t driver_id = 0;
    if (props.apiVersion >= VK_VERSION_1_2 || dp_ext) {
        ZrVkPhysicalDeviceDriverProperties dp = {0};
        dp.sType = VK_STYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        ZrVkPhysicalDeviceProperties2 p2 = {0};
        p2.sType = VK_STYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &dp;
        obj->vkGetPhysicalDeviceProperties2(pd, &p2);
        driver_id = dp.driverID;
        copy_fixed_str(out_driver_name_256, 256, dp.driverName);
        copy_fixed_str(out_driver_info_256, 256, dp.driverInfo);
    }

    ZrVkFormatProperties rgba8 = {0}, r8 = {0};
    obj->vkGetPhysicalDeviceFormatProperties(pd, 37, &rgba8);
    obj->vkGetPhysicalDeviceFormatProperties(pd, 9, &r8);
    uint32_t n_fam = 0;
    obj->vkGetPhysicalDeviceQueueFamilyProperties(pd, &n_fam, NULL);

    // Offsets into VkPhysicalDeviceLimits (bytes / 4):
    // maxImageDimension2D: 4 -> [1], maxStorageBufferRange: 28 -> [7],
    // maxViewportDimensions: 280 -> [70..71], timestampComputeAndGraphics: 420 -> [105],
    // timestampPeriod: 424 -> [106], nonCoherentAtomSize: 496 -> [124..125].
    out_u32_16[0] = (uint32_t)props.deviceType;
    out_u32_16[1] = props.apiVersion;
    out_u32_16[2] = props.driverVersion;
    out_u32_16[3] = props.vendorID;
    out_u32_16[4] = props.deviceID;
    out_u32_16[5] = (uint32_t)driver_id;
    out_u32_16[6] = f2.features.words[32] != 0 ? 1u : 0u; // shaderStorageImageWriteWithoutFormat (offset 128)
    out_u32_16[7] = f2.features.words[7] != 0 ? 1u : 0u;  // dualSrcBlend (offset 28)
    out_u32_16[8] = cc.pipelineCreationCacheControl != 0 ? 1u : 0u;
    out_u32_16[9] = (cc_ext && props.apiVersion < VK_VERSION_1_3) ? 1u : 0u;
    out_u32_16[10] = sc_ext ? 1u : 0u;
    out_u32_16[11] = props.limits.raw[105] != 0 ? 1u : 0u;
    out_u32_16[12] = rgba8.optimalTilingFeatures;
    out_u32_16[13] = r8.optimalTilingFeatures;
    out_u32_16[14] = props.limits.raw[1];
    out_u32_16[15] = 0u;
    memcpy(out_uuid_16, props.pipelineCacheUUID, 16);
    copy_fixed_str(out_name_256, 256, props.deviceName);
    out_limits_u32_4[0] = props.limits.raw[70];
    out_limits_u32_4[1] = props.limits.raw[71];
    out_limits_u32_4[2] = props.limits.raw[1];
    out_limits_u32_4[3] = props.limits.raw[7];
    memcpy(out_timestamp_period, &props.limits.raw[106], sizeof(float));
    memcpy(out_non_coherent_atom, &props.limits.raw[124], sizeof(uint64_t));
    *out_max_storage_range = (uint64_t)props.limits.raw[7];
    *out_queue_count = n_fam;
    return VK_SUCCESS;
}

int32_t zr_vk_inst_phys_queue_families(uint64_t inst, uint64_t phys,
                                       uint32_t *out_flags_count_ts, size_t out_buf_len,
                                       uint32_t max_families, uint32_t *out_count) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    VkPhysicalDevice pd = (VkPhysicalDevice)(uintptr_t)phys;
    if (!obj || !pd || !out_count) return ZR_VK_BRIDGE_INVALID_ARG;
    uint32_t n = 0;
    obj->vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, NULL);
    if (n > max_families) n = max_families;
    if ((size_t)n * 3u > out_buf_len) n = (uint32_t)(out_buf_len / 3u);
    *out_count = n;
    if (n == 0 || !out_flags_count_ts) return VK_SUCCESS;
    ZrVkQueueFamilyProperties *fams = (ZrVkQueueFamilyProperties *)calloc(n, sizeof(*fams));
    if (!fams) return VK_ERROR_OUT_OF_HOST_MEMORY;
    obj->vkGetPhysicalDeviceQueueFamilyProperties(pd, &n, fams);
    for (uint32_t i = 0; i < n; ++i) {
        out_flags_count_ts[i * 3 + 0] = fams[i].queueFlags;
        out_flags_count_ts[i * 3 + 1] = fams[i].queueCount;
        out_flags_count_ts[i * 3 + 2] = fams[i].timestampValidBits;
    }
    free(fams);
    *out_count = n;
    return VK_SUCCESS;
}

int32_t zr_vk_inst_phys_memory_props(uint64_t inst, uint64_t phys,
                                     uint32_t *out_type_count,
                                     uint32_t *out_type_flags_32, size_t out_type_flags_len) {
    ZrVkInstanceObj *obj = (ZrVkInstanceObj *)(uintptr_t)inst;
    VkPhysicalDevice pd = (VkPhysicalDevice)(uintptr_t)phys;
    if (!obj || !pd || !out_type_count || !out_type_flags_32 || out_type_flags_len < 32u) return ZR_VK_BRIDGE_INVALID_ARG;
    ZrVkPhysicalDeviceMemoryProperties mp = {0};
    obj->vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t n = mp.memoryTypeCount > 32u ? 32u : mp.memoryTypeCount;
    *out_type_count = n;
    memset(out_type_flags_32, 0, 32u * sizeof(uint32_t));
    for (uint32_t i = 0; i < n; ++i) out_type_flags_32[i] = mp.memoryTypes[i].propertyFlags;
    return VK_SUCCESS;
}

int32_t zr_vk_dev_create(uint64_t inst, uint64_t phys, uint32_t queue_family,
                         int32_t cache_control, int32_t cache_control_ext,
                         int32_t dual_src_blend, int32_t swapchain,
                         uint64_t *out_dev, int32_t *out_swapchain_ok,
                         int32_t *out_vk_result, uint8_t *detail_buf, uint64_t detail_cap,
                         uint64_t *out_detail_len) {
    ZrVkInstanceObj *iobj = (ZrVkInstanceObj *)(uintptr_t)inst;
    VkPhysicalDevice pd = (VkPhysicalDevice)(uintptr_t)phys;
    if (!iobj || !pd || !out_dev || !out_swapchain_ok || !out_vk_result) return ZR_VK_BRIDGE_INVALID_ARG;
    *out_dev = 0; *out_swapchain_ok = 0; *out_vk_result = VK_SUCCESS;
    if (out_detail_len) *out_detail_len = 0;

    float prio = 1.0f;
    ZrVkDeviceQueueCreateInfo qi = {0};
    qi.sType = VK_STYPE_DEVICE_QUEUE_CREATE_INFO;
    qi.queueFamilyIndex = queue_family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;

    ZrVkCacheControlFeatures cc = {0};
    cc.sType = VK_STYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES;
    cc.pipelineCreationCacheControl = 1;
    ZrVkPhysicalDeviceFeatures2 f2 = {0};
    f2.sType = VK_STYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = cache_control ? &cc : NULL;
    f2.features.words[32] = 1; // shaderStorageImageWriteWithoutFormat
    f2.features.words[7] = dual_src_blend ? 1u : 0u; // dualSrcBlend

    const char *exts[4];
    uint32_t n_ext = 0;
    if (cache_control_ext) exts[n_ext++] = "VK_EXT_pipeline_creation_cache_control";
    if (swapchain) exts[n_ext++] = "VK_KHR_swapchain";
    int live = 0;
#if defined(__ANDROID__)
    uint32_t n_have = 0;
    iobj->vkEnumerateDeviceExtensionProperties(pd, NULL, &n_have, NULL);
    ZrVkExtensionProperties *have = calloc(n_have ? n_have : 1u, sizeof *have);
    if (have && iobj->vkEnumerateDeviceExtensionProperties(pd, NULL, &n_have, have) >= 0)
        live = has_dev_ext(have, n_have, "VK_ANDROID_external_memory_android_hardware_buffer") && has_dev_ext(have, n_have, "VK_EXT_queue_family_foreign");
    free(have);
    if (live) {
        exts[n_ext++] = "VK_ANDROID_external_memory_android_hardware_buffer";
        exts[n_ext++] = "VK_EXT_queue_family_foreign";
    }
#endif

    ZrVkDeviceCreateInfo dci = {0};
    dci.sType = VK_STYPE_DEVICE_CREATE_INFO;
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    dci.enabledExtensionCount = n_ext;
    dci.ppEnabledExtensionNames = exts;

    VkDevice dev = NULL;
    VkResult r = iobj->vkCreateDevice(pd, &dci, NULL, &dev);
    if (r != VK_SUCCESS) {
        *out_vk_result = r;
        return r == VK_ERROR_OUT_OF_HOST_MEMORY ? ZR_VK_BRIDGE_OOM : ZR_VK_BRIDGE_VK_ERROR;
    }

    ZrPFN_vkGetDeviceProcAddr gdpa = iobj->gdpa;
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)calloc(1, sizeof(*d));
    if (!d) {
        void (ZR_VK_CALL *destroy_fn)(VkDevice, const void *) = (void (ZR_VK_CALL *)(VkDevice, const void *))(uintptr_t)gdpa(dev, "vkDestroyDevice");
        if (destroy_fn) destroy_fn(dev, NULL);
        return ZR_VK_BRIDGE_OOM;
    }
    d->handle = dev;
    LOAD_DEV(d, vkDestroyDevice);
    LOAD_DEV(d, vkGetDeviceQueue);
    if (live) LOAD_DEV(d, vkGetAndroidHardwareBufferPropertiesANDROID);
    LOAD_DEV(d, vkDeviceWaitIdle);
    LOAD_DEV(d, vkAllocateMemory);
    LOAD_DEV(d, vkFreeMemory);
    LOAD_DEV(d, vkMapMemory);
    LOAD_DEV(d, vkUnmapMemory);
    LOAD_DEV(d, vkFlushMappedMemoryRanges);
    LOAD_DEV(d, vkInvalidateMappedMemoryRanges);
    LOAD_DEV(d, vkCreateBuffer);
    LOAD_DEV(d, vkDestroyBuffer);
    LOAD_DEV(d, vkGetBufferMemoryRequirements);
    LOAD_DEV(d, vkBindBufferMemory);
    LOAD_DEV(d, vkCreateImage);
    LOAD_DEV(d, vkDestroyImage);
    LOAD_DEV(d, vkGetImageMemoryRequirements2);
    LOAD_DEV(d, vkBindImageMemory);
    LOAD_DEV(d, vkCreateImageView);
    LOAD_DEV(d, vkDestroyImageView);
    LOAD_DEV(d, vkCreateSampler);
    LOAD_DEV(d, vkDestroySampler);
    LOAD_DEV(d, vkCreateDescriptorSetLayout);
    LOAD_DEV(d, vkDestroyDescriptorSetLayout);
    LOAD_DEV(d, vkCreatePipelineLayout);
    LOAD_DEV(d, vkDestroyPipelineLayout);
    LOAD_DEV(d, vkCreateDescriptorPool);
    LOAD_DEV(d, vkResetDescriptorPool);
    LOAD_DEV(d, vkDestroyDescriptorPool);
    LOAD_DEV(d, vkAllocateDescriptorSets);
    LOAD_DEV(d, vkUpdateDescriptorSets);
    LOAD_DEV(d, vkCreateShaderModule);
    LOAD_DEV(d, vkDestroyShaderModule);
    LOAD_DEV(d, vkCreatePipelineCache);
    LOAD_DEV(d, vkDestroyPipelineCache);
    LOAD_DEV(d, vkGetPipelineCacheData);
    LOAD_DEV(d, vkCreateGraphicsPipelines);
    LOAD_DEV(d, vkCreateComputePipelines);
    LOAD_DEV(d, vkDestroyPipeline);
    LOAD_DEV(d, vkCreateRenderPass);
    LOAD_DEV(d, vkDestroyRenderPass);
    LOAD_DEV(d, vkCreateFramebuffer);
    LOAD_DEV(d, vkDestroyFramebuffer);
    LOAD_DEV(d, vkCreateCommandPool);
    LOAD_DEV(d, vkResetCommandPool);
    LOAD_DEV(d, vkDestroyCommandPool);
    LOAD_DEV(d, vkAllocateCommandBuffers);
    LOAD_DEV(d, vkBeginCommandBuffer);
    LOAD_DEV(d, vkEndCommandBuffer);
    LOAD_DEV(d, vkCreateFence);
    LOAD_DEV(d, vkResetFences);
    LOAD_DEV(d, vkWaitForFences);
    LOAD_DEV(d, vkDestroyFence);
    LOAD_DEV(d, vkCreateSemaphore);
    LOAD_DEV(d, vkDestroySemaphore);
    LOAD_DEV(d, vkCreateQueryPool);
    LOAD_DEV(d, vkDestroyQueryPool);
    LOAD_DEV(d, vkGetQueryPoolResults);
    LOAD_DEV(d, vkQueueSubmit);
    LOAD_DEV(d, vkCmdResetQueryPool);
    LOAD_DEV(d, vkCmdWriteTimestamp);
    LOAD_DEV(d, vkCmdPipelineBarrier);
    LOAD_DEV(d, vkCmdCopyBufferToImage);
    LOAD_DEV(d, vkCmdCopyImageToBuffer);
    LOAD_DEV(d, vkCmdCopyImage);
    LOAD_DEV(d, vkCmdBlitImage);
    LOAD_DEV(d, vkCmdBeginRenderPass);
    LOAD_DEV(d, vkCmdEndRenderPass);
    LOAD_DEV(d, vkCmdBindPipeline);
    LOAD_DEV(d, vkCmdBindDescriptorSets);
    LOAD_DEV(d, vkCmdPushConstants);
    LOAD_DEV(d, vkCmdSetViewport);
    LOAD_DEV(d, vkCmdSetScissor);
    LOAD_DEV(d, vkCmdDraw);
    LOAD_DEV(d, vkCmdDispatch);
    LOAD_DEV(d, vkCreateSwapchainKHR);
    LOAD_DEV(d, vkDestroySwapchainKHR);
    LOAD_DEV(d, vkGetSwapchainImagesKHR);
    LOAD_DEV(d, vkAcquireNextImageKHR);
    LOAD_DEV(d, vkQueuePresentKHR);

    if (!d->vkDestroyDevice || !d->vkGetDeviceQueue || !d->vkDeviceWaitIdle ||
        !d->vkAllocateMemory || !d->vkCreateImage || !d->vkGetImageMemoryRequirements2 ||
        !d->vkCreateGraphicsPipelines || !d->vkCreateComputePipelines || !d->vkQueueSubmit ||
        !d->vkWaitForFences || !d->vkGetQueryPoolResults) {
        if (d->vkDestroyDevice) d->vkDestroyDevice(dev, NULL);
        free(d);
        write_detail(detail_buf, detail_cap, out_detail_len, "device command missing");
        return ZR_VK_BRIDGE_MISSING_SYMBOL;
    }
    d->vkGetDeviceQueue(dev, queue_family, 0, &d->queue);
    *out_swapchain_ok = (swapchain && d->vkCreateSwapchainKHR && d->vkDestroySwapchainKHR &&
                         d->vkGetSwapchainImagesKHR && d->vkAcquireNextImageKHR && d->vkQueuePresentKHR) ? 1 : 0;
    *out_dev = (uint64_t)(uintptr_t)d;
    return ZR_VK_BRIDGE_OK;
}

void zr_vk_dev_destroy(uint64_t dev) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d) return;
    if (d->vkDestroyDevice) d->vkDestroyDevice(d->handle, NULL);
    free(d);
}

// Pure-C background device preparation (mirrors select.blood + build_core device creation).
#define ZR_RGBA8_FEATURES (0x00000080u | 0x00000100u | 0x00000001u | 0x00001000u | 0x00000002u | 0x00004000u | 0x00008000u)
#define ZR_R8_FEATURES    (0x00000001u | 0x00001000u | 0x00000002u)
#define ZR_MIN_IMAGE_2D   8192u

static int zr_vk_device_rank(int32_t device_type) {
    switch (device_type) {
        case 2: return 0; // DISCRETE_GPU
        case 1: return 1; // INTEGRATED_GPU
        case 3: return 2; // VIRTUAL_GPU
        case 4: return 3; // CPU
        default: return 4;
    }
}

typedef struct {
    uint32_t api_version;
    int32_t want_validation;
    int32_t allow_headless;
    uint64_t wake_fn_ptr;
    atomic_int state; // 0 pending, 1 ready, -1 failed
    int32_t status;
    int thread_started;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    uint64_t loader;
    uint64_t inst;
    uint64_t phys;
    uint64_t dev;
    uint32_t qfam;
    uint32_t inst_api;
    uint32_t inst_caps;
    int32_t sc_ok;
    uint32_t u32_16[16];
    uint8_t uuid_16[16];
    uint8_t name_256[256];
    uint8_t dname_256[256];
    uint8_t dinfo_256[256];
    uint32_t limits_4[4];
    float ts_period;
    uint64_t atom;
    uint64_t max_ssbo;
    uint32_t ts_bits;
    uint32_t mem_count;
    uint32_t mem_flags[32];
} ZrVkBgPrepJob;

static void bg_prep_destroy_handles(ZrVkBgPrepJob *j) {
    if (j->dev) {
        zr_vk_dev_destroy(j->dev);
        j->dev = 0u;
    }
    if (j->inst) {
        zr_vk_inst_destroy(j->inst);
        j->inst = 0u;
    }
    if (j->loader) {
        zr_vk_loader_close(j->loader);
        j->loader = 0u;
    }
}

static void bg_prep_join(ZrVkBgPrepJob *j) {
    if (!j->thread_started) return;
#ifdef _WIN32
    WaitForSingleObject(j->thread, INFINITE);
    CloseHandle(j->thread);
    j->thread = NULL;
#else
    (void)pthread_join(j->thread, NULL);
#endif
    j->thread_started = 0;
}

static void bg_prep_worker_body(ZrVkBgPrepJob *j) {
    int32_t final_state = -1;
    uint8_t soname[64];
    uint64_t soname_len = zr_vk_default_soname_copy(soname, sizeof(soname));
    if (soname_len == 0u || soname_len > sizeof(soname)) {
        j->status = ZR_VK_BRIDGE_UNAVAILABLE;
        goto done;
    }
    uint8_t detail[256];
    uint64_t detail_len = 0u;
    int32_t rc = zr_vk_loader_open(soname, soname_len, &j->loader, detail, sizeof(detail), &detail_len);
    if (rc != ZR_VK_BRIDGE_OK) {
        j->status = rc;
        goto done;
    }
    uint32_t req_api = j->api_version ? j->api_version : VK_VERSION_1_3;
    uint32_t loader_ver = VK_VERSION_1_0;
    if (zr_vk_loader_instance_version(j->loader, &loader_ver) < 0 || loader_ver < VK_VERSION_1_1) {
        j->status = ZR_VK_BRIDGE_UNAVAILABLE;
        goto done;
    }
    j->inst_api = loader_ver < req_api ? loader_ver : req_api;
    int32_t vk_res = 0;
    rc = zr_vk_inst_create(j->loader, req_api, j->want_validation, j->allow_headless,
                           &j->inst, &j->inst_caps, &vk_res, detail, sizeof(detail), &detail_len);
    if (rc != ZR_VK_BRIDGE_OK) {
        j->status = rc;
        goto done;
    }
    uint64_t phys_buf[32];
    uint32_t n_phys = 0u;
    if (zr_vk_inst_enum_phys(j->inst, phys_buf, 32u, &n_phys) < 0 || n_phys == 0u) {
        j->status = ZR_VK_BRIDGE_UNAVAILABLE;
        goto done;
    }
    uint32_t count = n_phys < 32u ? n_phys : 32u;

    int has_best = 0;
    int best_sc = 0;
    int best_rank = 5;
    uint64_t best_phys = 0u;
    uint32_t best_qfam = 0u;
    uint32_t best_u32_16[16];
    uint8_t best_uuid_16[16];
    uint8_t best_name_256[256];
    uint8_t best_dname_256[256];
    uint8_t best_dinfo_256[256];
    uint32_t best_limits_4[4];
    float best_ts_period = 0.0f;
    uint64_t best_atom = 0u;
    uint64_t best_max_ssbo = 0u;
    uint32_t best_ts_bits = 0u;

    for (uint32_t i = 0; i < count; ++i) {
        uint64_t pd = phys_buf[i];
        uint32_t u32_16[16];
        uint8_t uuid_16[16];
        uint8_t name_256[256];
        uint8_t dname_256[256];
        uint8_t dinfo_256[256];
        uint32_t limits_4[4];
        float ts_period = 0.0f;
        uint64_t atom = 0u;
        uint64_t max_ssbo = 0u;
        uint32_t qcount = 0u;
        if (zr_vk_inst_inspect_phys(j->inst, pd,
                                    u32_16, 16u, uuid_16, 16u,
                                    name_256, 256u, dname_256, 256u, dinfo_256, 256u,
                                    limits_4, 4u, &ts_period, &atom, &max_ssbo, &qcount) < 0) {
            continue;
        }
        uint32_t max_q = qcount < 32u ? qcount : 32u;
        uint32_t qraw[96];
        uint32_t qgot = 0u;
        (void)zr_vk_inst_phys_queue_families(j->inst, pd, qraw, 96u, max_q, &qgot);
        int has_fam = 0;
        uint32_t fam = 0u;
        uint32_t ts_bits = 0u;
        for (uint32_t q = 0; q < qgot; ++q) {
            uint32_t qflags = qraw[q * 3u + 0u];
            uint32_t qc = qraw[q * 3u + 1u];
            uint32_t qts = qraw[q * 3u + 2u];
            if (qc > 0u && (qflags & 3u) == 3u && qts > 0u) {
                has_fam = 1;
                fam = q;
                ts_bits = qts;
                break;
            }
        }
        uint32_t api = u32_16[1] < j->inst_api ? u32_16[1] : j->inst_api;
        if (api < VK_VERSION_1_1 ||
            u32_16[6] == 0u ||
            u32_16[11] == 0u ||
            !has_fam ||
            (u32_16[12] & ZR_RGBA8_FEATURES) != ZR_RGBA8_FEATURES ||
            (u32_16[13] & ZR_R8_FEATURES) != ZR_R8_FEATURES ||
            u32_16[14] < ZR_MIN_IMAGE_2D) {
            continue;
        }
        int sc = ((j->inst_caps & ZR_CAP_SURFACE) != 0u && u32_16[10] != 0u) ? 1 : 0;
        int rank = zr_vk_device_rank((int32_t)u32_16[0]);
        int take_it = 0;
        if (!has_best) {
            take_it = 1;
        } else if (sc != best_sc) {
            take_it = sc;
        } else if (rank < best_rank) {
            take_it = 1;
        }
        if (take_it) {
            has_best = 1;
            best_sc = sc;
            best_rank = rank;
            best_phys = pd;
            best_qfam = fam;
            memcpy(best_u32_16, u32_16, sizeof(best_u32_16));
            memcpy(best_uuid_16, uuid_16, sizeof(best_uuid_16));
            memcpy(best_name_256, name_256, sizeof(best_name_256));
            memcpy(best_dname_256, dname_256, sizeof(best_dname_256));
            memcpy(best_dinfo_256, dinfo_256, sizeof(best_dinfo_256));
            memcpy(best_limits_4, limits_4, sizeof(best_limits_4));
            best_ts_period = ts_period;
            best_atom = atom;
            best_max_ssbo = max_ssbo;
            best_ts_bits = ts_bits;
        }
    }
    if (!has_best) {
        j->status = ZR_VK_BRIDGE_UNAVAILABLE;
        goto done;
    }
    int32_t cc_feat = best_u32_16[8] != 0u ? 1 : 0;
    int32_t cc_ext = (cc_feat && best_u32_16[9] != 0u) ? 1 : 0;
    int32_t dual_src = best_u32_16[7] != 0u ? 1 : 0;
    rc = zr_vk_dev_create(j->inst, best_phys, best_qfam, cc_feat, cc_ext, dual_src, best_sc,
                          &j->dev, &j->sc_ok, &vk_res, detail, sizeof(detail), &detail_len);
    if (rc != ZR_VK_BRIDGE_OK) {
        j->status = rc;
        goto done;
    }
    (void)zr_vk_inst_phys_memory_props(j->inst, best_phys, &j->mem_count, j->mem_flags, 32u);
    j->phys = best_phys;
    j->qfam = best_qfam;
    memcpy(j->u32_16, best_u32_16, sizeof(j->u32_16));
    memcpy(j->uuid_16, best_uuid_16, sizeof(j->uuid_16));
    memcpy(j->name_256, best_name_256, sizeof(j->name_256));
    memcpy(j->dname_256, best_dname_256, sizeof(j->dname_256));
    memcpy(j->dinfo_256, best_dinfo_256, sizeof(j->dinfo_256));
    memcpy(j->limits_4, best_limits_4, sizeof(j->limits_4));
    j->ts_period = best_ts_period;
    j->atom = best_atom;
    j->max_ssbo = best_max_ssbo;
    j->ts_bits = best_ts_bits;
    j->status = ZR_VK_BRIDGE_OK;
    final_state = 1;

done:
    if (final_state < 0) {
        bg_prep_destroy_handles(j);
    }
    atomic_store_explicit(&j->state, final_state, memory_order_release);
    if (j->wake_fn_ptr != 0u) {
        void (*wake_fn)(void) = (void (*)(void))(uintptr_t)j->wake_fn_ptr;
        wake_fn();
    }
}

#ifdef _WIN32
static DWORD WINAPI bg_prep_thread_main(LPVOID arg) {
    bg_prep_worker_body((ZrVkBgPrepJob *)arg);
    return 0;
}
#else
static void *bg_prep_thread_main(void *arg) {
    bg_prep_worker_body((ZrVkBgPrepJob *)arg);
    return NULL;
}
#endif

uint64_t zr_vk_bg_prep_start(uint32_t api_version, int32_t want_validation, int32_t allow_headless, uint64_t wake_fn_ptr) {
    ZrVkBgPrepJob *j = (ZrVkBgPrepJob *)calloc(1, sizeof(*j));
    if (!j) return 0u;
    j->api_version = api_version;
    j->want_validation = want_validation;
    j->allow_headless = allow_headless;
    j->wake_fn_ptr = wake_fn_ptr;
    j->status = ZR_VK_BRIDGE_UNAVAILABLE;
    atomic_init(&j->state, 0);
#ifdef _WIN32
    j->thread = CreateThread(NULL, 0, bg_prep_thread_main, j, 0, NULL);
    if (!j->thread) {
        free(j);
        return 0u;
    }
#else
    if (pthread_create(&j->thread, NULL, bg_prep_thread_main, j) != 0) {
        free(j);
        return 0u;
    }
#endif
    j->thread_started = 1;
    return (uint64_t)(uintptr_t)j;
}

int32_t zr_vk_bg_prep_poll(uint64_t job) {
    if (!job) return -1;
    ZrVkBgPrepJob *j = (ZrVkBgPrepJob *)(uintptr_t)job;
    return (int32_t)atomic_load_explicit(&j->state, memory_order_acquire);
}

int32_t zr_vk_bg_prep_take(uint64_t job,
                           uint64_t *out_inst, uint64_t *out_phys, uint64_t *out_dev,
                           uint32_t *out_qfam, uint32_t *out_inst_api, uint32_t *out_inst_caps,
                           int32_t *out_sc_ok,
                           uint32_t *out_u32_16, size_t out_u32_len,
                           uint8_t *out_uuid_16, size_t out_uuid_len,
                           uint8_t *out_name_256, size_t out_name_len,
                           uint8_t *out_dname_256, size_t out_dname_len,
                           uint8_t *out_dinfo_256, size_t out_dinfo_len,
                           uint32_t *out_limits_4, size_t out_limits_len,
                           float *out_ts_period, uint64_t *out_atom, uint64_t *out_max_ssbo,
                           uint32_t *out_ts_bits, uint32_t *out_mem_count,
                           uint32_t *out_mem_flags_32, size_t out_mem_flags_len) {
    if (!job) return ZR_VK_BRIDGE_INVALID_ARG;
    ZrVkBgPrepJob *j = (ZrVkBgPrepJob *)(uintptr_t)job;
    bg_prep_join(j);
    int32_t st = (int32_t)atomic_load_explicit(&j->state, memory_order_acquire);
    int32_t status = j->status;
    if (st != 1 || status != ZR_VK_BRIDGE_OK) {
        bg_prep_destroy_handles(j);
        free(j);
        return status != ZR_VK_BRIDGE_OK ? status : ZR_VK_BRIDGE_UNAVAILABLE;
    }
    if (!out_inst || !out_phys || !out_dev || !out_qfam || !out_inst_api || !out_inst_caps || !out_sc_ok ||
        !out_u32_16 || out_u32_len < 16u || !out_uuid_16 || out_uuid_len < 16u ||
        !out_name_256 || out_name_len < 256u || !out_dname_256 || out_dname_len < 256u ||
        !out_dinfo_256 || out_dinfo_len < 256u || !out_limits_4 || out_limits_len < 4u ||
        !out_ts_period || !out_atom || !out_max_ssbo || !out_ts_bits ||
        !out_mem_count || !out_mem_flags_32 || out_mem_flags_len < 32u) {
        bg_prep_destroy_handles(j);
        free(j);
        return ZR_VK_BRIDGE_INVALID_ARG;
    }
    *out_inst = j->inst;
    *out_phys = j->phys;
    *out_dev = j->dev;
    *out_qfam = j->qfam;
    *out_inst_api = j->inst_api;
    *out_inst_caps = j->inst_caps;
    *out_sc_ok = j->sc_ok;
    memcpy(out_u32_16, j->u32_16, sizeof(j->u32_16));
    memcpy(out_uuid_16, j->uuid_16, sizeof(j->uuid_16));
    memcpy(out_name_256, j->name_256, sizeof(j->name_256));
    memcpy(out_dname_256, j->dname_256, sizeof(j->dname_256));
    memcpy(out_dinfo_256, j->dinfo_256, sizeof(j->dinfo_256));
    memcpy(out_limits_4, j->limits_4, sizeof(j->limits_4));
    *out_ts_period = j->ts_period;
    *out_atom = j->atom;
    *out_max_ssbo = j->max_ssbo;
    *out_ts_bits = j->ts_bits;
    *out_mem_count = j->mem_count;
    memcpy(out_mem_flags_32, j->mem_flags, sizeof(j->mem_flags));
    if (j->loader) {
        zr_vk_loader_close(j->loader);
        j->loader = 0u;
    }
    free(j);
    return ZR_VK_BRIDGE_OK;
}

void zr_vk_bg_prep_cancel(uint64_t job) {
    if (!job) return;
    ZrVkBgPrepJob *j = (ZrVkBgPrepJob *)(uintptr_t)job;
    bg_prep_join(j);
    bg_prep_destroy_handles(j);
    free(j);
}

int32_t zr_vk_dev_wait_idle(uint64_t dev) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return d ? d->vkDeviceWaitIdle(d->handle) : -4;
}

int32_t zr_vk_mem_alloc_image(uint64_t dev, uint32_t type_index, uint64_t size, uint64_t image, uint64_t *out_mem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_mem) return -1;
    ZrVkMemoryDedicatedAllocateInfo ded = {0};
    ded.sType = VK_STYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    ded.image = image;
    ZrVkMemoryAllocateInfo ai = {0};
    ai.sType = VK_STYPE_MEMORY_ALLOCATE_INFO;
    ai.pNext = image ? &ded : NULL;
    ai.allocationSize = size;
    ai.memoryTypeIndex = type_index;
    VkNonDispatchable m = 0;
    VkResult r = d->vkAllocateMemory(d->handle, &ai, NULL, &m);
    if (r == VK_SUCCESS) *out_mem = m;
    return r;
}

void zr_vk_mem_free(uint64_t dev, uint64_t mem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && mem) d->vkFreeMemory(d->handle, mem, NULL);
}

int32_t zr_vk_make_image(uint64_t dev, uint32_t w, uint32_t h, int32_t format, uint32_t usage,
                         uint64_t *out_image, uint64_t *out_size, uint64_t *out_align,
                         uint32_t *out_type_bits, int32_t *out_dedicated) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_image || !out_size || !out_align || !out_type_bits || !out_dedicated) return -1;
    ZrVkImageCreateInfo ci = {0};
    ci.sType = VK_STYPE_IMAGE_CREATE_INFO;
    ci.imageType = 1; // VK_IMAGE_TYPE_2D
    ci.format = format;
    ci.extent.width = w; ci.extent.height = h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = 1; // VK_SAMPLE_COUNT_1_BIT
    ci.tiling = 0; // VK_IMAGE_TILING_OPTIMAL
    ci.usage = usage;
    ci.sharingMode = 0; // VK_SHARING_MODE_EXCLUSIVE
    ci.initialLayout = 0; // VK_IMAGE_LAYOUT_UNDEFINED
    VkNonDispatchable img = 0;
    VkResult r = d->vkCreateImage(d->handle, &ci, NULL, &img);
    if (r != VK_SUCCESS) return r;
    ZrVkMemoryDedicatedRequirements ded = {0};
    ded.sType = VK_STYPE_MEMORY_DEDICATED_REQUIREMENTS;
    ZrVkMemoryRequirements2 req = {0};
    req.sType = VK_STYPE_MEMORY_REQUIREMENTS_2;
    req.pNext = &ded;
    ZrVkImageMemoryRequirementsInfo2 info = {0};
    info.sType = VK_STYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2;
    info.image = img;
    d->vkGetImageMemoryRequirements2(d->handle, &info, &req);
    *out_image = img;
    *out_size = req.memoryRequirements.size;
    *out_align = req.memoryRequirements.alignment;
    *out_type_bits = req.memoryRequirements.memoryTypeBits;
    *out_dedicated = (ded.prefersDedicatedAllocation || ded.requiresDedicatedAllocation) ? 1 : 0;
    return VK_SUCCESS;
}

int32_t zr_vk_import_live_fmt(uint64_t dev, uint64_t buffer, uint32_t w, uint32_t h,
                              uint64_t *out_image, uint64_t *out_mem, uint64_t *out_size, int32_t *out_format) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !buffer || !out_image || !out_mem || !out_size || !out_format || !d->vkGetAndroidHardwareBufferPropertiesANDROID) return -1;
    ZrVkAhbFormatProperties fmt_props = { .sType = VK_STYPE_AHB_FORMAT_PROPERTIES };
    ZrVkAhbProperties props = { .sType = VK_STYPE_AHB_PROPERTIES, .pNext = &fmt_props };
    VkResult r = d->vkGetAndroidHardwareBufferPropertiesANDROID(d->handle, (const void *)(uintptr_t)buffer, &props);
    if (r != VK_SUCCESS) return r;
    if (!props.memoryTypeBits || fmt_props.format == 0) return -1;
    ZrVkExternalImage ext = { .sType = VK_STYPE_EXTERNAL_IMAGE, .handleTypes = ZR_VK_HANDLE_AHB };
    ZrVkImageCreateInfo ci = {0};
    ci.sType = VK_STYPE_IMAGE_CREATE_INFO;
    ci.pNext = &ext;
    ci.imageType = 1; // VK_IMAGE_TYPE_2D
    ci.format = fmt_props.format;
    ci.extent.width = w; ci.extent.height = h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = 1;
    ci.usage = 4;     // VK_IMAGE_USAGE_SAMPLED_BIT
    VkNonDispatchable img = 0, mem = 0;
    if ((r = d->vkCreateImage(d->handle, &ci, NULL, &img)) != VK_SUCCESS) return r;
    ZrVkAhbImport import = { .sType = VK_STYPE_AHB_IMPORT, .buffer = (void *)(uintptr_t)buffer };
    ZrVkMemoryDedicatedAllocateInfo ded = { .sType = VK_STYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &import, .image = img };
    ZrVkMemoryAllocateInfo ai = { .sType = VK_STYPE_MEMORY_ALLOCATE_INFO, .pNext = &ded, .allocationSize = props.allocationSize };
    while (ai.memoryTypeIndex < 32u && !(props.memoryTypeBits >> ai.memoryTypeIndex & 1u)) ai.memoryTypeIndex++;
    if (ai.memoryTypeIndex >= 32u) { d->vkDestroyImage(d->handle, img, NULL); return -1; }
    r = d->vkAllocateMemory(d->handle, &ai, NULL, &mem);
    if (r == VK_SUCCESS) r = d->vkBindImageMemory(d->handle, img, mem, 0);
    if (r != VK_SUCCESS) {
        if (mem) d->vkFreeMemory(d->handle, mem, NULL);
        d->vkDestroyImage(d->handle, img, NULL);
        return r;
    }
    *out_image = img; *out_mem = mem; *out_size = props.allocationSize; *out_format = fmt_props.format;
    return VK_SUCCESS;
}

int32_t zr_vk_import_live(uint64_t dev, uint64_t buffer, uint32_t w, uint32_t h, uint64_t *out_image, uint64_t *out_mem, uint64_t *out_size) {
    int32_t fmt = 0;
    return zr_vk_import_live_fmt(dev, buffer, w, h, out_image, out_mem, out_size, &fmt);
}

// Another part of the device wrote the picture: from now on the queue of this device reads it.
void zr_vk_cmd_acquire_live(uint64_t dev, uint64_t cb, uint64_t image, uint32_t queue_family) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb || !image) return;
    ZrVkImageMemoryBarrier b = {
        VK_STYPE_IMAGE_MEMORY_BARRIER, NULL, 0, 0x20u /* SHADER_READ */, 1 /* GENERAL */, 5 /* SHADER_READ_ONLY_OPTIMAL */,
        ZR_VK_QUEUE_FOREIGN, queue_family, image, { 1u, 0u, 1u, 0u, 1u }
    };
    d->vkCmdPipelineBarrier((VkCommandBuffer)(uintptr_t)cb, 1u /* TOP_OF_PIPE */, 0x80u | 0x800u /* FRAGMENT | COMPUTE */, 0, 0, NULL, 0, NULL, 1, &b);
}

// Paired ownership release back to the foreign writer after Vulkan stops sampling the live image.
void zr_vk_cmd_release_live(uint64_t dev, uint64_t cb, uint64_t image, uint32_t queue_family) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb || !image) return;
    ZrVkImageMemoryBarrier b = {
        VK_STYPE_IMAGE_MEMORY_BARRIER, NULL, 0x20u /* SHADER_READ */, 0, 5 /* SHADER_READ_ONLY_OPTIMAL */, 1 /* GENERAL */,
        queue_family, ZR_VK_QUEUE_FOREIGN, image, { 1u, 0u, 1u, 0u, 1u }
    };
    d->vkCmdPipelineBarrier((VkCommandBuffer)(uintptr_t)cb, 0x80u | 0x800u /* FRAGMENT | COMPUTE */, 0x2000u /* BOTTOM_OF_PIPE */, 0, 0, NULL, 0, NULL, 1, &b);
}

int32_t zr_vk_bind_image_memory(uint64_t dev, uint64_t image, uint64_t mem, uint64_t offset) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return d ? d->vkBindImageMemory(d->handle, image, mem, offset) : -4;
}

int32_t zr_vk_make_image_view(uint64_t dev, uint64_t image, int32_t format, uint64_t *out_view) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_view) return -1;
    ZrVkImageViewCreateInfo vi = {0};
    vi.sType = VK_STYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = image;
    vi.viewType = 1; // VK_IMAGE_VIEW_TYPE_2D
    vi.format = format;
    vi.subresourceRange.aspectMask = 1; // COLOR
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    VkNonDispatchable v = 0;
    VkResult r = d->vkCreateImageView(d->handle, &vi, NULL, &v);
    if (r == VK_SUCCESS) *out_view = v;
    return r;
}

void zr_vk_destroy_image_view(uint64_t dev, uint64_t view) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && view) d->vkDestroyImageView(d->handle, view, NULL);
}

void zr_vk_destroy_image(uint64_t dev, uint64_t image) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && image) d->vkDestroyImage(d->handle, image, NULL);
}

static int find_mem_type(const uint32_t *flags, size_t count, uint32_t bits, uint32_t want, uint32_t prefer, uint32_t *out) {
    int found = 0;
    for (size_t i = 0; i < count && i < 32u; ++i) {
        if ((bits & (1u << i)) == 0u) continue;
        if ((flags[i] & want) != want) continue;
        if ((flags[i] & prefer) == prefer) { *out = (uint32_t)i; return 1; }
        if (!found) { *out = (uint32_t)i; found = 1; }
    }
    return found;
}

int32_t zr_vk_make_host_buffer(uint64_t dev, uint64_t size, uint32_t usage,
                               const uint32_t *type_flags_32, size_t type_count,
                               uint32_t prefer_flags, uint64_t *out_buf, uint64_t *out_mem,
                               uint64_t *out_mapped, int32_t *out_coherent) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !type_flags_32 || !out_buf || !out_mem || !out_mapped || !out_coherent) return -1;
    ZrVkBufferCreateInfo bi = {0};
    bi.sType = VK_STYPE_BUFFER_CREATE_INFO;
    bi.size = size; bi.usage = usage; bi.sharingMode = 0;
    VkNonDispatchable buf = 0;
    VkResult r = d->vkCreateBuffer(d->handle, &bi, NULL, &buf);
    if (r != VK_SUCCESS) return r;
    ZrVkMemoryRequirements req = {0};
    d->vkGetBufferMemoryRequirements(d->handle, buf, &req);
    uint32_t idx = 0;
    if (!find_mem_type(type_flags_32, type_count, req.memoryTypeBits, 2u /* HOST_VISIBLE */, prefer_flags, &idx)) {
        d->vkDestroyBuffer(d->handle, buf, NULL);
        return -2;
    }
    ZrVkMemoryAllocateInfo ai = {0};
    ai.sType = VK_STYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = idx;
    VkNonDispatchable mem = 0;
    r = d->vkAllocateMemory(d->handle, &ai, NULL, &mem);
    if (r != VK_SUCCESS) { d->vkDestroyBuffer(d->handle, buf, NULL); return r; }
    r = d->vkBindBufferMemory(d->handle, buf, mem, 0);
    if (r != VK_SUCCESS) { d->vkFreeMemory(d->handle, mem, NULL); d->vkDestroyBuffer(d->handle, buf, NULL); return r; }
    void *ptr = NULL;
    r = d->vkMapMemory(d->handle, mem, 0, VK_WHOLE_SIZE, 0, &ptr);
    if (r != VK_SUCCESS || !ptr) { d->vkFreeMemory(d->handle, mem, NULL); d->vkDestroyBuffer(d->handle, buf, NULL); return r < 0 ? r : -2; }
    *out_buf = buf; *out_mem = mem; *out_mapped = (uint64_t)(uintptr_t)ptr;
    *out_coherent = (type_flags_32[idx] & 4u /* HOST_COHERENT */) != 0u ? 1 : 0;
    return VK_SUCCESS;
}

void zr_vk_free_host_buffer(uint64_t dev, uint64_t buf, uint64_t mem, uint64_t mapped) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d) return;
    if (mapped && mem) d->vkUnmapMemory(d->handle, mem);
    if (buf) d->vkDestroyBuffer(d->handle, buf, NULL);
    if (mem) d->vkFreeMemory(d->handle, mem, NULL);
}

int32_t zr_vk_flush_memory(uint64_t dev, uint64_t mem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !mem) return -1;
    ZrVkMappedMemoryRange mr = { VK_STYPE_MAPPED_MEMORY_RANGE, NULL, mem, 0, VK_WHOLE_SIZE };
    return d->vkFlushMappedMemoryRanges(d->handle, 1, &mr);
}

int32_t zr_vk_invalidate_memory(uint64_t dev, uint64_t mem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !mem) return -1;
    ZrVkMappedMemoryRange mr = { VK_STYPE_MAPPED_MEMORY_RANGE, NULL, mem, 0, VK_WHOLE_SIZE };
    return d->vkInvalidateMappedMemoryRanges(d->handle, 1, &mr);
}

int32_t zr_vk_mapped_write(uint64_t mapped, uint64_t offset, const uint8_t *src, uint64_t src_len) {
    if (!mapped || (!src && src_len > 0)) return -1;
    if (src_len > 0) memcpy((uint8_t *)(uintptr_t)mapped + offset, src, (size_t)src_len);
    return 0;
}

int32_t zr_vk_mapped_write_instances(uint64_t mapped, const void *instances, uint64_t count) {
    if (!mapped || (!instances && count > 0)) return -1;
    if (count > 0) memcpy((void *)(uintptr_t)mapped, instances, (size_t)count * 64u);
    return 0;
}

uint64_t zr_vk_instances_ptr(const void *instances, uint64_t count) {
    return (instances && count > 0u) ? (uint64_t)(uintptr_t)instances : 0u;
}

int32_t zr_vk_mapped_write_from_ptr(uint64_t mapped, uint64_t offset, uint64_t src_ptr, uint64_t src_len) {
    if (!mapped || (!src_ptr && src_len > 0)) return -1;
    if (src_len > 0) memcpy((uint8_t *)(uintptr_t)mapped + offset, (const void *)(uintptr_t)src_ptr, (size_t)src_len);
    return 0;
}

uint64_t zr_vk_bytes_ptr(const uint8_t *buf, uint64_t len) {
    return (len > 0 && buf) ? (uint64_t)(uintptr_t)buf : 0;
}

int32_t zr_vk_mapped_zero(uint64_t mapped, uint64_t offset, uint64_t len) {
    if (!mapped) return -1;
    if (len > 0) memset((uint8_t *)(uintptr_t)mapped + offset, 0, (size_t)len);
    return 0;
}

int32_t zr_vk_mapped_read(uint64_t mapped, uint64_t offset, uint8_t *dst, uint64_t dst_len) {
    if (!mapped || (!dst && dst_len > 0)) return -1;
    if (dst_len > 0) memcpy(dst, (const uint8_t *)(uintptr_t)mapped + offset, (size_t)dst_len);
    return 0;
}

int32_t zr_vk_make_sampler(uint64_t dev, int32_t clamp_to_border, uint64_t *out_sampler) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_sampler) return -1;
    int32_t addr = clamp_to_border ? 3 : 2; // CLAMP_TO_BORDER : CLAMP_TO_EDGE
    ZrVkSamplerCreateInfo si = {0};
    si.sType = VK_STYPE_SAMPLER_CREATE_INFO;
    si.magFilter = 1; si.minFilter = 1; // LINEAR
    si.mipmapMode = 0; // NEAREST
    si.addressModeU = addr; si.addressModeV = addr; si.addressModeW = addr;
    si.maxLod = 0.0f;
    si.borderColor = 0; // FLOAT_TRANSPARENT_BLACK
    VkNonDispatchable s = 0;
    VkResult r = d->vkCreateSampler(d->handle, &si, NULL, &s);
    if (r == VK_SUCCESS) *out_sampler = s;
    return r;
}

void zr_vk_destroy_sampler(uint64_t dev, uint64_t sampler) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && sampler) d->vkDestroySampler(d->handle, sampler, NULL);
}

// out_handles_13: [0]=set0, [1]=set1, [2]=sampler, [3]=layout, [4]=image_pass,
// [5]=halve_layout, [6]=fx6a_layout, [7]=copy_sampler, [8]=copy_set, [9]=copy_layout,
// [10]=shade_set0, [11]=shade_set1, [12]=shade_layout.
int32_t zr_vk_make_layouts(uint64_t dev, uint64_t *out_h, size_t out_h_len) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_h || out_h_len < 13u) return -1;
    memset(out_h, 0, 13u * sizeof(uint64_t));
    const VkFlags VERT = 0x01u, FRAG = 0x10u, COMP = 0x20u, VF = VERT | FRAG;
    VkResult r;

    ZrVkDescriptorSetLayoutBinding b0[3] = {
        { 0, 7 /* STORAGE_BUFFER */, 1, VF, NULL },
        { 1, 2 /* SAMPLED_IMAGE */, 1, FRAG, NULL },
        { 2, 2 /* SAMPLED_IMAGE */, 1, FRAG, NULL },
    };
    ZrVkDescriptorSetLayoutCreateInfo s0i = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 3, b0 };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &s0i, NULL, &out_h[0])) != VK_SUCCESS) goto fail;
    if ((r = zr_vk_make_sampler(dev, 0, &out_h[2])) != VK_SUCCESS) goto fail;
    VkNonDispatchable smp[1] = { out_h[2] };
    ZrVkDescriptorSetLayoutBinding b1[2] = {
        { 0, 2 /* SAMPLED_IMAGE */, 14, FRAG, NULL },
        { 1, 0 /* SAMPLER */, 1, FRAG, smp },
    };
    ZrVkDescriptorSetLayoutCreateInfo s1i = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, b1 };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &s1i, NULL, &out_h[1])) != VK_SUCCESS) goto fail;
    VkNonDispatchable sets[2] = { out_h[0], out_h[1] };
    ZrVkPushConstantRange pr[1] = { { VF, 0, 16 } };
    ZrVkPipelineLayoutCreateInfo pli = { VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 2, sets, 1, pr };
    if ((r = d->vkCreatePipelineLayout(d->handle, &pli, NULL, &out_h[3])) != VK_SUCCESS) goto fail;

    ZrVkDescriptorSetLayoutBinding pb[2] = {
        { 0, 2 /* SAMPLED_IMAGE */, 1, COMP, NULL },
        { 1, 3 /* STORAGE_IMAGE */, 1, COMP, NULL },
    };
    ZrVkDescriptorSetLayoutCreateInfo ipi = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, pb };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &ipi, NULL, &out_h[4])) != VK_SUCCESS) goto fail;
    VkNonDispatchable psets[1] = { out_h[4] };
    ZrVkPipelineLayoutCreateInfo hli = { VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, psets, 0, NULL };
    if ((r = d->vkCreatePipelineLayout(d->handle, &hli, NULL, &out_h[5])) != VK_SUCCESS) goto fail;
    ZrVkPushConstantRange fxpr[1] = { { COMP, 0, 40 } };
    ZrVkPipelineLayoutCreateInfo fxli = { VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, psets, 1, fxpr };
    if ((r = d->vkCreatePipelineLayout(d->handle, &fxli, NULL, &out_h[6])) != VK_SUCCESS) goto fail;

    if ((r = zr_vk_make_sampler(dev, 1, &out_h[7])) != VK_SUCCESS) goto fail;
    VkNonDispatchable csmp[1] = { out_h[7] };
    ZrVkDescriptorSetLayoutBinding cb[1] = { { 0, 1 /* COMBINED_IMAGE_SAMPLER */, 1, FRAG, csmp } };
    ZrVkDescriptorSetLayoutCreateInfo csi = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, cb };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &csi, NULL, &out_h[8])) != VK_SUCCESS) goto fail;
    VkNonDispatchable csets[1] = { out_h[8] };
    ZrVkPipelineLayoutCreateInfo cli = { VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, csets, 0, NULL };
    if ((r = d->vkCreatePipelineLayout(d->handle, &cli, NULL, &out_h[9])) != VK_SUCCESS) goto fail;

    ZrVkDescriptorSetLayoutBinding sh0[2] = {
        { 0, 6 /* UNIFORM_BUFFER */, 1, FRAG, NULL },
        { 1, 6 /* UNIFORM_BUFFER */, 1, FRAG, NULL },
    };
    ZrVkDescriptorSetLayoutCreateInfo sh0i = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, sh0 };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &sh0i, NULL, &out_h[10])) != VK_SUCCESS) goto fail;
    ZrVkDescriptorSetLayoutBinding sh1[6];
    for (uint32_t k = 0; k < 6; ++k) {
        sh1[k].binding = k; sh1[k].descriptorType = 1; sh1[k].descriptorCount = 1;
        sh1[k].stageFlags = FRAG; sh1[k].pImmutableSamplers = smp;
    }
    ZrVkDescriptorSetLayoutCreateInfo sh1i = { VK_STYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 6, sh1 };
    if ((r = d->vkCreateDescriptorSetLayout(d->handle, &sh1i, NULL, &out_h[11])) != VK_SUCCESS) goto fail;
    VkNonDispatchable shsets[2] = { out_h[10], out_h[11] };
    ZrVkPushConstantRange shpr[1] = { { VERT, 0, 32 } };
    ZrVkPipelineLayoutCreateInfo shli = { VK_STYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 2, shsets, 1, shpr };
    if ((r = d->vkCreatePipelineLayout(d->handle, &shli, NULL, &out_h[12])) != VK_SUCCESS) goto fail;
    return VK_SUCCESS;
fail:
    zr_vk_destroy_layouts(dev, out_h, 13u);
    memset(out_h, 0, 13u * sizeof(uint64_t));
    return r;
}

void zr_vk_destroy_layouts(uint64_t dev, const uint64_t *h, size_t h_len) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !h || h_len < 13u) return;
    int pl[5] = { 3, 5, 6, 9, 12 };
    int dl[6] = { 1, 0, 4, 8, 10, 11 };
    int sp[2] = { 2, 7 };
    for (int i = 0; i < 5; ++i) if (h[pl[i]]) d->vkDestroyPipelineLayout(d->handle, h[pl[i]], NULL);
    for (int i = 0; i < 6; ++i) if (h[dl[i]]) d->vkDestroyDescriptorSetLayout(d->handle, h[dl[i]], NULL);
    for (int i = 0; i < 2; ++i) if (h[sp[i]]) d->vkDestroySampler(d->handle, h[sp[i]], NULL);
}

int32_t zr_vk_make_render_pass(uint64_t dev, int32_t format, int32_t load, int32_t scratch, uint64_t *out_rp) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_rp) return -1;
    VkImageLayout final_l = scratch ? 5 /* SHADER_READ_ONLY */ : 6 /* TRANSFER_SRC */;
    // DONT_CARE is 2 for loading and 1 for storing.
    ZrVkAttachmentDescription att = { 0, format, 1, load ? 0 : 1, 0, 2, 1, load ? final_l : 0, final_l };
    ZrVkAttachmentReference ref = { 0, 2 /* COLOR_ATTACHMENT_OPTIMAL */ };
    ZrVkSubpassDescription sub = { 0, 0, 0, NULL, 1, &ref, NULL, NULL, 0, NULL };
    const VkFlags readers = 0x1000u /* TRANSFER */ | 0x0800u /* COMPUTE */ | 0x0080u /* FRAGMENT */;
    ZrVkSubpassDependency deps[2] = {
        { ~0u, 0u, 0x0400u | readers, 0x0400u, 0x0100u /* COLOR_WRITE */, 0x0100u | 0x0080u /* COLOR_READ */, 0u },
        { 0u, ~0u, 0x0400u, readers, 0x0100u, 0x0800u /* TRANSFER_READ */ | 0x0020u /* SHADER_READ */, 0u },
    };
    ZrVkRenderPassCreateInfo rpi = { VK_STYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub, 2, deps };
    VkNonDispatchable rp = 0;
    VkResult r = d->vkCreateRenderPass(d->handle, &rpi, NULL, &rp);
    if (r == VK_SUCCESS) *out_rp = rp;
    return r;
}

void zr_vk_destroy_render_pass(uint64_t dev, uint64_t rp) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && rp) d->vkDestroyRenderPass(d->handle, rp, NULL);
}

int32_t zr_vk_make_framebuffer(uint64_t dev, uint64_t rp, uint64_t view, uint32_t w, uint32_t h, uint64_t *out_fb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_fb) return -1;
    VkNonDispatchable v[1] = { view };
    ZrVkFramebufferCreateInfo fi = { VK_STYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, v, w, h, 1 };
    VkNonDispatchable fb = 0;
    VkResult r = d->vkCreateFramebuffer(d->handle, &fi, NULL, &fb);
    if (r == VK_SUCCESS) *out_fb = fb;
    return r;
}

void zr_vk_destroy_framebuffer(uint64_t dev, uint64_t fb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && fb) d->vkDestroyFramebuffer(d->handle, fb, NULL);
}

int32_t zr_vk_make_desc_pool(uint64_t dev, uint32_t max_sets,
                             const uint32_t *types, size_t types_len,
                             const uint32_t *counts, size_t counts_len,
                             uint32_t n_sizes, uint64_t *out_pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_pool || n_sizes > 8u || n_sizes > types_len || n_sizes > counts_len) return -1;
    ZrVkDescriptorPoolSize sizes[8];
    for (uint32_t i = 0; i < n_sizes; ++i) {
        sizes[i].type = (VkDescriptorType)types[i];
        sizes[i].descriptorCount = counts[i];
    }
    ZrVkDescriptorPoolCreateInfo pi = { VK_STYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, max_sets, n_sizes, sizes };
    VkNonDispatchable pool = 0;
    VkResult r = d->vkCreateDescriptorPool(d->handle, &pi, NULL, &pool);
    if (r == VK_SUCCESS) *out_pool = pool;
    return r;
}

int32_t zr_vk_reset_desc_pool(uint64_t dev, uint64_t pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return (d && pool) ? d->vkResetDescriptorPool(d->handle, pool, 0) : -4;
}

void zr_vk_destroy_desc_pool(uint64_t dev, uint64_t pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && pool) d->vkDestroyDescriptorPool(d->handle, pool, NULL);
}

int32_t zr_vk_alloc_desc_sets(uint64_t dev, uint64_t pool,
                              const uint64_t *layouts, size_t layouts_len,
                              uint32_t count,
                              uint64_t *out_sets, size_t out_sets_len) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !layouts || !out_sets || count > layouts_len || count > out_sets_len) return -1;
    ZrVkDescriptorSetAllocateInfo ai = { VK_STYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, count, layouts };
    return d->vkAllocateDescriptorSets(d->handle, &ai, out_sets);
}

void zr_vk_update_desc_set0(uint64_t dev, uint64_t set0, uint64_t buf, uint64_t mask_view, uint64_t color_view) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d) return;
    ZrVkDescriptorBufferInfo bi = { buf, 0, VK_WHOLE_SIZE };
    ZrVkDescriptorImageInfo mi = { 0, mask_view, 5 };
    ZrVkDescriptorImageInfo ci = { 0, color_view, 5 };
    ZrVkWriteDescriptorSet w[3] = {
        { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set0, 0, 0, 1, 7, NULL, &bi, NULL },
        { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set0, 1, 0, 1, 2, &mi, NULL, NULL },
        { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set0, 2, 0, 1, 2, &ci, NULL, NULL },
    };
    d->vkUpdateDescriptorSets(d->handle, 3, w, 0, NULL);
}

void zr_vk_update_desc_set1_levels(uint64_t dev, uint64_t set1, const uint64_t *views, size_t count, int32_t layout) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !views || count > 14u) return;
    ZrVkDescriptorImageInfo infos[14];
    for (size_t i = 0; i < count; ++i) {
        infos[i].sampler = 0; infos[i].imageView = views[i]; infos[i].imageLayout = layout;
    }
    ZrVkWriteDescriptorSet w = { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set1, 0, 0, (uint32_t)count, 2, infos, NULL, NULL };
    d->vkUpdateDescriptorSets(d->handle, 1, &w, 0, NULL);
}

void zr_vk_update_desc_image_pair(uint64_t dev, uint64_t set, uint64_t src_view, int32_t src_layout, uint64_t dst_view, int32_t dst_layout) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d) return;
    ZrVkDescriptorImageInfo si = { 0, src_view, src_layout };
    ZrVkDescriptorImageInfo di = { 0, dst_view, dst_layout };
    ZrVkWriteDescriptorSet w[2] = {
        { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, 2, &si, NULL, NULL },
        { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, 3, &di, NULL, NULL },
    };
    d->vkUpdateDescriptorSets(d->handle, 2, w, 0, NULL);
}

void zr_vk_update_desc_combined_sampler(uint64_t dev, uint64_t set, uint32_t binding, uint64_t view, int32_t layout) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d) return;
    ZrVkDescriptorImageInfo ii = { 0, view, layout };
    ZrVkWriteDescriptorSet w = { VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set, binding, 0, 1, 1, &ii, NULL, NULL };
    d->vkUpdateDescriptorSets(d->handle, 1, &w, 0, NULL);
}

void zr_vk_update_desc_shade(uint64_t dev, uint64_t set0, uint64_t set1, uint64_t ubo,
                             uint64_t builtins_off, uint64_t builtins_size,
                             uint64_t block_off, uint64_t block_size,
                             uint32_t input_mask,
                             const uint64_t *views_6, size_t views_len,
                             const int32_t *layouts_6, size_t layouts_len) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !views_6 || views_len < 6u || !layouts_6 || layouts_len < 6u) return;
    ZrVkDescriptorBufferInfo bufs[2] = {
        { ubo, builtins_off, builtins_size },
        { ubo, block_off, block_size },
    };
    ZrVkDescriptorImageInfo imgs[6];
    ZrVkWriteDescriptorSet writes[8];
    writes[0] = (ZrVkWriteDescriptorSet){ VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set0, 0, 0, 1, 6, NULL, &bufs[0], NULL };
    writes[1] = (ZrVkWriteDescriptorSet){ VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set0, 1, 0, 1, 6, NULL, &bufs[1], NULL };
    uint32_t n = 2;
    for (uint32_t k = 0; k < 6; ++k) {
        if ((input_mask & (1u << k)) == 0u) continue;
        imgs[k] = (ZrVkDescriptorImageInfo){ 0, views_6[k], layouts_6[k] };
        writes[n++] = (ZrVkWriteDescriptorSet){ VK_STYPE_WRITE_DESCRIPTOR_SET, NULL, set1, k, 0, 1, 1, &imgs[k], NULL, NULL };
    }
    d->vkUpdateDescriptorSets(d->handle, n, writes, 0, NULL);
}

// Minimal FIPS-180-4 SHA-256 used to cache the embedded SPIR-V pipeline cache filename midstate.
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint32_t buflen;
    uint8_t buf[64];
} ZrSha256Ctx;

static const uint32_t k_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline uint32_t sha256_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(ZrSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (uint32_t i = 0; i < 16u; ++i) {
        w[i] = ((uint32_t)block[i * 4u + 0u] << 24u) |
               ((uint32_t)block[i * 4u + 1u] << 16u) |
               ((uint32_t)block[i * 4u + 2u] << 8u) |
               ((uint32_t)block[i * 4u + 3u]);
    }
    for (uint32_t i = 16u; i < 64u; ++i) {
        uint32_t s0 = sha256_rotr(w[i - 15u], 7u) ^ sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        uint32_t s1 = sha256_rotr(w[i - 2u], 17u) ^ sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t S1 = sha256_rotr(e, 6u) ^ sha256_rotr(e, 11u) ^ sha256_rotr(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + k_sha256_k[i] + w[i];
        uint32_t S0 = sha256_rotr(a, 2u) ^ sha256_rotr(a, 13u) ^ sha256_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(ZrSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bitlen = 0u;
    ctx->buflen = 0u;
}

static void sha256_update(ZrSha256Ctx *ctx, const uint8_t *data, size_t len) {
    if (!data || len == 0u) return;
    size_t pos = 0u;
    if (ctx->buflen > 0u) {
        size_t take = 64u - ctx->buflen;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buflen, data, take);
        ctx->buflen += (uint32_t)take;
        pos += take;
        if (ctx->buflen == 64u) {
            sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512u;
            ctx->buflen = 0u;
        }
    }
    while (pos + 64u <= len) {
        sha256_transform(ctx, data + pos);
        ctx->bitlen += 512u;
        pos += 64u;
    }
    if (pos < len) {
        size_t rem = len - pos;
        memcpy(ctx->buf, data + pos, rem);
        ctx->buflen = (uint32_t)rem;
    }
}

static void sha256_final(ZrSha256Ctx *ctx, uint8_t out[32]) {
    ctx->bitlen += (uint64_t)ctx->buflen * 8u;
    ctx->buf[ctx->buflen++] = 0x80u;
    if (ctx->buflen > 56u) {
        memset(ctx->buf + ctx->buflen, 0, 64u - ctx->buflen);
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0u;
    }
    memset(ctx->buf + ctx->buflen, 0, 56u - ctx->buflen);
    for (uint32_t i = 0; i < 8u; ++i) {
        ctx->buf[56u + i] = (uint8_t)(ctx->bitlen >> (56u - i * 8u));
    }
    sha256_transform(ctx, ctx->buf);
    for (uint32_t i = 0; i < 8u; ++i) {
        out[i * 4u + 0u] = (uint8_t)(ctx->state[i] >> 24u);
        out[i * 4u + 1u] = (uint8_t)(ctx->state[i] >> 16u);
        out[i * 4u + 2u] = (uint8_t)(ctx->state[i] >> 8u);
        out[i * 4u + 3u] = (uint8_t)(ctx->state[i]);
    }
}

static ZrSha256Ctx g_spv_midstate;

static void build_spv_midstate(void) {
    static const char k_tag[] = "zrowui-vulkan-pipelines-1";
    sha256_init(&g_spv_midstate);
    sha256_update(&g_spv_midstate, (const uint8_t *)k_tag, sizeof(k_tag) - 1u);
    for (uint32_t i = 0; i < ZR_VK_PIPELINE_MODULE_COUNT; ++i) {
        uint64_t len = zr_vk_spv_len(i);
        uint64_t ptr = zr_vk_spv_ptr(i);
        uint8_t len_le[8];
        for (uint32_t b = 0; b < 8u; ++b) len_le[b] = (uint8_t)((len >> (b * 8u)) & 0xffu);
        sha256_update(&g_spv_midstate, len_le, 8u);
        if (len > 0u && ptr != 0u) {
            sha256_update(&g_spv_midstate, (const uint8_t *)(uintptr_t)ptr, (size_t)len);
        }
    }
}

#ifdef _WIN32
static INIT_ONCE g_spv_midstate_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_spv_midstate_win(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    build_spv_midstate();
    return TRUE;
}
static void ensure_spv_midstate(void) {
    InitOnceExecuteOnce(&g_spv_midstate_once, init_spv_midstate_win, NULL, NULL);
}
#else
static pthread_once_t g_spv_midstate_once = PTHREAD_ONCE_INIT;
static void ensure_spv_midstate(void) {
    (void)pthread_once(&g_spv_midstate_once, build_spv_midstate);
}
#endif

uint64_t zr_vk_embedded_cache_name(uint32_t vendor_id, uint32_t device_id, uint32_t driver_version,
                                   const uint8_t *uuid_16, size_t uuid_len,
                                   uint8_t *out_buf, size_t out_cap) {
    static const char k_hex[] = "0123456789abcdef";
    static const char k_prefix[] = "pipelines-";
    static const char k_suffix[] = ".bin";
    if (!uuid_16 || uuid_len < 16u || !out_buf || out_cap < 46u) return 0u;
    ensure_spv_midstate();
    ZrSha256Ctx ctx = g_spv_midstate;
    uint8_t ids[12];
    for (uint32_t b = 0; b < 4u; ++b) {
        ids[0u + b] = (uint8_t)((vendor_id >> (b * 8u)) & 0xffu);
        ids[4u + b] = (uint8_t)((device_id >> (b * 8u)) & 0xffu);
        ids[8u + b] = (uint8_t)((driver_version >> (b * 8u)) & 0xffu);
    }
    sha256_update(&ctx, ids, 12u);
    sha256_update(&ctx, uuid_16, 16u);
    uint8_t digest[32];
    sha256_final(&ctx, digest);
    memcpy(out_buf, k_prefix, 10u);
    for (uint32_t i = 0; i < 16u; ++i) {
        out_buf[10u + i * 2u + 0u] = (uint8_t)k_hex[(digest[i] >> 4u) & 0xfu];
        out_buf[10u + i * 2u + 1u] = (uint8_t)k_hex[digest[i] & 0xfu];
    }
    memcpy(out_buf + 42u, k_suffix, 4u);
    return 46u;
}

int32_t zr_vk_make_shader_module(uint64_t dev, const uint8_t *code, uint64_t code_len, uint64_t *out_mod) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !code || code_len == 0 || (code_len % 4u) != 0u || !out_mod) return -1;
    uint32_t *words = (uint32_t *)malloc((size_t)code_len);
    if (!words) return VK_ERROR_OUT_OF_HOST_MEMORY;
    memcpy(words, code, (size_t)code_len);
    ZrVkShaderModuleCreateInfo si = { VK_STYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, (size_t)code_len, words };
    VkNonDispatchable mod = 0;
    VkResult r = d->vkCreateShaderModule(d->handle, &si, NULL, &mod);
    free(words);
    if (r == VK_SUCCESS) *out_mod = mod;
    return r;
}

int32_t zr_vk_make_shader_module_ptr(uint64_t dev, uint64_t code_ptr, uint64_t code_len, uint64_t *out_mod) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_mod || code_ptr == 0u || (code_ptr % 4u) != 0u || code_len == 0u || (code_len % 4u) != 0u) {
        return -1;
    }
    ZrVkShaderModuleCreateInfo si = {
        VK_STYPE_SHADER_MODULE_CREATE_INFO, NULL, 0,
        (size_t)code_len, (const uint32_t *)(uintptr_t)code_ptr
    };
    VkNonDispatchable mod = 0;
    VkResult r = d->vkCreateShaderModule(d->handle, &si, NULL, &mod);
    if (r == VK_SUCCESS) *out_mod = mod;
    return r;
}

void zr_vk_destroy_shader_module(uint64_t dev, uint64_t mod) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && mod) d->vkDestroyShaderModule(d->handle, mod, NULL);
}

int32_t zr_vk_make_pipeline_cache(uint64_t dev, const uint8_t *initial, uint64_t initial_len, uint64_t *out_cache) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_cache) return -1;
    ZrVkPipelineCacheCreateInfo ci = { VK_STYPE_PIPELINE_CACHE_CREATE_INFO, NULL, 0, (size_t)initial_len, initial_len ? initial : NULL };
    VkNonDispatchable cache = 0;
    VkResult r = d->vkCreatePipelineCache(d->handle, &ci, NULL, &cache);
    if (r == VK_SUCCESS) *out_cache = cache;
    return r;
}

void zr_vk_destroy_pipeline_cache(uint64_t dev, uint64_t cache) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cache) d->vkDestroyPipelineCache(d->handle, cache, NULL);
}

int32_t zr_vk_get_pipeline_cache_data(uint64_t dev, uint64_t cache, uint8_t *out, uint64_t out_cap, uint64_t *out_size) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cache || !out_size) return -1;
    size_t sz = (out && out_cap > 0) ? (size_t)out_cap : 0;
    VkResult r = d->vkGetPipelineCacheData(d->handle, cache, &sz, (out && out_cap > 0) ? out : NULL);
    *out_size = (uint64_t)sz;
    return r;
}

uint32_t zr_vk_pipelines_asked(uint64_t dev) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return d ? atomic_load(&d->pipelines) : 0;
}

int32_t zr_vk_make_graphics_pipeline(uint64_t dev, uint64_t cache, uint64_t layout, uint64_t rp,
                                     uint64_t vert_mod, uint64_t frag_mod,
                                     int32_t use_spec, const uint32_t *spec_7, size_t spec_len,
                                     uint32_t blend_mode, uint64_t *out_pipe) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_pipe || (use_spec && (!spec_7 || spec_len < 7u))) return -1;
    ZrVkSpecializationMapEntry entries[7];
    for (uint32_t i = 0; i < 7u; ++i) {
        entries[i].constantID = i; entries[i].offset = i * 4u; entries[i].size = 4u;
    }
    ZrVkSpecializationInfo spec_info = { 7, entries, 28, spec_7 };
    ZrVkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, 0x01u, vert_mod, "main", NULL },
        { VK_STYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, 0x10u, frag_mod, "main", (use_spec && spec_7) ? &spec_info : NULL },
    };
    ZrVkPipelineVertexInputStateCreateInfo vi = { VK_STYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 0, NULL, 0, NULL };
    ZrVkPipelineInputAssemblyStateCreateInfo ia = { VK_STYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, 4 /* TRIANGLE_STRIP */, 0 };
    ZrVkPipelineViewportStateCreateInfo vp = { VK_STYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    ZrVkPipelineRasterizationStateCreateInfo rs = { VK_STYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1.0f };
    ZrVkPipelineMultisampleStateCreateInfo ms = { VK_STYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, 1, 0, 0, NULL, 0, 0 };
    int is_rep = (blend_mode == 2u);
    ZrVkPipelineColorBlendAttachmentState ba = {
        blend_mode == 0u ? 0u : 1u,
        1 /* ONE */, is_rep ? 16 /* ONE_MINUS_SRC1_COLOR */ : 7 /* ONE_MINUS_SRC_ALPHA */, 0,
        1 /* ONE */, is_rep ? 18 /* ONE_MINUS_SRC1_ALPHA */ : 7 /* ONE_MINUS_SRC_ALPHA */, 0,
        0xFu
    };
    ZrVkPipelineColorBlendStateCreateInfo cb = { VK_STYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, 0, 0, 1, &ba, { 0, 0, 0, 0 } };
    int32_t dyn[2] = { 0 /* VIEWPORT */, 1 /* SCISSOR */ };
    ZrVkPipelineDynamicStateCreateInfo ds = { VK_STYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    ZrVkGraphicsPipelineCreateInfo gpi = {
        VK_STYPE_GRAPHICS_PIPELINE_CREATE_INFO, NULL, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL, &cb, &ds, layout, rp, 0, 0, -1
    };
    VkNonDispatchable p = 0;
    atomic_fetch_add(&d->pipelines, 1u);
    VkResult r = d->vkCreateGraphicsPipelines(d->handle, cache, 1, &gpi, NULL, &p);
    if (r == VK_SUCCESS) *out_pipe = p;
    return r;
}

int32_t zr_vk_make_compute_pipeline(uint64_t dev, uint64_t cache, uint64_t layout, uint64_t shader_mod,
                                    uint64_t *out_pipe) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_pipe) return -1;
    ZrVkComputePipelineCreateInfo cpi = {
        VK_STYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, 0x20u, shader_mod, "main", NULL },
        layout, 0, -1
    };
    VkNonDispatchable p = 0;
    atomic_fetch_add(&d->pipelines, 1u);
    VkResult r = d->vkCreateComputePipelines(d->handle, cache, 1, &cpi, NULL, &p);
    if (r == VK_SUCCESS) *out_pipe = p;
    return r;
}

void zr_vk_destroy_pipeline(uint64_t dev, uint64_t pipe) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && pipe) d->vkDestroyPipeline(d->handle, pipe, NULL);
}

int32_t zr_vk_make_cmd_pool(uint64_t dev, uint32_t queue_family, uint64_t *out_pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_pool) return -1;
    ZrVkCommandPoolCreateInfo ci = { VK_STYPE_COMMAND_POOL_CREATE_INFO, NULL, 1u /* TRANSIENT */, queue_family };
    VkNonDispatchable pool = 0;
    VkResult r = d->vkCreateCommandPool(d->handle, &ci, NULL, &pool);
    if (r == VK_SUCCESS) *out_pool = pool;
    return r;
}

int32_t zr_vk_reset_cmd_pool(uint64_t dev, uint64_t pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return (d && pool) ? d->vkResetCommandPool(d->handle, pool, 0) : -4;
}

void zr_vk_destroy_cmd_pool(uint64_t dev, uint64_t pool) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && pool) d->vkDestroyCommandPool(d->handle, pool, NULL);
}

int32_t zr_vk_alloc_cmd_buf(uint64_t dev, uint64_t pool, uint64_t *out_cb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_cb) return -1;
    ZrVkCommandBufferAllocateInfo ai = { VK_STYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, 0, 1 };
    VkCommandBuffer cb = NULL;
    VkResult r = d->vkAllocateCommandBuffers(d->handle, &ai, &cb);
    if (r == VK_SUCCESS) *out_cb = (uint64_t)(uintptr_t)cb;
    return r;
}

int32_t zr_vk_begin_cmd_buf(uint64_t dev, uint64_t cb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return -4;
    ZrVkCommandBufferBeginInfo bi = { VK_STYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, 1u /* ONE_TIME_SUBMIT */, NULL };
    return d->vkBeginCommandBuffer((VkCommandBuffer)(uintptr_t)cb, &bi);
}

int32_t zr_vk_end_cmd_buf(uint64_t dev, uint64_t cb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    return (d && cb) ? d->vkEndCommandBuffer((VkCommandBuffer)(uintptr_t)cb) : -4;
}

int32_t zr_vk_make_fence(uint64_t dev, uint64_t *out_fence) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_fence) return -1;
    ZrVkFenceCreateInfo fi = { VK_STYPE_FENCE_CREATE_INFO, NULL, 0 };
    VkNonDispatchable f = 0;
    VkResult r = d->vkCreateFence(d->handle, &fi, NULL, &f);
    if (r == VK_SUCCESS) *out_fence = f;
    return r;
}

int32_t zr_vk_reset_fence(uint64_t dev, uint64_t fence) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    VkNonDispatchable f[1] = { fence };
    return (d && fence) ? d->vkResetFences(d->handle, 1, f) : -4;
}

int32_t zr_vk_wait_fence(uint64_t dev, uint64_t fence, uint64_t timeout_ns) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    VkNonDispatchable f[1] = { fence };
    return (d && fence) ? d->vkWaitForFences(d->handle, 1, f, VK_TRUE, timeout_ns) : -4;
}

void zr_vk_destroy_fence(uint64_t dev, uint64_t fence) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && fence) d->vkDestroyFence(d->handle, fence, NULL);
}

int32_t zr_vk_make_semaphore(uint64_t dev, uint64_t *out_sem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_sem) return -1;
    ZrVkSemaphoreCreateInfo si = { VK_STYPE_SEMAPHORE_CREATE_INFO, NULL, 0 };
    VkNonDispatchable s = 0;
    VkResult r = d->vkCreateSemaphore(d->handle, &si, NULL, &s);
    if (r == VK_SUCCESS) *out_sem = s;
    return r;
}

void zr_vk_destroy_semaphore(uint64_t dev, uint64_t sem) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && sem) d->vkDestroySemaphore(d->handle, sem, NULL);
}

int32_t zr_vk_make_query_pool(uint64_t dev, uint32_t count, uint64_t *out_qp) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !out_qp) return -1;
    ZrVkQueryPoolCreateInfo qi = { VK_STYPE_QUERY_POOL_CREATE_INFO, NULL, 0, 2 /* TIMESTAMP */, count, 0 };
    VkNonDispatchable qp = 0;
    VkResult r = d->vkCreateQueryPool(d->handle, &qi, NULL, &qp);
    if (r == VK_SUCCESS) *out_qp = qp;
    return r;
}

void zr_vk_destroy_query_pool(uint64_t dev, uint64_t qp) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && qp) d->vkDestroyQueryPool(d->handle, qp, NULL);
}

int32_t zr_vk_get_query_timestamps(uint64_t dev, uint64_t qp, uint64_t *out_t0, uint64_t *out_t1) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !qp || !out_t0 || !out_t1) return -1;
    uint64_t stamps[2] = { 0, 0 };
    VkResult r = d->vkGetQueryPoolResults(d->handle, qp, 0, 2, sizeof(stamps), stamps, sizeof(uint64_t), 1u /* 64_BIT */);
    *out_t0 = stamps[0]; *out_t1 = stamps[1];
    return r;
}

int32_t zr_vk_queue_submit(uint64_t dev, uint64_t upload_cb, uint64_t cb,
                           uint64_t wait_sem, uint64_t signal_sem, uint64_t fence) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return -4;
    VkCommandBuffer cbs[2];
    uint32_t n = 0;
    if (upload_cb) cbs[n++] = (VkCommandBuffer)(uintptr_t)upload_cb;
    cbs[n++] = (VkCommandBuffer)(uintptr_t)cb;
    VkFlags wait_stage[1] = { 0x0400u /* COLOR_ATTACHMENT_OUTPUT */ };
    VkNonDispatchable waits[1] = { wait_sem };
    VkNonDispatchable sigs[1] = { signal_sem };
    ZrVkSubmitInfo si = {
        VK_STYPE_SUBMIT_INFO, NULL,
        wait_sem ? 1u : 0u, waits, wait_stage,
        n, cbs,
        signal_sem ? 1u : 0u, sigs
    };
    return d->vkQueueSubmit(d->queue, 1, &si, fence);
}

void zr_vk_cmd_reset_queries(uint64_t dev, uint64_t cb, uint64_t qp, uint32_t first, uint32_t count) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb && qp) d->vkCmdResetQueryPool((VkCommandBuffer)(uintptr_t)cb, qp, first, count);
}

void zr_vk_cmd_write_timestamp(uint64_t dev, uint64_t cb, uint32_t stage, uint64_t qp, uint32_t query) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb && qp) d->vkCmdWriteTimestamp((VkCommandBuffer)(uintptr_t)cb, stage, qp, query);
}

void zr_vk_cmd_image_barrier(uint64_t dev, uint64_t cb, uint32_t src_stage, uint32_t dst_stage,
                             uint32_t src_access, uint32_t dst_access,
                             int32_t old_layout, int32_t new_layout, uint64_t image) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb || !image) return;
    ZrVkImageMemoryBarrier b = {
        VK_STYPE_IMAGE_MEMORY_BARRIER, NULL, src_access, dst_access, old_layout, new_layout,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, { 1u, 0u, 1u, 0u, 1u }
    };
    d->vkCmdPipelineBarrier((VkCommandBuffer)(uintptr_t)cb, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

void zr_vk_cmd_buffer_barrier(uint64_t dev, uint64_t cb, uint32_t src_stage, uint32_t dst_stage,
                              uint32_t src_access, uint32_t dst_access, uint64_t buf) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb || !buf) return;
    ZrVkBufferMemoryBarrier b = {
        VK_STYPE_BUFFER_MEMORY_BARRIER, NULL, src_access, dst_access,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, buf, 0, VK_WHOLE_SIZE
    };
    d->vkCmdPipelineBarrier((VkCommandBuffer)(uintptr_t)cb, src_stage, dst_stage, 0, 0, NULL, 1, &b, 0, NULL);
}

void zr_vk_cmd_copy_buf_to_image(uint64_t dev, uint64_t cb, uint64_t buf, uint64_t image,
                                 int32_t x, int32_t y, uint32_t w, uint32_t h) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return;
    ZrVkBufferImageCopy reg = { 0, 0, 0, { 1u, 0u, 0u, 1u }, { x, y, 0 }, { w, h, 1u } };
    d->vkCmdCopyBufferToImage((VkCommandBuffer)(uintptr_t)cb, buf, image, 7 /* TRANSFER_DST */, 1, &reg);
}

void zr_vk_cmd_copy_image_to_buf(uint64_t dev, uint64_t cb, uint64_t image, uint64_t buf,
                                 uint32_t w, uint32_t h) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return;
    ZrVkBufferImageCopy reg = { 0, 0, 0, { 1u, 0u, 0u, 1u }, { 0, 0, 0 }, { w, h, 1u } };
    d->vkCmdCopyImageToBuffer((VkCommandBuffer)(uintptr_t)cb, image, 6 /* TRANSFER_SRC */, buf, 1, &reg);
}

// Both have the size `w` x `h`; `convert` when their formats differ. `src` is in TRANSFER_SRC, `dst` in TRANSFER_DST.
void zr_vk_cmd_image_to_image(uint64_t dev, uint64_t cb, uint64_t src, uint64_t dst, uint32_t w, uint32_t h, int32_t convert) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb || !src || !dst) return;
    if (convert) {
        ZrVkImageBlit b = { { 1u, 0u, 0u, 1u }, { { 0, 0, 0 }, { (int32_t)w, (int32_t)h, 1 } }, { 1u, 0u, 0u, 1u }, { { 0, 0, 0 }, { (int32_t)w, (int32_t)h, 1 } } };
        d->vkCmdBlitImage((VkCommandBuffer)(uintptr_t)cb, src, 6, dst, 7, 1, &b, 0 /* NEAREST */);
    } else {
        ZrVkImageCopy c = { { 1u, 0u, 0u, 1u }, { 0, 0, 0 }, { 1u, 0u, 0u, 1u }, { 0, 0, 0 }, { w, h, 1u } };
        d->vkCmdCopyImage((VkCommandBuffer)(uintptr_t)cb, src, 6, dst, 7, 1, &c);
    }
}

// Clears pixels outside rounded lower corners of radius `radius_px` in `dst` (layout TRANSFER_DST_OPTIMAL, `w` x `h`, 4 bytes/px).
// `zero_buf` must be a TRANSFER_SRC buffer of zero bytes; at most `zero_bytes / 4` rows/pixels per corner are cleared.
void zr_vk_cmd_clear_bottom_corners(uint64_t dev, uint64_t cb, uint64_t zero_buf, uint32_t zero_bytes,
                                    uint64_t dst, uint32_t w, uint32_t h, float radius_px) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !d->vkCmdCopyBufferToImage || !cb || !zero_buf || !dst || !w || !h || !(radius_px > 0.0f)) return;
    uint32_t cap_px = zero_bytes / 4u;
    enum { MAX_ROWS = 256 };
    if (cap_px > MAX_ROWS) cap_px = MAX_ROWS;
    if (cap_px == 0u) return;
    float max_r = (float)(w < h ? w : h) * 0.5f;
    float r = radius_px < max_r ? radius_px : max_r;
    if (r > (float)cap_px) r = (float)cap_px;
    float in = r - 0.5f;
    if (!(in > 0.0f)) return;
    float in2 = in * in;
    ZrVkBufferImageCopy regs[2 * MAX_ROWS];
    uint32_t count = 0u;
    for (uint32_t row = 0u; row < MAX_ROWS && (float)row + 0.5f < r && row < h; row++) {
        float up = r - (float)row - 0.5f, up2 = up * up;
        uint32_t n = 0u;
        while (n < cap_px && n < w / 2u) {
            float across = r - (float)n - 0.5f;
            if (across <= 0.0f || across * across + up2 <= in2) break;
            n++;
        }
        if (n == 0u) continue;
        int32_t y = (int32_t)(h - 1u - row);
        regs[count++] = (ZrVkBufferImageCopy){ 0u, 0u, 0u, { 1u, 0u, 0u, 1u }, { 0, y, 0 }, { n, 1u, 1u } };
        regs[count++] = (ZrVkBufferImageCopy){ 0u, 0u, 0u, { 1u, 0u, 0u, 1u }, { (int32_t)(w - n), y, 0 }, { n, 1u, 1u } };
    }
    if (count == 0u) return;
    zr_vk_cmd_image_barrier(dev, cb, 0x1000u /* TRANSFER */, 0x1000u, 0x1000u /* TRANSFER_WRITE */, 0x1000u, 7, 7, dst);
    d->vkCmdCopyBufferToImage((VkCommandBuffer)(uintptr_t)cb, zero_buf, dst, 7, count, regs);
}

void zr_vk_cmd_begin_render_pass(uint64_t dev, uint64_t cb, uint64_t rp, uint64_t fb,
                                 uint32_t w, uint32_t h, float cr, float cg, float cb_c, float ca) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return;
    float clear[1][4] = { { cr, cg, cb_c, ca } };
    ZrVkRenderPassBeginInfo bi = { VK_STYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, { { 0, 0 }, { w, h } }, 1, clear };
    d->vkCmdBeginRenderPass((VkCommandBuffer)(uintptr_t)cb, &bi, 0 /* INLINE */);
}

void zr_vk_cmd_end_render_pass(uint64_t dev, uint64_t cb) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb) d->vkCmdEndRenderPass((VkCommandBuffer)(uintptr_t)cb);
}

void zr_vk_cmd_bind_pipeline(uint64_t dev, uint64_t cb, int32_t bind_point, uint64_t pipe) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb) d->vkCmdBindPipeline((VkCommandBuffer)(uintptr_t)cb, bind_point, pipe);
}

void zr_vk_cmd_bind_desc_sets(uint64_t dev, uint64_t cb, int32_t bind_point, uint64_t layout,
                              uint32_t first_set, const uint64_t *sets, size_t sets_len, uint32_t count) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb && sets && count <= sets_len) d->vkCmdBindDescriptorSets((VkCommandBuffer)(uintptr_t)cb, bind_point, layout, first_set, count, sets, 0, NULL);
}

void zr_vk_cmd_push_constants(uint64_t dev, uint64_t cb, uint64_t layout, uint32_t stage_flags,
                              uint32_t offset, const uint8_t *data, uint64_t len) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb && data) d->vkCmdPushConstants((VkCommandBuffer)(uintptr_t)cb, layout, stage_flags, offset, (uint32_t)len, data);
}

void zr_vk_cmd_set_viewport(uint64_t dev, uint64_t cb, float x, float y, float w, float h) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return;
    ZrVkViewport vp = { x, y, w, h, 0.0f, 1.0f };
    d->vkCmdSetViewport((VkCommandBuffer)(uintptr_t)cb, 0, 1, &vp);
}

void zr_vk_cmd_set_scissor(uint64_t dev, uint64_t cb, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !cb) return;
    ZrVkRect2D sc = { { x, y }, { w, h } };
    d->vkCmdSetScissor((VkCommandBuffer)(uintptr_t)cb, 0, 1, &sc);
}

void zr_vk_cmd_draw(uint64_t dev, uint64_t cb, uint32_t vertex_count, uint32_t instance_count,
                    uint32_t first_vertex, uint32_t first_instance) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb) d->vkCmdDraw((VkCommandBuffer)(uintptr_t)cb, vertex_count, instance_count, first_vertex, first_instance);
}

void zr_vk_cmd_dispatch(uint64_t dev, uint64_t cb, uint32_t gx, uint32_t gy, uint32_t gz) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && cb) d->vkCmdDispatch((VkCommandBuffer)(uintptr_t)cb, gx, gy, gz);
}

int32_t zr_vk_surface_create_wayland(uint64_t inst, uint64_t wl_display, uint64_t wl_surface, uint64_t *out_surface) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkCreateWaylandSurfaceKHR || !out_surface) return -7;
    ZrVkWaylandSurfaceCreateInfoKHR ci = { VK_STYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, NULL, 0, (void *)(uintptr_t)wl_display, (void *)(uintptr_t)wl_surface };
    return i->vkCreateWaylandSurfaceKHR(i->handle, &ci, NULL, out_surface);
}

int32_t zr_vk_surface_create_headless(uint64_t inst, uint64_t *out_surface) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkCreateHeadlessSurfaceEXT || !out_surface) return -7;
    ZrVkHeadlessSurfaceCreateInfoEXT ci = { VK_STYPE_HEADLESS_SURFACE_CREATE_INFO_EXT, NULL, 0 };
    return i->vkCreateHeadlessSurfaceEXT(i->handle, &ci, NULL, out_surface);
}

int32_t zr_vk_surface_create_android(uint64_t inst, uint64_t native_window, uint64_t *out_surface) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkCreateAndroidSurfaceKHR || !out_surface) return -7;
    ZrVkAndroidSurfaceCreateInfoKHR ci = { VK_STYPE_ANDROID_SURFACE_CREATE_INFO_KHR, NULL, 0, (void *)(uintptr_t)native_window };
    return i->vkCreateAndroidSurfaceKHR(i->handle, &ci, NULL, out_surface);
}

int32_t zr_vk_surface_create_win32(uint64_t inst, uint64_t hinstance, uint64_t hwnd, uint64_t *out_surface) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkCreateWin32SurfaceKHR || !out_surface) return -7;
    ZrVkWin32SurfaceCreateInfoKHR ci = {
        VK_STYPE_WIN32_SURFACE_CREATE_INFO_KHR, NULL, 0,
        (void *)(uintptr_t)hinstance, (void *)(uintptr_t)hwnd
    };
    return i->vkCreateWin32SurfaceKHR(i->handle, &ci, NULL, out_surface);
}

void zr_vk_surface_destroy(uint64_t inst, uint64_t surface) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (i && i->vkDestroySurfaceKHR && surface) i->vkDestroySurfaceKHR(i->handle, surface, NULL);
}

int32_t zr_vk_surface_support(uint64_t inst, uint64_t phys, uint32_t queue_family, uint64_t surface, int32_t *out_supported) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkGetPhysicalDeviceSurfaceSupportKHR || !out_supported) return -7;
    VkBool32 sup = 0;
    VkResult r = i->vkGetPhysicalDeviceSurfaceSupportKHR((VkPhysicalDevice)(uintptr_t)phys, queue_family, surface, &sup);
    *out_supported = sup ? 1 : 0;
    return r;
}

int32_t zr_vk_surface_formats(uint64_t inst, uint64_t phys, uint64_t surface,
                              int32_t *out_fmt_space_pairs, size_t out_pairs_len,
                              uint32_t max_pairs, uint32_t *out_count) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkGetPhysicalDeviceSurfaceFormatsKHR || !out_fmt_space_pairs || !out_count) return -7;
    ZrVkSurfaceFormatKHR buf[64];
    uint32_t n = max_pairs > 64u ? 64u : max_pairs;
    if ((size_t)n * 2u > out_pairs_len) n = (uint32_t)(out_pairs_len / 2u);
    VkResult r = i->vkGetPhysicalDeviceSurfaceFormatsKHR((VkPhysicalDevice)(uintptr_t)phys, surface, &n, buf);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    *out_count = n;
    for (uint32_t k = 0; k < n; ++k) {
        out_fmt_space_pairs[k * 2 + 0] = buf[k].format;
        out_fmt_space_pairs[k * 2 + 1] = buf[k].colorSpace;
    }
    return VK_SUCCESS;
}

int32_t zr_vk_surface_present_modes(uint64_t inst, uint64_t phys, uint64_t surface,
                                    int32_t *out_modes, size_t out_modes_len,
                                    uint32_t max_modes, uint32_t *out_count) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkGetPhysicalDeviceSurfacePresentModesKHR || !out_modes || !out_count) return -7;
    uint32_t n = max_modes;
    if ((size_t)n > out_modes_len) n = (uint32_t)out_modes_len;
    VkResult r = i->vkGetPhysicalDeviceSurfacePresentModesKHR((VkPhysicalDevice)(uintptr_t)phys, surface, &n, out_modes);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    *out_count = n;
    return VK_SUCCESS;
}

int32_t zr_vk_surface_caps(uint64_t inst, uint64_t phys, uint64_t surface,
                           uint32_t *out_13, size_t out_len) {
    ZrVkInstanceObj *i = (ZrVkInstanceObj *)(uintptr_t)inst;
    if (!i || !i->vkGetPhysicalDeviceSurfaceCapabilitiesKHR || !out_13 || out_len < 13u) return -7;
    ZrVkSurfaceCapabilitiesKHR c = {0};
    VkResult r = i->vkGetPhysicalDeviceSurfaceCapabilitiesKHR((VkPhysicalDevice)(uintptr_t)phys, surface, &c);
    if (r != VK_SUCCESS) return r;
    out_13[0] = c.minImageCount; out_13[1] = c.maxImageCount;
    out_13[2] = c.currentExtent.width; out_13[3] = c.currentExtent.height;
    out_13[4] = c.minImageExtent.width; out_13[5] = c.minImageExtent.height;
    out_13[6] = c.maxImageExtent.width; out_13[7] = c.maxImageExtent.height;
    out_13[8] = c.maxImageArrayLayers; out_13[9] = c.supportedTransforms;
    out_13[10] = c.currentTransform; out_13[11] = c.supportedCompositeAlpha;
    out_13[12] = c.supportedUsageFlags;
    return VK_SUCCESS;
}

int32_t zr_vk_swapchain_create(uint64_t dev, uint64_t surface, uint32_t min_images,
                               int32_t format, int32_t color_space, uint32_t width, uint32_t height,
                               uint32_t usage, uint32_t pre_transform, uint32_t composite_alpha,
                               int32_t present_mode, uint64_t old_swapchain, uint64_t *out_sc) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !d->vkCreateSwapchainKHR || !out_sc) return -7;
    ZrVkSwapchainCreateInfoKHR ci = {
        VK_STYPE_SWAPCHAIN_CREATE_INFO_KHR, NULL, 0, surface, min_images, format, color_space,
        { width, height }, 1, usage, 0, 0, NULL, pre_transform, composite_alpha, present_mode, VK_TRUE, old_swapchain
    };
    return d->vkCreateSwapchainKHR(d->handle, &ci, NULL, out_sc);
}

void zr_vk_swapchain_destroy(uint64_t dev, uint64_t sc) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (d && d->vkDestroySwapchainKHR && sc) d->vkDestroySwapchainKHR(d->handle, sc, NULL);
}

int32_t zr_vk_swapchain_images(uint64_t dev, uint64_t sc,
                               uint64_t *out_images, size_t out_images_len,
                               uint32_t max_images, uint32_t *out_count) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !d->vkGetSwapchainImagesKHR || !out_count) return -7;
    uint32_t n = 0;
    VkResult r = d->vkGetSwapchainImagesKHR(d->handle, sc, &n, NULL);
    if (r < 0) return r;
    if (!out_images || max_images == 0 || out_images_len == 0) { *out_count = n; return VK_SUCCESS; }
    if (n > max_images || n > out_images_len) return -2;
    r = d->vkGetSwapchainImagesKHR(d->handle, sc, &n, out_images);
    *out_count = n;
    return r;
}

int32_t zr_vk_acquire_next_image(uint64_t dev, uint64_t sc, uint64_t timeout_ns, uint64_t sem, uint32_t *out_index) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !d->vkAcquireNextImageKHR || !out_index) return -7;
    return d->vkAcquireNextImageKHR(d->handle, sc, timeout_ns, sem, 0, out_index);
}

int32_t zr_vk_queue_present(uint64_t dev, uint64_t wait_sem, uint64_t sc, uint32_t image_index) {
    ZrVkDeviceObj *d = (ZrVkDeviceObj *)(uintptr_t)dev;
    if (!d || !d->vkQueuePresentKHR) return -7;
    VkNonDispatchable waits[1] = { wait_sem };
    VkNonDispatchable chains[1] = { sc };
    uint32_t idxs[1] = { image_index };
    ZrVkPresentInfoKHR pi = { VK_STYPE_PRESENT_INFO_KHR, NULL, 1, waits, 1, chains, idxs, NULL };
    return d->vkQueuePresentKHR(d->queue, &pi);
}
#endif
