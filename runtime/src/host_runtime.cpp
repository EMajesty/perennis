#include <perennis/runtime/host_runtime.hpp>

namespace perennis::runtime {

void HostRuntime::Init(const Config& cfg, IStorage* storage) {
    cfg_                   = cfg;
    storage_               = storage;
    active_index_          = -1;
    last_load_error_       = LoadError::Ok;
    last_validation_error_ = ValidationError::Ok;

    engine_.Init(cfg_.sample_rate, cfg_.block_size, 8.0f);
    loader_.Init(cfg_.loader_cfg);
    controls_.ConfigureHardware(GetHardwareProfile(cfg_.hw_profile));
    controls_.ClearBindings();
    index_.Clear();
}

StorageStatus HostRuntime::RescanEffects() {
    if (!storage_) {
        return StorageStatus::NotMounted;
    }
    return index_.Scan(*storage_, cfg_.effects_dir, cfg_.loader_cfg.limits);
}

void HostRuntime::WaitUntilQuiesced(QuiesceWaitFn wait_fn, void* wait_ctx) {
    engine_.RequestQuiesce();
    uint32_t guard = 0u;
    while (!engine_.IsQuiesced() && guard < 100000u) {
        if (wait_fn) {
            wait_fn(wait_ctx);
        }
        ++guard;
    }
}

LoadError HostRuntime::SwitchToIndex(size_t index,
                                     QuiesceWaitFn wait_fn,
                                     void* wait_ctx,
                                     ValidationError* out_verr) {
    if (out_verr) {
        *out_verr = ValidationError::Ok;
    }
    if (!storage_) {
        last_load_error_ = LoadError::StorageError;
        return last_load_error_;
    }
    const EffectIndexEntry* entry = index_.At(index);
    if (!entry) {
        last_load_error_ = LoadError::StorageError;
        return last_load_error_;
    }

    WaitUntilQuiesced(wait_fn, wait_ctx);
    engine_.DetachPlugin();
    controls_.ClearBindings();
    active_index_ = -1;

    ValidationError verr = ValidationError::Ok;
    LoadError       err  = loader_.LoadFromStorage(
        *storage_, entry->path, cfg_.sample_rate, cfg_.block_size, cfg_.num_channels, &verr);

    last_load_error_       = err;
    last_validation_error_ = verr;
    if (out_verr) {
        *out_verr = verr;
    }

    if (err != LoadError::Ok) {
        // Recover cleanly in dry bypass state
        engine_.DetachPlugin();
        controls_.ClearBindings();
        return err;
    }

    const LoadedPlugin& cur = loader_.Current();
    controls_.BindPlugin(cur.descriptor, true);
    engine_.AttachPlugin(cur.descriptor, cur.instance);
    active_index_ = static_cast<int32_t>(index);
    return LoadError::Ok;
}

LoadError HostRuntime::SwitchNext(QuiesceWaitFn wait_fn, void* wait_ctx) {
    if (index_.Count() == 0u) {
        return LoadError::StorageError;
    }
    const size_t next = (active_index_ < 0)
                            ? 0u
                            : (static_cast<size_t>(active_index_) + 1u) % index_.Count();
    return SwitchToIndex(next, wait_fn, wait_ctx);
}

LoadError HostRuntime::SwitchPrev(QuiesceWaitFn wait_fn, void* wait_ctx) {
    if (index_.Count() == 0u) {
        return LoadError::StorageError;
    }
    const size_t prev = (active_index_ <= 0)
                            ? (index_.Count() - 1u)
                            : static_cast<size_t>(active_index_ - 1);
    return SwitchToIndex(prev, wait_fn, wait_ctx);
}

LoadError HostRuntime::SwitchToDirectDescriptor(const PerennisPluginDescriptor* desc,
                                                QuiesceWaitFn wait_fn,
                                                void* wait_ctx,
                                                ValidationError* out_verr) {
    WaitUntilQuiesced(wait_fn, wait_ctx);
    engine_.DetachPlugin();
    controls_.ClearBindings();
    active_index_ = -1;

    ValidationError verr = ValidationError::Ok;
    LoadError       err  = loader_.LoadDirectDescriptor(
        desc, cfg_.sample_rate, cfg_.block_size, cfg_.num_channels, &verr);
    last_load_error_       = err;
    last_validation_error_ = verr;
    if (out_verr) {
        *out_verr = verr;
    }
    if (err != LoadError::Ok) {
        engine_.DetachPlugin();
        return err;
    }

    const LoadedPlugin& cur = loader_.Current();
    controls_.BindPlugin(cur.descriptor, true);
    engine_.AttachPlugin(cur.descriptor, cur.instance);
    return LoadError::Ok;
}

void HostRuntime::UnloadCurrent(QuiesceWaitFn wait_fn, void* wait_ctx) {
    WaitUntilQuiesced(wait_fn, wait_ctx);
    engine_.DetachPlugin();
    loader_.Unload();
    controls_.ClearBindings();
    active_index_ = -1;
}

void HostRuntime::OnKnobChanged(uint8_t knob_index, float normalized) {
    ControlEvent ev{};
    if (controls_.UpdateKnob(knob_index, normalized, ev)) {
        engine_.EnqueueParameter(ev.param_id, ev.value);
    }
}

void HostRuntime::OnToggleChanged(uint8_t toggle_index, uint32_t state) {
    ControlEvent ev{};
    if (controls_.UpdateToggle(toggle_index, state, ev)) {
        engine_.EnqueueParameter(ev.param_id, ev.value);
    }
}

void HostRuntime::OnBypassToggled() {
    engine_.SetBypass(!engine_.IsBypassed());
}

void HostRuntime::SetBypass(bool bypassed) {
    engine_.SetBypass(bypassed);
}

bool HostRuntime::SetParameterDirect(uint32_t param_id, float value) {
    if (!controls_.SetParameterValueDirect(param_id, value)) {
        return false;
    }
    return engine_.EnqueueParameter(param_id, controls_.CurrentValue(param_id));
}

void HostRuntime::ProcessBackground() {
    engine_.RunBackgroundIfSafe();
}

} // namespace perennis::runtime
