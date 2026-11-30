#pragma once

#include <host/ffxm_types.h>

#include <cstddef>
#include <deque>
#include <functional>

namespace bv::render {

class ArmAsrGlesJobScheduler final {
public:
    using Executor = bool (*)(const arm::FfxmGpuJobDescription&, void*);

    static constexpr std::size_t MaxQueuedJobs = arm::FFXM_MAX_GPU_JOBS;

    bool schedule(const arm::FfxmGpuJobDescription& job);
    bool execute(Executor executor, void* userData);
    void clear();
    std::size_t size() const { return m_jobs.size(); }
    bool empty() const { return m_jobs.empty(); }
    bool executing() const { return m_executing; }

private:
    std::deque<arm::FfxmGpuJobDescription> m_jobs;
    bool m_executing = false;
};

} // namespace bv::render
