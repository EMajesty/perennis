#include <perennis/runtime/control_mapper.hpp>

#include <cmath>

namespace perennis::runtime {

namespace {

float Clamp01(float x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

float ClampRange(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

} // namespace

HardwareCapabilities GetHardwareProfile(HardwareProfileId id) {
    HardwareCapabilities caps{};
    caps.profile_id = id;
    switch (id) {
        case HardwareProfileId::GenericSeed:
            caps.name             = "GenericSeed";
            caps.knob_count       = 2u;
            caps.toggle_count     = 1u;
            caps.footswitch_count = 2u;
            caps.led_count        = 1u;
            caps.knob_preferred_roles[0] = PERENNIS_ROLE_MIX;
            caps.knob_preferred_roles[1] = PERENNIS_ROLE_LEVEL;
            break;

        case HardwareProfileId::Terrarium:
            caps.name             = "Terrarium";
            caps.knob_count       = 6u;
            caps.toggle_count     = 4u;
            caps.footswitch_count = 2u;
            caps.led_count        = 2u;
            caps.knob_preferred_roles[0] = PERENNIS_ROLE_MIX;
            caps.knob_preferred_roles[1] = PERENNIS_ROLE_TIME;
            caps.knob_preferred_roles[2] = PERENNIS_ROLE_FEEDBACK;
            caps.knob_preferred_roles[3] = PERENNIS_ROLE_TONE;
            caps.knob_preferred_roles[4] = PERENNIS_ROLE_DEPTH;
            caps.knob_preferred_roles[5] = PERENNIS_ROLE_LEVEL;
            break;

        case HardwareProfileId::FunBox:
            caps.name             = "FunBox";
            caps.knob_count       = 6u;
            caps.toggle_count     = 6u;
            caps.footswitch_count = 2u;
            caps.led_count        = 2u;
            caps.knob_preferred_roles[0] = PERENNIS_ROLE_TIME;
            caps.knob_preferred_roles[1] = PERENNIS_ROLE_FEEDBACK;
            caps.knob_preferred_roles[2] = PERENNIS_ROLE_MIX;
            caps.knob_preferred_roles[3] = PERENNIS_ROLE_TONE;
            caps.knob_preferred_roles[4] = PERENNIS_ROLE_DEPTH;
            caps.knob_preferred_roles[5] = PERENNIS_ROLE_LEVEL;
            break;

        case HardwareProfileId::Virtual:
        default:
            caps.name             = "Virtual";
            caps.knob_count       = 8u;
            caps.toggle_count     = 8u;
            caps.footswitch_count = 4u;
            caps.led_count        = 4u;
            break;
    }
    return caps;
}

float MapNormalizedToParam(const PerennisParamDesc& desc, float normalized) {
    const float n = Clamp01(normalized);
    if (desc.type == PERENNIS_PARAM_BOOL || desc.type == PERENNIS_PARAM_TRIGGER) {
        return n >= 0.5f ? 1.0f : 0.0f;
    }
    if (desc.type == PERENNIS_PARAM_ENUM && desc.enum_count > 1u) {
        const float scaled = n * static_cast<float>(desc.enum_count - 1u);
        return std::floor(scaled + 0.5f);
    }

    const float lo = desc.min_value;
    const float hi = desc.max_value;
    if (hi <= lo) {
        return lo;
    }

    float val = lo;
    switch (desc.curve) {
        case PERENNIS_CURVE_LOG:
            if (lo > 0.0f && hi > lo) {
                val = lo * std::pow(hi / lo, n);
            } else {
                val = lo + (hi - lo) * (n * n);
            }
            break;
        case PERENNIS_CURVE_EXP:
            val = lo + (hi - lo) * std::pow(n, 2.5f);
            break;
        case PERENNIS_CURVE_BIPOLAR: {
            const float mid = 0.5f * (lo + hi);
            const float s   = (n - 0.5f) * 2.0f; // [-1, 1]
            // Gentle center deadband around noon
            if (std::fabs(s) < 0.03f) {
                val = mid;
            } else {
                val = mid + 0.5f * (hi - lo) * s;
            }
            break;
        }
        case PERENNIS_CURVE_LINEAR:
        default:
            val = lo + (hi - lo) * n;
            break;
    }

    if (desc.step > 0.0f) {
        val = lo + std::floor((val - lo) / desc.step + 0.5f) * desc.step;
    }
    return ClampRange(val, lo, hi);
}

float MapParamToNormalized(const PerennisParamDesc& desc, float value) {
    if (desc.type == PERENNIS_PARAM_BOOL || desc.type == PERENNIS_PARAM_TRIGGER) {
        return value >= 0.5f ? 1.0f : 0.0f;
    }
    if (desc.type == PERENNIS_PARAM_ENUM && desc.enum_count > 1u) {
        return Clamp01(value / static_cast<float>(desc.enum_count - 1u));
    }
    const float lo = desc.min_value;
    const float hi = desc.max_value;
    if (hi <= lo) {
        return 0.0f;
    }
    const float v = ClampRange(value, lo, hi);
    switch (desc.curve) {
        case PERENNIS_CURVE_LOG:
            if (lo > 0.0f && hi > lo) {
                return Clamp01(std::log(v / lo) / std::log(hi / lo));
            }
            return Clamp01(std::sqrt((v - lo) / (hi - lo)));
        case PERENNIS_CURVE_EXP:
            return Clamp01(std::pow((v - lo) / (hi - lo), 1.0f / 2.5f));
        case PERENNIS_CURVE_BIPOLAR:
        case PERENNIS_CURVE_LINEAR:
        default:
            return Clamp01((v - lo) / (hi - lo));
    }
}

void ControlMapper::ConfigureHardware(const HardwareCapabilities& caps) {
    hw_ = caps;
    if (hw_.knob_count > kMaxPhysicalKnobs) {
        hw_.knob_count = kMaxPhysicalKnobs;
    }
    if (hw_.toggle_count > kMaxPhysicalToggles) {
        hw_.toggle_count = kMaxPhysicalToggles;
    }
}

void ControlMapper::ClearBindings() {
    desc_ = nullptr;
    for (size_t i = 0; i < kMaxPhysicalKnobs; ++i) {
        knob_bindings_[i] = ControlBinding{};
    }
    for (size_t i = 0; i < kMaxPhysicalToggles; ++i) {
        toggle_bindings_[i] = ControlBinding{};
    }
    for (size_t i = 0; i < PERENNIS_MAX_PARAMS; ++i) {
        param_values_[i] = 0.0f;
    }
}

void ControlMapper::BindPlugin(const PerennisPluginDescriptor* desc, bool enable_pickup) {
    ClearBindings();
    if (!desc || desc->param_count == 0u || !desc->params) {
        return;
    }
    desc_ = desc;

    bool param_claimed[PERENNIS_MAX_PARAMS]{};
    const uint32_t count = desc->param_count > PERENNIS_MAX_PARAMS ? PERENNIS_MAX_PARAMS : desc->param_count;

    for (uint32_t i = 0; i < count; ++i) {
        param_values_[i] = desc->params[i].default_value;
    }

    // Pass 1: Bind continuous FLOAT parameters to physical knobs using preferred role hints first
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        const uint32_t preferred_role = hw_.knob_preferred_roles[k];
        if (preferred_role == PERENNIS_ROLE_GENERIC) {
            continue;
        }
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u) {
                continue;
            }
            if (pd.type == PERENNIS_PARAM_FLOAT && pd.role == preferred_role) {
                param_claimed[p]                  = true;
                knob_bindings_[k].bound           = true;
                knob_bindings_[k].param_index     = p;
                knob_bindings_[k].param_id        = pd.id;
                knob_bindings_[k].stored_norm     = MapParamToNormalized(pd, pd.default_value);
                knob_bindings_[k].pickup_locked   = enable_pickup;
                knob_bindings_[k].last_physical   = -1.0f;
                break;
            }
        }
    }

