#pragma once

// SGSR AI portable backend contract.
// This is an integration boundary only: vendor adapters must provide real
// runtime/device probes before they may be selected.

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgsr_ai {

enum class BackendId : uint8_t {
    QualcommHexagonV66Hvx,
    QualcommQnnHexagon,
    QualcommQnnAdreno,
    MediaTekNeuroPilotNpu,
    ArmEthosNpu,
    SamsungExynosEnn,
    VulkanCompute,
    GlesFragment,
    CpuReference
};

enum class PixelLayout : uint8_t {
    LumaU8,
    Rgb888,
    Rgba8888,
    Unknown
};

struct ConstTensorView {
    const void* data = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t channels = 0;
    uint32_t rowStrideBytes = 0;
    PixelLayout layout = PixelLayout::Unknown;
};

struct MutableTensorView {
    void* data = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t channels = 0;
    uint32_t rowStrideBytes = 0;
    PixelLayout layout = PixelLayout::Unknown;
};

struct BackendRequirements {
    PixelLayout inputLayout = PixelLayout::LumaU8;
    bool requiresInt8 = true;
    bool requiresExternalMemoryImport = false;
    uint32_t minWidth = 1;
    uint32_t minHeight = 1;
};

struct BackendCapabilities {
    bool runtimePresent = false;
    bool deviceMatched = false;
    bool supportsInt8 = false;
    bool supportsLumaU8 = false;
    bool supportsExternalMemory = false;
    bool supportsRequiredOperators = false;
    uint32_t maxWidth = 0;
    uint32_t maxHeight = 0;
    uint32_t alignmentBytes = 1;
};

struct BackendProbe {
    BackendId id = BackendId::CpuReference;
    BackendCapabilities caps{};
    int priority = 0;
};

struct BackendRunInfo {
    BackendId selected = BackendId::CpuReference;
    uint64_t executionCount = 0;
    bool cpuInferenceFallback = false;
    bool outputValid = false;
};

// Implementations must be thin adapters over the real vendor runtime.
// probe() must query the current device/runtime; it must not infer support
// from the SoC name alone. run() must return false on any unsupported op,
// allocation failure, timeout, or runtime error (no silent CPU fallback).
class IBackend {
public:
    virtual ~IBackend() = default;
    virtual BackendId id() const noexcept = 0;
    virtual BackendProbe probe() const = 0;
    virtual bool initialize(const BackendRequirements& requirements) = 0;
    virtual bool run(const ConstTensorView& input, MutableTensorView& output,
                     BackendRunInfo& info) = 0;
    virtual void shutdown() noexcept = 0;
};

// The host application owns adapter lifetimes and registers only adapters
// actually compiled into the build. Keep vendor headers out of the SGSR core.
class BackendRegistry {
public:
    void add(std::unique_ptr<IBackend> backend) {
        if (backend) backends_.push_back(std::move(backend));
    }

    IBackend* select(const BackendRequirements& req,
                     BackendProbe* selectedProbe = nullptr) const {
        IBackend* best = nullptr;
        BackendProbe bestProbe{};
        for (const auto& backend : backends_) {
            if (!backend) continue;
            const BackendProbe p = backend->probe();
            if (p.id != backend->id()) continue;
            const auto& c = p.caps;
            if (!c.runtimePresent || !c.deviceMatched ||
                !c.supportsRequiredOperators ||
                (req.requiresInt8 && !c.supportsInt8) ||
                (req.inputLayout == PixelLayout::LumaU8 && !c.supportsLumaU8) ||
                (req.requiresExternalMemoryImport && !c.supportsExternalMemory) ||
                c.maxWidth < req.minWidth || c.maxHeight < req.minHeight) {
                continue;
            }
            if (!best || p.priority > bestProbe.priority) {
                best = backend.get();
                bestProbe = p;
            }
        }
        if (best && selectedProbe) *selectedProbe = bestProbe;
        return best;
    }

private:
    std::vector<std::unique_ptr<IBackend>> backends_;
};

} // namespace sgsr_ai
