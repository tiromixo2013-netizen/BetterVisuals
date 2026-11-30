#include "sgsr_ai_backend_contract.hpp"

#include <cassert>
#include <memory>

using namespace sgsr_ai;

class FakeBackend final : public IBackend {
public:
    FakeBackend(BackendId id, int priority, bool operators, bool runtime = true)
        : id_(id), priority_(priority), operators_(operators), runtime_(runtime) {}

    BackendId id() const noexcept override { return id_; }

    BackendProbe probe() const override {
        BackendProbe p{};
        p.id = id_;
        p.priority = priority_;
        p.caps.runtimePresent = runtime_;
        p.caps.deviceMatched = true;
        p.caps.supportsInt8 = true;
        p.caps.supportsLumaU8 = true;
        p.caps.supportsRequiredOperators = operators_;
        p.caps.maxWidth = 4096;
        p.caps.maxHeight = 4096;
        return p;
    }

    bool initialize(const BackendRequirements&) override { return true; }
    bool run(const ConstTensorView&, MutableTensorView&, BackendRunInfo&) override { return true; }
    void shutdown() noexcept override {}

private:
    BackendId id_;
    int priority_;
    bool operators_;
    bool runtime_;
};

int main() {
    BackendRegistry registry;
    registry.add(std::unique_ptr<IBackend>(
        new FakeBackend(BackendId::GlesFragmentInference, 10, true)));
    registry.add(std::unique_ptr<IBackend>(
        new FakeBackend(BackendId::QualcommQnnAdreno, 30, true)));
    registry.add(std::unique_ptr<IBackend>(
        new FakeBackend(BackendId::QualcommQnnHexagon, 100, false)));

    BackendRequirements req{};
    req.inputLayout = PixelLayout::LumaU8;
    req.requiresInt8 = true;
    req.minWidth = 1920;
    req.minHeight = 1080;

    BackendProbe selected{};
    IBackend* backend = registry.select(req, &selected);
    assert(backend != nullptr);
    assert(backend->id() == BackendId::QualcommQnnAdreno);
    assert(selected.id == BackendId::QualcommQnnAdreno);

    BackendRegistry empty;
    assert(empty.select(req) == nullptr);
    return 0;
}
