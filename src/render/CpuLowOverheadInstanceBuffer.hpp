#pragma once

#include <Geode/cocos/platform/CCGL.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace bv::render {

// Three independently fenced instance streams. Persistent mapping is used only
// when GL_EXT_buffer_storage is present; otherwise each slot is orphaned and
// updated with BufferSubData. A busy slot is skipped rather than blocking.
class CpuLowOverheadInstanceBuffer final {
public:
    static constexpr std::size_t BufferCount = 3;

    bool initialize(std::size_t maxInstances);
    bool beginFrame();
    bool upload(void const* data, std::size_t bytes);
    void endFrame();
    void reset();
    void abandonContext();

    GLuint currentBuffer() const { return m_buffers[m_current]; }
    std::size_t capacityBytes() const { return m_capacityBytes; }
    void* mappedData() const { return m_persistent ? m_mapped[m_current] : nullptr; }
    bool usesPersistentMapping() const { return m_persistent; }
    bool ready() const { return m_ready; }

private:
    using Fence = void*;
    std::array<GLuint, BufferCount> m_buffers{};
    std::array<Fence, BufferCount> m_fences{};
    std::array<void*, BufferCount> m_mapped{};
    std::size_t m_capacityBytes = 0;
    std::size_t m_current = 0;
    bool m_persistent = false;
    bool m_ready = false;
};

} // namespace bv::render