    // Pass 2: Bind remaining primary FLOAT parameters sequentially to unbound knobs
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_bindings_[k].bound) {
            continue;
        }
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u) {
                continue;
            }
            if (pd.type == PERENNIS_PARAM_FLOAT) {
                param_claimed[p]                  = true;
                knob_bindings_[k].bound           = true;
                knob_bindings_[k].param_index     = p;
                knob_bindings_[k].param_id        = pd.id;
                knob_bindings_[k].stored_norm     = MapParamToNormalized(pd, pd.default_value);
                knob_bindings_[k].pickup_locked   = enable_pickup;
                knob_bindings_[k].last_physical   = -1.0f;
                break;
            }
        }
    }

    // Pass 3: Bind BOOL / ENUM / TRIGGER parameters to physical toggles
    for (uint8_t t = 0; t < hw_.toggle_count; ++t) {
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u) {
                continue;
            }
            if (pd.type == PERENNIS_PARAM_BOOL ||
                pd.type == PERENNIS_PARAM_ENUM ||
                pd.type == PERENNIS_PARAM_TRIGGER) {
                param_claimed[p]                  = true;
                toggle_bindings_[t].bound         = true;
                toggle_bindings_[t].param_index   = p;
                toggle_bindings_[t].param_id      = pd.id;
                toggle_bindings_[t].stored_norm   = MapParamToNormalized(pd, pd.default_value);
                toggle_bindings_[t].pickup_locked = false;
                toggle_bindings_[t].last_physical = -1.0f;
                break;
            }
        }
    }

    // Pass 4: If any knobs are still free and an ENUM param wasn't bound to a toggle, bind it to a knob
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_bindings_[k].bound) {
            continue;
        }
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if (pd.type == PERENNIS_PARAM_ENUM && (pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) == 0u) {
                param_claimed[p]                  = true;
                knob_bindings_[k].bound           = true;
                knob_bindings_[k].param_index     = p;
                knob_bindings_[k].param_id        = pd.id;
                knob_bindings_[k].stored_norm     = MapParamToNormalized(pd, pd.default_value);
                knob_bindings_[k].pickup_locked   = enable_pickup;
                knob_bindings_[k].last_physical   = -1.0f;
                break;
            }
        }
    }
}

