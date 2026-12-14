#pragma once

#include <host/ffxm_types.h>

#include <array>
#include <cstddef>

namespace bv::render {

// Fixed-capacity FIFO for per-frame FFXM jobs. The queue is deliberately
// allocation-free: dispatch can enqueue up to FFXM_MAX_GPU_JOBS without
// growing a deque or allocating memory on the render thread.
class ArmAsrGlesJobScheduler final {
public:
    using Executor = bool (*)(const arm::FfxmGpuJobDescription&, void*);

    static constexpr std::size_t MaxQueuedJobs = FFXM_MAX_GPU_JOBS;

    bool schedule(const arm::FfxmGpuJobDescription& job);
    bool execute(Executor executor, void* userData);
    void clear();

    std::size_t size() const { return m_count; }
    bool empty() const { return m_count == 0; }
    bool executing() const { return m_executing; }

private:
    std::array<arm::FfxmGpuJobDescription, MaxQueuedJobs> m_jobs{};
    std::size_t m_head = 0;
    std::size_t m_count = 0;
    bool m_executing = false;
};

} // namespace bv::render
