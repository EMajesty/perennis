#include <perennis/runtime/host_runtime.hpp>

#include <cstring>

namespace perennis::runtime {

namespace {

void CopyId(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0u;
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

} // namespace

void HostRuntime::Init(const Config& cfg, IStorage* storage) {
    cfg_                   = cfg;
    storage_               = storage;
    active_index_          = -1;
    active_plugin_id_[0]   = '\0';
    last_load_error_       = LoadError::Ok;
    last_validation_error_ = ValidationError::Ok;
    status_led_count_      = 0u;
    for (uint32_t i = 0; i < PERENNIS_MAX_STATUS_LEDS; ++i) {
        status_leds_[i] = 0.0f;
    }

    engine_.Init(cfg_.sample_rate,
                 cfg_.block_size,
                 8.0f,
                 cfg_.loader_cfg.platform.get_time_us,
                 cfg_.loader_cfg.platform.user_ctx);
    loader_.Init(cfg_.loader_cfg);
    controls_.ConfigureHardware(GetHardwareProfile(cfg_.hw_profile));
    controls_.ClearBindings();
    footswitches_.Init(cfg_.footswitch_hold_ms);
    index_.Clear();
}

StorageStatus HostRuntime::RescanEffects() {
    if (!storage_) {
        return StorageStatus::NotMounted;
    }
    const StorageStatus st = index_.Scan(*storage_,
                                         cfg_.effects_dir,
                                         cfg_.loader_cfg.limits,
                                         cfg_.loader_cfg.io_staging_buf,
                                         cfg_.loader_cfg.io_staging_len);
    // Reconcile active_index_ against stable active_plugin_id_ so rescanning never leaves stale indices!
    if (active_plugin_id_[0] != '\0') {
        active_index_ = index_.FindById(active_plugin_id_);
    } else {
        active_index_ = -1;
    }
    return st;
}

bool HostRuntime::WaitUntilQuiesced(QuiesceWaitFn wait_fn, void* wait_ctx) {
    engine_.RequestQuiesce();
    const uint32_t max_polls = cfg_.quiesce_max_polls > 0u ? cfg_.quiesce_max_polls : 250u;
    for (uint32_t i = 0u; i < max_polls; ++i) {
        if (engine_.IsQuiesced()) {
            return true;
        }
        if (wait_fn) {
            wait_fn(wait_ctx);
        }
    }
    if (engine_.IsQuiesced()) {
        return true;
    }
    // Timed out while audio callback did not acknowledge quiesce: abort cleanly!
    engine_.CancelQuiesce();
    return false;
}

void HostRuntime::BindActiveControls(const PerennisPluginDescriptor* desc) {
    ControlMappingOverride custom{};
    const ControlMappingOverride* override_ptr = nullptr;
    if (storage_ && storage_->IsMounted() && desc &&
        ControlMappingStore::Load(*storage_, cfg_.mappings_dir, desc->plugin_id, custom) == MappingStoreStatus::Ok) {
        override_ptr = &custom;
    }
    controls_.BindPlugin(desc, true, override_ptr);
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
        last_load_error_ = LoadError::NotFound;
        return last_load_error_;
    }

    if (!WaitUntilQuiesced(wait_fn, wait_ctx)) {
        last_load_error_ = LoadError::QuiesceTimeout;
        return last_load_error_;
    }

    engine_.DetachPlugin();
    controls_.ClearBindings();
    footswitches_.Reset();
    active_index_        = -1;
    active_plugin_id_[0] = '\0';
    status_led_count_    = 0u;

    ValidationError verr = ValidationError::Ok;
    LoadError       err  = loader_.LoadFromStorage(
        *storage_, entry->path, cfg_.sample_rate, cfg_.block_size, cfg_.num_channels, &verr);

    last_load_error_       = err;
    last_validation_error_ = verr;
    if (out_verr) {
        *out_verr = verr;
    }

    if (err != LoadError::Ok) {
        engine_.DetachPlugin();
        controls_.ClearBindings();
        return err;
    }