bool ControlMapper::UpdateKnob(uint8_t knob_index, float normalized, ControlEvent& out_event) {
    if (!desc_ || knob_index >= hw_.knob_count) {
        return false;
    }
    ControlBinding& b = knob_bindings_[knob_index];
    if (!b.bound) {
        return false;
    }

    const float n             = Clamp01(normalized);
    bool        just_unlocked = false;
    if (b.pickup_locked) {
        const bool close_enough = std::fabs(n - b.stored_norm) <= pickup_threshold_;
        const bool crossed      = b.last_physical >= 0.0f &&
                                  ((b.last_physical < b.stored_norm && n >= b.stored_norm) ||
                                   (b.last_physical > b.stored_norm && n <= b.stored_norm));
        b.last_physical = n;
        if (!close_enough && !crossed) {
            return false;
        }
        b.pickup_locked = false;
        just_unlocked   = true;
    }

    if (!just_unlocked && b.last_physical >= 0.0f && std::fabs(n - b.last_physical) < 0.001f) {
        return false;
    }
    b.last_physical = n;

    const PerennisParamDesc& pd  = desc_->params[b.param_index];
    const float              val = MapNormalizedToParam(pd, n);
    b.stored_norm                = n;
    param_values_[b.param_index] = val;

    out_event.param_id = pd.id;
    out_event.value    = val;
    return true;
}

