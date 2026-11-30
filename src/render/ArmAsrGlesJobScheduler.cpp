#include "ArmAsrGlesJobScheduler.hpp"

namespace bv::render {

bool ArmAsrGlesJobScheduler::isSupportedJobType(arm::FfxmGpuJobType type) {
    switch (type) {
        case arm::FFXM_GPU_JOB_CLEAR_FLOAT:
        case arm::FFXM_GPU_JOB_COPY:
        case arm::FFXM_GPU_JOB_COMPUTE:
        case arm::FFXM_GPU_JOB_FRAGMENT:
            return true;
        default:
            return false;
    }
}

bool ArmAsrGlesJobScheduler::schedule(
    const arm::FfxmGpuJobDescription& job
) {
    if (m_executing || m_jobs.size() >= MaxQueuedJobs ||
        !isSupportedJobType(job.jobType)) return false;

    // The GLES backend deliberately accepts only job kinds represented by
    // the public FFXM interface. Execution is delegated to the backend runner.
    m_jobs.push_back(job);
    return true;
}

bool ArmAsrGlesJobScheduler::execute(ExecuteJob executor, void* userData) {
    if (m_executing || !executor) return false;
    m_executing = true;

    bool succeeded = true;
    while (!m_jobs.empty()) {
        auto const job = m_jobs.front();
        m_jobs.pop_front();

        if (!executor(userData, job)) {
            succeeded = false;
            break;
        }
    }

    // Never replay stale frame jobs after a failed dispatch. The caller must
    // rebuild the next frame's queue from the effect's fresh dispatch.
    m_jobs.clear();
    m_executing = false;
    return succeeded;
}

void ArmAsrGlesJobScheduler::clear() {
    if (!m_executing) m_jobs.clear();
}

} // namespace bv::render
