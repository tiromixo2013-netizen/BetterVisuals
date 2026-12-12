#include "VulkanImage.hpp"

#include <utility>

namespace bv::render {
namespace {
VkFormatFeatureFlags requiredFormatFeatures(VkImageUsageFlags usage) {
    VkFormatFeatureFlags required = 0;
    if (usage & VK_IMAGE_USAGE_SAMPLED_BIT) required |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (usage & VK_IMAGE_USAGE_STORAGE_BIT) required |= VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    if (usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) required |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    if (usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) required |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) required |= VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if (usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) required |= VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return required;
}

bool findMemoryType(
    VkPhysicalDevice physicalDevice,
    std::uint32_t typeBits,
    VkMemoryPropertyFlags required,
    std::uint32_t& index
) {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memory);
    for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) &&
            (memory.memoryTypes[i].propertyFlags & required) == required) {
            index = i;
            return true;
        }
    }
    return false;
}
} // namespace

VulkanImage::~VulkanImage() { reset(); }

VulkanImage::VulkanImage(VulkanImage&& other) noexcept {
    *this = std::move(other);
}

VulkanImage& VulkanImage::operator=(VulkanImage&& other) noexcept {
    if (this == &other) return *this;
    reset();
    m_device = std::exchange(other.m_device, VK_NULL_HANDLE);
    m_image = std::exchange(other.m_image, VK_NULL_HANDLE);
    m_memory = std::exchange(other.m_memory, VK_NULL_HANDLE);
    m_view = std::exchange(other.m_view, VK_NULL_HANDLE);
    m_format = std::exchange(other.m_format, VK_FORMAT_UNDEFINED);
    m_extent = std::exchange(other.m_extent, VkExtent2D{0, 0});
    return *this;
}

bool VulkanImage::create(
    VkPhysicalDevice physicalDevice,
    VkDevice device,
    VkExtent2D extent,
    VkFormat format,
    VkImageUsageFlags usage,
    VkImageAspectFlags aspect,
    std::string& error
) {
    reset();
    if (!physicalDevice || !device || !extent.width || !extent.height ||
        format == VK_FORMAT_UNDEFINED || !usage || !aspect) {
        error = "Invalid Vulkan image creation arguments";
        return false;
    }

    VkFormatProperties formatProperties{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &formatProperties);
    const auto required = requiredFormatFeatures(usage);
    if ((formatProperties.optimalTilingFeatures & required) != required) {
        error = "Requested Vulkan image format does not support the required optimal-tiling usage";
        return false;
    }

    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = format;
    imageInfo.extent = {extent.width, extent.height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = vkCreateImage(device, &imageInfo, nullptr, &m_image);
    if (result != VK_SUCCESS) {
        error = "vkCreateImage failed: " + std::to_string(result);
        reset();
        return false;
    }

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, m_image, &requirements);
    std::uint32_t memoryType = UINT32_MAX;
    if (!findMemoryType(physicalDevice, requirements.memoryTypeBits,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memoryType) &&
        !findMemoryType(physicalDevice, requirements.memoryTypeBits, 0, memoryType)) {
        error = "No compatible Vulkan memory type for image";
        reset();
        return false;
    }

    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memoryType;
    result = vkAllocateMemory(device, &allocation, nullptr, &m_memory);
    if (result != VK_SUCCESS) {
        error = "vkAllocateMemory for image failed: " + std::to_string(result);
        reset();
        return false;
    }
    result = vkBindImageMemory(device, m_image, m_memory, 0);
    if (result != VK_SUCCESS) {
        error = "vkBindImageMemory failed: " + std::to_string(result);
        reset();
        return false;
    }

    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = m_image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = aspect;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;
    result = vkCreateImageView(device, &viewInfo, nullptr, &m_view);
    if (result != VK_SUCCESS) {
        error = "vkCreateImageView failed: " + std::to_string(result);
        reset();
        return false;
    }

    m_device = device;
    m_format = format;
    m_extent = extent;
    error.clear();
    return true;
}

void VulkanImage::reset() {
    // During create(), m_device is assigned only after the view exists. Keep the
    // local device handle available for partial-construction cleanup instead.
    if (m_device) {
        if (m_view) vkDestroyImageView(m_device, m_view, nullptr);
        if (m_image) vkDestroyImage(m_device, m_image, nullptr);
        if (m_memory) vkFreeMemory(m_device, m_memory, nullptr);
    }
    m_device = VK_NULL_HANDLE;
    m_image = VK_NULL_HANDLE;
    m_memory = VK_NULL_HANDLE;
    m_view = VK_NULL_HANDLE;
    m_format = VK_FORMAT_UNDEFINED;
    m_extent = {0, 0};
}

} // namespace bv::render
