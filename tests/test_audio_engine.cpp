#include <perennis/runtime/audio_engine.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace perennis::runtime;

namespace {

struct MockPluginState {
    float gain         = 2.0f;
    bool  emit_nan     = false;
    bool  emit_huge    = false;
    uint32_t bg_calls  = 0u;
};

int32_t MockCreate(const PerennisHostApi*, const PerennisCreateArgs*, void**) { return PERENNIS_OK; }
void    MockDestroy(void*) {}
int32_t MockActivate(void*, float, uint32_t) { return PERENNIS_OK; }
void    MockDeactivate(void*) {}
void    MockReset(void*) {}

int32_t MockSetParam(void* inst, uint32_t id, float val) {
    auto* s = static_cast<MockPluginState*>(inst);
    if (id == 0u) {
        s->gain = val;
        return PERENNIS_OK;
    }
    return PERENNIS_ERR_INVALID_PARAM;
}

int32_t MockGetParam(void* inst, uint32_t id, float* out) {
    auto* s = static_cast<MockPluginState*>(inst);
    if (id == 0u && out) {
        *out = s->gain;
        return PERENNIS_OK;
    }
    return PERENNIS_ERR_INVALID_PARAM;
}

void MockProcess(void* inst, const PerennisAudioBuffer* audio) {
    auto* s = static_cast<MockPluginState*>(inst);
    for (uint32_t c = 0; c < audio->num_channels; ++c) {
        for (uint32_t i = 0; i < audio->num_frames; ++i) {
            if (s->emit_nan) {
                audio->outputs[c][i] = std::numeric_limits<float>::quiet_NaN();
            } else if (s->emit_huge) {
                audio->outputs[c][i] = 1000.0f;
            } else {
                audio->outputs[c][i] = audio->inputs[c][i] * s->gain;
            }
        }
    }
}

void MockBackground(void* inst) {
    static_cast<MockPluginState*>(inst)->bg_calls++;
}

} // namespace

int main() {
    AudioEngine engine;
    engine.Init(48000.0f, 48u, 4.0f); // 4 ms = 192 samples = 4 blocks

    float in_l[48], in_r[48], out_l[48], out_r[48];
    for (int i = 0; i < 48; ++i) {
        in_l[i] = 0.5f;
        in_r[i] = -0.25f;
    }
    const float* in_ptrs[2]  = {in_l, in_r};
    float*       out_ptrs[2] = {out_l, out_r};

    // 1. No plugin loaded -> clean dry pass-through
    engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
    assert(std::fabs(out_l[0] - 0.5f) < 1e-6f);
    assert(std::fabs(out_r[47] - (-0.25f)) < 1e-6f);

    // 2. Attach plugin -> smooth clickless fade-in from dry (0.5) to wet (1.0)
    MockPluginState        state{};
    PerennisPluginDescriptor desc{};
    desc.abi_version               = PERENNIS_ABI_VERSION;
    desc.struct_size               = sizeof(desc);
    desc.plugin_id                 = "mock.gain";
    desc.name                      = "Mock";
    desc.vtable.create             = &MockCreate;
    desc.vtable.destroy            = &MockDestroy;
    desc.vtable.activate           = &MockActivate;
    desc.vtable.deactivate         = &MockDeactivate;
    desc.vtable.reset              = &MockReset;
    desc.vtable.set_parameter      = &MockSetParam;
    desc.vtable.get_parameter      = &MockGetParam;
    desc.vtable.process            = &MockProcess;
    desc.vtable.process_background = &MockBackground;

    engine.RequestQuiesce();
    assert(engine.IsQuiesced());
    engine.AttachPlugin(&desc, &state);
    assert(engine.State() == AudioEngineState::FadingIn);

    float prev_l = 0.5f;
    for (int blk = 0; blk < 6; ++blk) {
        engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
        for (int i = 0; i < 48; ++i) {
            // Verify monotonic, discontinuity-free ramp!
            assert(out_l[i] >= prev_l - 1e-5f);
            assert(std::fabs(out_l[i] - prev_l) < 0.02f);
            prev_l = out_l[i];
        }
    }
    assert(engine.State() == AudioEngineState::Active);
    assert(std::fabs(out_l[47] - 1.0f) < 1e-5f);

    // 3. Lock-free parameter delivery & background hook
    assert(engine.EnqueueParameter(0u, 3.0f));
    engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
    assert(std::fabs(out_l[0] - 1.5f) < 1e-5f);
    engine.RunBackgroundIfSafe();
    assert(state.bg_calls == 1u);

    // 4. Output safety sanitization (NaN & extreme peak clamping)
    state.emit_nan = true;
    engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
    for (int i = 0; i < 48; ++i) {
        assert(std::isfinite(out_l[i]) && out_l[i] == 0.0f);
    }
    assert(engine.Stats().nan_inf_clamps == 96u);

    state.emit_nan  = false;
    state.emit_huge = true;
    engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
    for (int i = 0; i < 48; ++i) {
        assert(out_l[i] <= 4.0001f);
    }
    assert(engine.Stats().peak_clamps == 96u);
    state.emit_huge = false;

    // 5. Quiesce fades smoothly back to dry and stops calling plugin
    engine.RequestQuiesce();
    int safety = 0;
    while (!engine.IsQuiesced() && safety < 20) {
        engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
        ++safety;
    }
    assert(engine.IsQuiesced());
    engine.ProcessBlock(in_ptrs, out_ptrs, 2u, 48u);
    assert(std::fabs(out_l[47] - 0.5f) < 1e-5f);

    // Background hook must NOT run while quiesced
    engine.RunBackgroundIfSafe();
    assert(state.bg_calls == 1u);

    std::printf("test_audio_engine: PASS\n");
    return 0;
}
