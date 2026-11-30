#include "ArmAsrGlesJobScheduler.hpp"

namespace bv::render {

bool ArmAsrGlesJobScheduler::schedule(const arm::FfxmGpuJobDescription& job) {
    if (m_executing || m_count >= MaxQueuedJobs) return false;

    auto const tail = (m_head + m_count) % MaxQueuedJobs;
    m_jobs[tail] = job;
    ++m_count;
    return true;
}

bool ArmAsrGlesJobScheduler::execute(Executor executor, void* userData) {
    if (!executor || m_executing) return false;
    m_executing = true;

    bool success = true;
    while (m_count != 0) {
        auto const job = m_jobs[m_head];
        m_head = (m_head + 1) % MaxQueuedJobs;
        --m_count;

        if (!executor(job, userData)) {
            success = false;
            break;
        }
    }

    // Never replay partially submitted work on the next frame.
    m_executing = false;
    clear();
    return success;
}

void ArmAsrGlesJobScheduler::clear() {
    if (m_executing) return;
    m_head = 0;
    m_count = 0;
}

} // namespace bv::render