bool ControlMapper::UpdateToggle(uint8_t toggle_index, uint32_t state, ControlEvent& out_event) {
    if (!desc_ || toggle_index >= hw_.toggle_count) {
        return false;
    }
    ControlBinding& b = toggle_bindings_[toggle_index];
    if (!b.bound) {
        return false;
    }
    const PerennisParamDesc& pd = desc_->params[b.param_index];

    float val = 0.0f;
    if (pd.type == PERENNIS_PARAM_ENUM && pd.enum_count > 0u) {
        val = static_cast<float>(state % pd.enum_count);
    } else {
        val = (state != 0u) ? 1.0f : 0.0f;
    }

    if (b.last_physical >= 0.0f && std::fabs(val - param_values_[b.param_index]) < 0.001f) {
        return false;
    }
    b.last_physical              = val;
    param_values_[b.param_index] = val;

    out_event.param_id = pd.id;
    out_event.value    = val;
    return true;
}

bool ControlMapper::TriggerSwitch(uint8_t switch_index, ControlEvent& out_event) {
    if (!desc_ || switch_index >= hw_.toggle_count) {
        return false;
    }
    ControlBinding& b = toggle_bindings_[switch_index];
    if (!b.bound) {
        return false;
    }
    const PerennisParamDesc& pd = desc_->params[b.param_index];
    float val = 1.0f;
    if (pd.type == PERENNIS_PARAM_BOOL) {
        val = param_values_[b.param_index] >= 0.5f ? 0.0f : 1.0f;
    } else if (pd.type == PERENNIS_PARAM_ENUM && pd.enum_count > 0u) {
        const uint32_t cur = static_cast<uint32_t>(param_values_[b.param_index] + 0.5f);
        val                = static_cast<float>((cur + 1u) % pd.enum_count);
    }
    param_values_[b.param_index] = val;
    out_event.param_id           = pd.id;
    out_event.value              = val;
    return true;
}

bool ControlMapper::SetParameterValueDirect(uint32_t param_id, float value) {
    uint32_t idx = 0u;
    const PerennisParamDesc* pd = FindParamById(param_id, &idx);
    if (!pd) {
        return false;
    }
    const float clamped = ClampRange(value, pd->min_value, pd->max_value);
    param_values_[idx]  = clamped;

    const float norm = MapParamToNormalized(*pd, clamped);
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_bindings_[k].bound && knob_bindings_[k].param_id == param_id) {
            knob_bindings_[k].stored_norm   = norm;
            knob_bindings_[k].pickup_locked = true;
        }
    }
    return true;
}

const ControlBinding* ControlMapper::KnobBinding(uint8_t knob_index) const {
    return knob_index < hw_.knob_count ? &knob_bindings_[knob_index] : nullptr;
}

const ControlBinding* ControlMapper::ToggleBinding(uint8_t toggle_index) const {
    return toggle_index < hw_.toggle_count ? &toggle_bindings_[toggle_index] : nullptr;
}

size_t ControlMapper::BoundKnobCount() const {
    size_t n = 0u;
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_bindings_[k].bound) {
            ++n;
        }
    }
    return n;
}

size_t ControlMapper::BoundToggleCount() const {
    size_t n = 0u;
    for (uint8_t t = 0; t < hw_.toggle_count; ++t) {
        if (toggle_bindings_[t].bound) {
            ++n;
        }
    }
    return n;
}

float ControlMapper::CurrentValue(uint32_t param_id) const {
    uint32_t idx = 0u;
    if (!FindParamById(param_id, &idx)) {
        return 0.0f;
    }
    return param_values_[idx];
}

const PerennisParamDesc* ControlMapper::FindParamById(uint32_t param_id, uint32_t* out_idx) const {
    if (!desc_ || !desc_->params) {
        return nullptr;
    }
    const uint32_t count = desc_->param_count > PERENNIS_MAX_PARAMS ? PERENNIS_MAX_PARAMS : desc_->param_count;
    for (uint32_t i = 0; i < count; ++i) {
        if (desc_->params[i].id == param_id) {
            if (out_idx) {
                *out_idx = i;
            }
            return &desc_->params[i];
        }
    }
    return nullptr;
}

} // namespace perennis::runtime
