#pragma once

#include <vulkan/vulkan.h>
#include <string>

namespace bv::render {

// Owns one optimal-tiled 2D Vulkan image, its device-local allocation and view.
// The owner must destroy this object before destroying the VkDevice.
class VulkanImage final {
public:
    VulkanImage() = default;
    ~VulkanImage();
    VulkanImage(VulkanImage const&) = delete;
    VulkanImage& operator=(VulkanImage const&) = delete;
    VulkanImage(VulkanImage&& other) noexcept;
    VulkanImage& operator=(VulkanImage&& other) noexcept;

    bool create(
        VkPhysicalDevice physicalDevice,
        VkDevice device,
        VkExtent2D extent,
        VkFormat format,
        VkImageUsageFlags usage,
        VkImageAspectFlags aspect,
        std::string& error
    );
    void reset();

    VkImage image() const { return m_image; }
    VkDeviceMemory memory() const { return m_memory; }
    VkImageView view() const { return m_view; }
    VkFormat format() const { return m_format; }
    VkExtent2D extent() const { return m_extent; }
    bool valid() const { return m_device && m_image && m_memory && m_view; }

private:
    VkDevice m_device = VK_NULL_HANDLE;
    VkImage m_image = VK_NULL_HANDLE;
    VkDeviceMemory m_memory = VK_NULL_HANDLE;
    VkImageView m_view = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    VkExtent2D m_extent{0, 0};
};

} // namespace bv::render
