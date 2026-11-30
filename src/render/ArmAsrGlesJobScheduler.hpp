#pragma once

#include "../../third_party/ArmASR/include/host/ffxm_interface.h"

#include <cstddef>
#include <deque>

namespace bv::render {

class ArmAsrGlesJobScheduler final {
public:
    using ExecuteJob = bool (*)(void* userData, const arm::FfxmGpuJobDescription& job);

    static constexpr std::size_t MaxQueuedJobs = 128;

    ArmAsrGlesJobScheduler() = default;
    ArmAsrGlesJobScheduler(ArmAsrGlesJobScheduler const&) = delete;
    ArmAsrGlesJobScheduler& operator=(ArmAsrGlesJobScheduler const&) = delete;

    // Jobs are copied because the FFXM caller may release its description
    // immediately after fpScheduleGpuJob returns.
    bool schedule(const arm::FfxmGpuJobDescription& job);
    bool execute(ExecuteJob executor, void* userData);
    void clear();
    std::size_t pendingCount() const { return m_jobs.size(); }
    bool isExecuting() const { return m_executing; }

private:
    static bool isSupportedJobType(arm::FfxmGpuJobType type);

    std::deque<arm::FfxmGpuJobDescription> m_jobs;
    bool m_executing = false;
};

} // namespace bv::render
