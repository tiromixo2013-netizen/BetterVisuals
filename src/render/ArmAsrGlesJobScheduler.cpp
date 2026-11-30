#include "ArmAsrGlesJobScheduler.hpp"

namespace bv::render {

bool ArmAsrGlesJobScheduler::schedule(const arm::FfxmGpuJobDescription& job) {
    if (m_executing || m_jobs.size() >= MaxQueuedJobs) return false;
    m_jobs.push_back(job);
    return true;
}

bool ArmAsrGlesJobScheduler::execute(Executor executor, void* userData) {
    if (!executor || m_executing) return false;
    m_executing = true;

    bool success = true;
    while (!m_jobs.empty()) {
        auto const job = m_jobs.front();
        m_jobs.pop_front();
        if (!executor(job, userData)) {
            success = false;
            break;
        }
    }

    // Never replay partially submitted work on the next frame.
    m_jobs.clear();
    m_executing = false;
    return success;
}

void ArmAsrGlesJobScheduler::clear() {
    if (!m_executing) m_jobs.clear();
}

} // namespace bv::render