    const LoadedPlugin& cur = loader_.Current();
    BindActiveControls(cur.descriptor);
    CopyId(active_plugin_id_, sizeof(active_plugin_id_), cur.descriptor->plugin_id);
    active_index_ = static_cast<int32_t>(index);
    engine_.ResetPeakTelemetry();
    engine_.AttachPlugin(cur.descriptor, cur.instance);
    return LoadError::Ok;
}

LoadError HostRuntime::SwitchToId(const char* plugin_id,
                                  QuiesceWaitFn wait_fn,
                                  void* wait_ctx,
                                  ValidationError* out_verr) {
    const int32_t idx = index_.FindById(plugin_id);
    if (idx < 0) {
        last_load_error_ = LoadError::NotFound;
        return last_load_error_;
    }
    return SwitchToIndex(static_cast<size_t>(idx), wait_fn, wait_ctx, out_verr);
}

LoadError HostRuntime::SwitchNext(QuiesceWaitFn wait_fn, void* wait_ctx) {
    if (index_.Count() == 0u) {
        return LoadError::NotFound;
    }
    const size_t next = (active_index_ < 0)
                            ? 0u
                            : (static_cast<size_t>(active_index_) + 1u) % index_.Count();
    return SwitchToIndex(next, wait_fn, wait_ctx);
}

LoadError HostRuntime::SwitchPrev(QuiesceWaitFn wait_fn, void* wait_ctx) {
    if (index_.Count() == 0u) {
        return LoadError::NotFound;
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
    if (out_verr) {
        *out_verr = ValidationError::Ok;
    }
    if (!WaitUntilQuiesced(wait_fn, wait_ctx)) {
        last_load_error_ = LoadError::QuiesceTimeout;
        return last_load_error_;
    }

    engine_.DetachPlugin();
    controls_.ClearBindings();
    footswitches_.Reset();
    active_index_        = -1;
    active_plugin_id_[0] = '\0';
    status_led_count_    = 0u;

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
    BindActiveControls(cur.descriptor);
    CopyId(active_plugin_id_, sizeof(active_plugin_id_), cur.descriptor->plugin_id);
    engine_.ResetPeakTelemetry();
    engine_.AttachPlugin(cur.descriptor, cur.instance);
    return LoadError::Ok;
}

LoadError HostRuntime::UnloadCurrent(QuiesceWaitFn wait_fn, void* wait_ctx) {
    if (!WaitUntilQuiesced(wait_fn, wait_ctx)) {
        last_load_error_ = LoadError::QuiesceTimeout;
        return last_load_error_;
    }
    engine_.DetachPlugin();
    loader_.Unload();
    controls_.ClearBindings();
    footswitches_.Reset();
    active_index_        = -1;
    active_plugin_id_[0] = '\0';
    status_led_count_    = 0u;
    for (uint32_t i = 0; i < PERENNIS_MAX_STATUS_LEDS; ++i) {
        status_leds_[i] = 0.0f;
    }
    return LoadError::Ok;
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

void HostRuntime::OnSwitchButtonChanged(uint8_t toggle_index, bool pressed) {
    ControlEvent ev{};
    if (controls_.UpdateSwitchButton(toggle_index, pressed, ev)) {
        engine_.EnqueueParameter(ev.param_id, ev.value);
    }
}

void HostRuntime::OnFootswitches(bool fs1_pressed, bool fs2_pressed, uint32_t now_ms) {
    ActionUpdate events[8]{};
    const uint32_t n = footswitches_.Update(fs1_pressed, fs2_pressed, now_ms, events, 8u);

    const LoadedPlugin& cur = loader_.Current();
    const bool plugin_actions = cur.loaded && DescriptorSupportsActions(cur.descriptor);
    const bool plugin_owns_bypass =
        cur.loaded && cur.descriptor && ((cur.descriptor->flags & PERENNIS_PLUGIN_FLAG_OWNS_BYPASS) != 0u);

    for (uint32_t i = 0; i < n; ++i) {
        const ActionUpdate& e = events[i];
        if (e.action_id == PERENNIS_ACTION_BYPASS_FS) {
            if (plugin_actions && plugin_owns_bypass) {
                engine_.EnqueueAction(e.action_id, e.event_type, e.value);
            } else if (e.event_type == PERENNIS_ACTION_TAP) {
                OnBypassToggled();
            }
        } else if (plugin_actions) {
            engine_.EnqueueAction(e.action_id, e.event_type, e.value);
        }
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

bool HostRuntime::SendAction(uint32_t action_id, uint32_t event_type, float value) {
    return engine_.EnqueueAction(action_id, event_type, value);
}

bool HostRuntime::SetPage(uint8_t page) {
    return controls_.SetPage(page, true);
}

uint8_t HostRuntime::NextPage() {
    return controls_.NextPage(true);
}

bool HostRuntime::RemapKnob(uint8_t knob_index, uint32_t param_id) {
    return controls_.RemapKnob(knob_index, param_id, true);
}

bool HostRuntime::RemapToggle(uint8_t toggle_index, uint32_t param_id) {
    return controls_.RemapToggle(toggle_index, param_id);
}

MappingStoreStatus HostRuntime::SaveControlMapping() {
    if (!storage_) {
        return MappingStoreStatus::NotMounted;
    }
    ControlMappingOverride ov{};
    if (!controls_.ExportOverride(ov)) {
        return MappingStoreStatus::InvalidArg;
    }
    return ControlMappingStore::Save(*storage_, cfg_.mappings_dir, ov);
}

MappingStoreStatus HostRuntime::ResetControlMapping() {
    const LoadedPlugin& cur = loader_.Current();
    if (!cur.loaded || !cur.descriptor) {
        return MappingStoreStatus::InvalidArg;
    }
    MappingStoreStatus st = MappingStoreStatus::Ok;
    if (storage_ && storage_->IsMounted()) {
        st = ControlMappingStore::Delete(*storage_, cfg_.mappings_dir, cur.descriptor->plugin_id);
        if (st == MappingStoreStatus::NotFound) {
            st = MappingStoreStatus::Ok;
        }
    }
    controls_.BindPlugin(cur.descriptor, true, nullptr);
    return st;
}

PresetStatus HostRuntime::SavePreset(uint32_t slot, const char* name) {
    if (!storage_) {
        return PresetStatus::NotMounted;
    }
    const LoadedPlugin& cur = loader_.Current();
    if (!cur.loaded || !cur.descriptor) {
        return PresetStatus::InvalidArg;
    }

    PresetData data{};
    CopyId(data.plugin_id, sizeof(data.plugin_id), cur.descriptor->plugin_id);
    CopyId(data.name, sizeof(data.name), name && name[0] ? name : cur.descriptor->name);
    data.abi_version = cur.descriptor->abi_version;
    data.param_count = cur.descriptor->param_count > PERENNIS_MAX_PARAMS
                           ? PERENNIS_MAX_PARAMS
                           : cur.descriptor->param_count;
    for (uint32_t i = 0; i < data.param_count; ++i) {
        const uint32_t pid       = cur.descriptor->params[i].id;
        data.params[i].param_id  = pid;
        data.params[i].value     = controls_.CurrentValue(pid);
    }
    return PresetStore::Save(*storage_, cfg_.presets_dir, slot, data);
}

PresetStatus HostRuntime::LoadPreset(uint32_t slot) {
    if (!storage_) {
        return PresetStatus::NotMounted;
    }
    const LoadedPlugin& cur = loader_.Current();
    if (!cur.loaded || !cur.descriptor) {
        return PresetStatus::InvalidArg;
    }

    PresetData data{};
    const PresetStatus st = PresetStore::Load(*storage_, cfg_.presets_dir, cur.descriptor->plugin_id, slot, data);
    if (st != PresetStatus::Ok) {
        return st;
    }

    for (uint32_t i = 0; i < data.param_count; ++i) {
        SetParameterDirect(data.params[i].param_id, data.params[i].value);
    }
    return PresetStatus::Ok;
}

PresetStatus HostRuntime::DeletePreset(uint32_t slot) {
    if (!storage_) {
        return PresetStatus::NotMounted;
    }
    const LoadedPlugin& cur = loader_.Current();
    if (!cur.loaded || !cur.descriptor) {
        return PresetStatus::InvalidArg;
    }
    return PresetStore::Delete(*storage_, cfg_.presets_dir, cur.descriptor->plugin_id, slot);
}

PresetStatus HostRuntime::ListPresets(PresetSlotInfo out_slots[kMaxPresetSlots]) {
    if (!storage_) {
        return PresetStatus::NotMounted;
    }
    const LoadedPlugin& cur = loader_.Current();
    if (!cur.loaded || !cur.descriptor) {
        return PresetStatus::InvalidArg;
    }
    return PresetStore::ListSlots(*storage_, cfg_.presets_dir, cur.descriptor->plugin_id, out_slots);
}

void HostRuntime::ProcessBackground() {
    engine_.RunBackgroundIfSafe();
    status_led_count_ = engine_.QueryStatusLeds(status_leds_, PERENNIS_MAX_STATUS_LEDS);
}

} // namespace perennis::runtime
