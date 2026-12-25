#include <perennis/runtime/control_mapper.hpp>
#include <perennis/runtime/container.hpp>
#include <perennis/runtime/crc32.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace perennis::runtime {

namespace {

constexpr size_t kMapBufSize = 1536u;
alignas(32) uint8_t g_map_io_buf[kMapBufSize];

float Clamp01(float x) {
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

float ClampRange(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

void CopyStr(char* dst, size_t cap, const char* src) {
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

bool BuildMapPath(const char* root, const char* plugin_id, char* out, size_t cap) {
    if (!IsValidPluginId(plugin_id) || !out || cap == 0u) {
        return false;
    }
    const char* r    = (root && root[0] != '\0') ? root : "/MAPPINGS";
    const size_t len = std::strlen(r);
    const bool slash = len > 0u && r[len - 1u] == '/';
    const int n      = std::snprintf(out, cap, slash ? "%s%s.map" : "%s/%s.map", r, plugin_id);
    return n > 0 && static_cast<size_t>(n) < cap;
}

} // namespace

void ControlMappingOverride::Clear() {
    plugin_id[0]  = '\0';
    has_overrides = false;
    for (uint32_t p = 0; p < PERENNIS_MAX_PARAM_PAGES; ++p) {
        for (size_t k = 0; k < kMaxPhysicalKnobs; ++k) {
            knob_param_ids[p][k] = kUnboundParamId;
        }
    }
    for (size_t t = 0; t < kMaxPhysicalToggles; ++t) {
        toggle_param_ids[t] = kUnboundParamId;
    }
}

MappingStoreStatus ControlMappingStore::Save(IStorage& storage,
                                             const char* mappings_root,
                                             const ControlMappingOverride& map) {
    if (!storage.IsMounted()) {
        return MappingStoreStatus::NotMounted;
    }
    if (!IsValidPluginId(map.plugin_id)) {
        return MappingStoreStatus::InvalidArg;
    }
    const char* root = (mappings_root && mappings_root[0] != '\0') ? mappings_root : "/MAPPINGS";
    if (storage.EnsureDir(root) != StorageStatus::Ok) {
        return MappingStoreStatus::IoError;
    }

    char path[kMaxFilePathLen]{};
    if (!BuildMapPath(root, map.plugin_id, path, sizeof(path))) {
        return MappingStoreStatus::InvalidArg;
    }

    char*  buf = reinterpret_cast<char*>(g_map_io_buf);
    size_t pos = 0u;
    auto append = [&](const char* s) -> bool {
        const size_t l = std::strlen(s);
        if (pos + l >= kMapBufSize - 32u) {
            return false;
        }
        std::memcpy(buf + pos, s, l);
        pos += l;
        return true;
    };

    char line[96]{};
    if (!append("perennis_map_v1\n")) {
        return MappingStoreStatus::IoError;
    }
    std::snprintf(line, sizeof(line), "plugin_id=%s\n", map.plugin_id);
    if (!append(line)) {
        return MappingStoreStatus::IoError;
    }

    for (uint32_t p = 0; p < PERENNIS_MAX_PARAM_PAGES; ++p) {
        for (size_t k = 0; k < kMaxPhysicalKnobs; ++k) {
            if (map.knob_param_ids[p][k] != kUnboundParamId) {
                std::snprintf(line, sizeof(line), "knob.%u.%u=%u\n",
                              static_cast<unsigned>(p),
                              static_cast<unsigned>(k),
                              static_cast<unsigned>(map.knob_param_ids[p][k]));
                if (!append(line)) {
                    return MappingStoreStatus::IoError;
                }
            }
        }
    }
    for (size_t t = 0; t < kMaxPhysicalToggles; ++t) {
        if (map.toggle_param_ids[t] != kUnboundParamId) {
            std::snprintf(line, sizeof(line), "toggle.%u=%u\n",
                          static_cast<unsigned>(t),
                          static_cast<unsigned>(map.toggle_param_ids[t]));
            if (!append(line)) {
                return MappingStoreStatus::IoError;
            }
        }
    }

    const uint32_t crc = perennis_crc32(g_map_io_buf, pos);
    std::snprintf(line, sizeof(line), "crc32=%08X\n", static_cast<unsigned>(crc));
    const size_t crc_len = std::strlen(line);
    std::memcpy(buf + pos, line, crc_len);
    pos += crc_len;

    if (storage.OpenFileWrite(path) != StorageStatus::Ok) {
        return MappingStoreStatus::IoError;
    }
    size_t written = 0u;
    const StorageStatus wst = storage.WriteFile(g_map_io_buf, pos, written);
    storage.CloseFile();
    return (wst == StorageStatus::Ok && written == pos) ? MappingStoreStatus::Ok : MappingStoreStatus::IoError;
}

MappingStoreStatus ControlMappingStore::Load(IStorage& storage,
                                             const char* mappings_root,
                                             const char* plugin_id,
                                             ControlMappingOverride& out_map) {
    out_map.Clear();
    if (!storage.IsMounted()) {
        return MappingStoreStatus::NotMounted;
    }
    char path[kMaxFilePathLen]{};
    if (!BuildMapPath(mappings_root, plugin_id, path, sizeof(path))) {
        return MappingStoreStatus::InvalidArg;
    }

    uint32_t file_size = 0u;
    const StorageStatus ost = storage.OpenFileRead(path, file_size);
    if (ost == StorageStatus::NotFound) {
        return MappingStoreStatus::NotFound;
    }
    if (ost != StorageStatus::Ok) {
        return MappingStoreStatus::IoError;
    }
    if (file_size == 0u || file_size >= kMapBufSize) {
        storage.CloseFile();
        return MappingStoreStatus::Corrupted;
    }

    size_t got = 0u;
    const StorageStatus rst = storage.ReadFile(g_map_io_buf, file_size, got);
    storage.CloseFile();
    if (rst != StorageStatus::Ok || got != file_size) {
        return MappingStoreStatus::IoError;
    }
    g_map_io_buf[got] = '\0';

    char* text = reinterpret_cast<char*>(g_map_io_buf);
    if (std::strncmp(text, "perennis_map_v1\n", 16u) != 0) {
        return MappingStoreStatus::Corrupted;
    }
    char* crc_line = std::strstr(text, "\ncrc32=");
    if (!crc_line) {
        return MappingStoreStatus::Corrupted;
    }
    const size_t   payload_len = static_cast<size_t>((crc_line + 1) - text);
    char*          crc_start   = crc_line + 7;
    char*          crc_end     = nullptr;
    const uint32_t stored_crc  = static_cast<uint32_t>(std::strtoul(crc_start, &crc_end, 16));
    if (crc_end != crc_start + 8) {
        return MappingStoreStatus::Corrupted;
    }
    while (*crc_end == '\r' || *crc_end == '\n') {
        ++crc_end;
    }
    if (*crc_end != '\0') {
        return MappingStoreStatus::Corrupted;
    }
    if (stored_crc != perennis_crc32(g_map_io_buf, payload_len)) {
        return MappingStoreStatus::Corrupted;
    }

    char* cur = text + 16u;
    char* end = text + payload_len;
    while (cur < end) {
        char* nl = static_cast<char*>(std::memchr(cur, '\n', static_cast<size_t>(end - cur)));
        if (!nl) {
            break;
        }
        *nl = '\0';

        if (std::strncmp(cur, "plugin_id=", 10u) == 0) {
            CopyStr(out_map.plugin_id, sizeof(out_map.plugin_id), cur + 10u);
        } else if (std::strncmp(cur, "knob.", 5u) == 0) {
            unsigned p = 0u, k = 0u, pid = 0u;
            if (std::sscanf(cur + 5u, "%u.%u=%u", &p, &k, &pid) == 3 &&
                p < PERENNIS_MAX_PARAM_PAGES && k < kMaxPhysicalKnobs) {
                out_map.knob_param_ids[p][k] = pid;
                out_map.has_overrides        = true;
            }
        } else if (std::strncmp(cur, "toggle.", 7u) == 0) {
            unsigned t = 0u, pid = 0u;
            if (std::sscanf(cur + 7u, "%u=%u", &t, &pid) == 2 && t < kMaxPhysicalToggles) {
                out_map.toggle_param_ids[t] = pid;
                out_map.has_overrides       = true;
            }
        }
        cur = nl + 1;
    }

    if (std::strcmp(out_map.plugin_id, plugin_id) != 0) {
        out_map.Clear();
        return MappingStoreStatus::Corrupted;
    }
    return MappingStoreStatus::Ok;
}

MappingStoreStatus ControlMappingStore::Delete(IStorage& storage,
                                               const char* mappings_root,
                                               const char* plugin_id) {
    if (!storage.IsMounted()) {
        return MappingStoreStatus::NotMounted;
    }
    char path[kMaxFilePathLen]{};
    if (!BuildMapPath(mappings_root, plugin_id, path, sizeof(path))) {
        return MappingStoreStatus::InvalidArg;
    }
    const StorageStatus st = storage.DeleteFile(path);
    if (st == StorageStatus::NotFound) {
        return MappingStoreStatus::NotFound;
    }
    return st == StorageStatus::Ok ? MappingStoreStatus::Ok : MappingStoreStatus::IoError;
}

HardwareCapabilities GetHardwareProfile(HardwareProfileId id) {
    HardwareCapabilities caps{};
    caps.profile_id = id;
    switch (id) {
        case HardwareProfileId::GenericSeed:
            caps.name                    = "GenericSeed";
            caps.knob_count              = 2u;
            caps.toggle_count            = 1u;
            caps.footswitch_count        = 2u;
            caps.led_count               = 1u;
            caps.knob_preferred_roles[0] = PERENNIS_ROLE_MIX;
            caps.knob_preferred_roles[1] = PERENNIS_ROLE_LEVEL;
            break;

        case HardwareProfileId::Terrarium:
            caps.name                    = "Terrarium";
            caps.knob_count              = 6u;
            caps.toggle_count            = 4u;
            caps.footswitch_count        = 2u;
            caps.led_count               = 2u;
            caps.knob_preferred_roles[0] = PERENNIS_ROLE_MIX;
            caps.knob_preferred_roles[1] = PERENNIS_ROLE_TIME;
            caps.knob_preferred_roles[2] = PERENNIS_ROLE_FEEDBACK;
            caps.knob_preferred_roles[3] = PERENNIS_ROLE_TONE;
            caps.knob_preferred_roles[4] = PERENNIS_ROLE_DEPTH;
            caps.knob_preferred_roles[5] = PERENNIS_ROLE_LEVEL;
            break;

        case HardwareProfileId::FunBox:
            caps.name                    = "FunBox";
            caps.knob_count              = 6u;
            caps.toggle_count            = 6u;
            caps.footswitch_count        = 2u;
            caps.led_count               = 2u;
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
            const float s   = (n - 0.5f) * 2.0f;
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
    desc_        = nullptr;
    page_count_  = 1u;
    active_page_ = 0u;
    for (uint32_t p = 0; p < PERENNIS_MAX_PARAM_PAGES; ++p) {
        for (size_t k = 0; k < kMaxPhysicalKnobs; ++k) {
            knob_pages_[p][k] = ControlBinding{};
        }
    }
    for (size_t t = 0; t < kMaxPhysicalToggles; ++t) {
        toggle_bindings_[t]     = ControlBinding{};
        switch_prev_pressed_[t] = false;
    }
    for (size_t i = 0; i < PERENNIS_MAX_PARAMS; ++i) {
        param_values_[i] = 0.0f;
    }
}

void ControlMapper::BindPageSlot(uint8_t page, uint8_t knob, uint32_t param_idx, bool enable_pickup) {
    const PerennisParamDesc& pd = desc_->params[param_idx];
    ControlBinding&          b  = knob_pages_[page][knob];
    b.bound                     = true;
    b.param_index               = param_idx;
    b.param_id                  = pd.id;
    b.stored_norm               = MapParamToNormalized(pd, param_values_[param_idx]);
    b.pickup_locked             = enable_pickup;
    b.last_physical             = -1.0f;
}

void ControlMapper::BindPlugin(const PerennisPluginDescriptor* desc,
                               bool enable_pickup,
                               const ControlMappingOverride* custom_override) {
    ClearBindings();
    if (!desc || desc->param_count == 0u || !desc->params) {
        return;
    }
    desc_ = desc;

    bool           param_claimed[PERENNIS_MAX_PARAMS]{};
    const uint32_t count = desc->param_count > PERENNIS_MAX_PARAMS ? PERENNIS_MAX_PARAMS : desc->param_count;

    for (uint32_t i = 0; i < count; ++i) {
        param_values_[i] = desc->params[i].default_value;
    }

    uint8_t max_page_used = 0u;

    // Pass 0: Apply persistent per-effect custom control mapping overrides if present
    if (custom_override && custom_override->has_overrides &&
        std::strcmp(custom_override->plugin_id, desc->plugin_id) == 0) {
        for (uint8_t pg = 0; pg < PERENNIS_MAX_PARAM_PAGES; ++pg) {
            for (uint8_t k = 0; k < hw_.knob_count; ++k) {
                const uint32_t pid = custom_override->knob_param_ids[pg][k];
                if (pid == kUnboundParamId) {
                    continue;
                }
                uint32_t pidx = 0u;
                if (FindParamById(pid, &pidx) && !param_claimed[pidx]) {
                    param_claimed[pidx] = true;
                    BindPageSlot(pg, k, pidx, enable_pickup);
                    if (pg > max_page_used) {
                        max_page_used = pg;
                    }
                }
            }
        }
        for (uint8_t t = 0; t < hw_.toggle_count; ++t) {
            const uint32_t pid = custom_override->toggle_param_ids[t];
            if (pid == kUnboundParamId) {
                continue;
            }
            uint32_t pidx = 0u;
            if (FindParamById(pid, &pidx) && !param_claimed[pidx]) {
                param_claimed[pidx]               = true;
                const PerennisParamDesc& pd       = desc->params[pidx];
                toggle_bindings_[t].bound         = true;
                toggle_bindings_[t].param_index   = pidx;
                toggle_bindings_[t].param_id      = pd.id;
                toggle_bindings_[t].stored_norm   = MapParamToNormalized(pd, param_values_[pidx]);
                toggle_bindings_[t].pickup_locked = false;
                toggle_bindings_[t].last_physical = -1.0f;
            }
        }
    }

    // Pass 1: Bind page-0 continuous FLOAT parameters using preferred semantic roles
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_pages_[0][k].bound) {
            continue;
        }
        const uint32_t preferred_role = hw_.knob_preferred_roles[k];
        if (preferred_role == PERENNIS_ROLE_GENERIC) {
            continue;
        }
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u || PERENNIS_PARAM_GET_PAGE(pd.flags) != 0u) {
                continue;
            }
            if (pd.type == PERENNIS_PARAM_FLOAT && pd.role == preferred_role) {
                param_claimed[p] = true;
                BindPageSlot(0u, k, p, enable_pickup);
                break;
            }
        }
    }

    // Pass 2: Place remaining FLOAT parameters onto their hinted page or auto-paginated overflow pages
    if (hw_.knob_count > 0u) {
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u || pd.type != PERENNIS_PARAM_FLOAT) {
                continue;
            }
            uint8_t start_page = static_cast<uint8_t>(PERENNIS_PARAM_GET_PAGE(pd.flags));
            if (start_page >= PERENNIS_MAX_PARAM_PAGES) {
                start_page = 0u;
            }
            bool placed = false;
            for (uint8_t pg = start_page; pg < PERENNIS_MAX_PARAM_PAGES && !placed; ++pg) {
                for (uint8_t k = 0; k < hw_.knob_count; ++k) {
                    if (!knob_pages_[pg][k].bound) {
                        param_claimed[p] = true;
                        BindPageSlot(pg, k, p, enable_pickup);
                        if (pg > max_page_used) {
                            max_page_used = pg;
                        }
                        placed = true;
                        break;
                    }
                }
            }
        }
    }

    // Pass 3: Bind BOOL / ENUM / TRIGGER parameters to physical toggles
    for (uint8_t t = 0; t < hw_.toggle_count; ++t) {
        if (toggle_bindings_[t].bound) {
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
            if (pd.type == PERENNIS_PARAM_BOOL ||
                pd.type == PERENNIS_PARAM_ENUM ||
                pd.type == PERENNIS_PARAM_TRIGGER) {
                param_claimed[p]                  = true;
                toggle_bindings_[t].bound         = true;
                toggle_bindings_[t].param_index   = p;
                toggle_bindings_[t].param_id      = pd.id;
                toggle_bindings_[t].stored_norm   = MapParamToNormalized(pd, param_values_[p]);
                toggle_bindings_[t].pickup_locked = false;
                toggle_bindings_[t].last_physical = -1.0f;
                break;
            }
        }
    }

    // Pass 4: Bind remaining unclaimed discrete/ENUM parameters onto overflow knob slots
    if (hw_.knob_count > 0u) {
        for (uint32_t p = 0; p < count; ++p) {
            if (param_claimed[p]) {
                continue;
            }
            const PerennisParamDesc& pd = desc->params[p];
            if ((pd.flags & PERENNIS_PARAM_FLAG_READ_ONLY) != 0u) {
                continue;
            }
            if (pd.type == PERENNIS_PARAM_ENUM || pd.type == PERENNIS_PARAM_BOOL) {
                bool placed = false;
                for (uint8_t pg = 0; pg < PERENNIS_MAX_PARAM_PAGES && !placed; ++pg) {
                    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
                        if (!knob_pages_[pg][k].bound) {
                            param_claimed[p] = true;
                            BindPageSlot(pg, k, p, enable_pickup);
                            if (pg > max_page_used) {
                                max_page_used = pg;
                            }
                            placed = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    page_count_  = static_cast<uint8_t>(max_page_used + 1u);
    active_page_ = 0u;
}

bool ControlMapper::SetPage(uint8_t page, bool enable_pickup) {
    if (page >= page_count_) {
        return false;
    }
    if (page == active_page_) {
        return true;
    }
    active_page_ = page;
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        ControlBinding& b = knob_pages_[active_page_][k];
        if (b.bound && desc_) {
            b.stored_norm   = MapParamToNormalized(desc_->params[b.param_index], param_values_[b.param_index]);
            b.pickup_locked = enable_pickup;
            b.last_physical = -1.0f;
        }
    }
    return true;
}

uint8_t ControlMapper::NextPage(bool enable_pickup) {
    const uint8_t next = static_cast<uint8_t>((active_page_ + 1u) % page_count_);
    SetPage(next, enable_pickup);
    return active_page_;
}

uint8_t ControlMapper::PrevPage(bool enable_pickup) {
    const uint8_t prev = (active_page_ == 0u)
                             ? static_cast<uint8_t>(page_count_ - 1u)
                             : static_cast<uint8_t>(active_page_ - 1u);
    SetPage(prev, enable_pickup);
    return active_page_;
}

bool ControlMapper::RemapKnob(uint8_t knob_index, uint32_t param_id, bool enable_pickup) {
    if (!desc_ || knob_index >= hw_.knob_count) {
        return false;
    }
    uint32_t pidx = 0u;
    if (!FindParamById(param_id, &pidx)) {
        return false;
    }
    BindPageSlot(active_page_, knob_index, pidx, enable_pickup);
    return true;
}

bool ControlMapper::RemapToggle(uint8_t toggle_index, uint32_t param_id) {
    if (!desc_ || toggle_index >= hw_.toggle_count) {
        return false;
    }
    uint32_t pidx = 0u;
    const PerennisParamDesc* pd = FindParamById(param_id, &pidx);
    if (!pd) {
        return false;
    }
    toggle_bindings_[toggle_index].bound         = true;
    toggle_bindings_[toggle_index].param_index   = pidx;
    toggle_bindings_[toggle_index].param_id      = pd->id;
    toggle_bindings_[toggle_index].stored_norm   = MapParamToNormalized(*pd, param_values_[pidx]);
    toggle_bindings_[toggle_index].pickup_locked = false;
    toggle_bindings_[toggle_index].last_physical = -1.0f;
    return true;
}

bool ControlMapper::ExportOverride(ControlMappingOverride& out_override) const {
    out_override.Clear();
    if (!desc_ || !IsValidPluginId(desc_->plugin_id)) {
        return false;
    }
    CopyStr(out_override.plugin_id, sizeof(out_override.plugin_id), desc_->plugin_id);
    for (uint8_t pg = 0; pg < page_count_; ++pg) {
        for (uint8_t k = 0; k < hw_.knob_count; ++k) {
            if (knob_pages_[pg][k].bound) {
                out_override.knob_param_ids[pg][k] = knob_pages_[pg][k].param_id;
                out_override.has_overrides         = true;
            }
        }
    }
    for (uint8_t t = 0; t < hw_.toggle_count; ++t) {
        if (toggle_bindings_[t].bound) {
            out_override.toggle_param_ids[t] = toggle_bindings_[t].param_id;
            out_override.has_overrides       = true;
        }
    }
    return true;
}

bool ControlMapper::UpdateKnob(uint8_t knob_index, float normalized, ControlEvent& out_event) {
    if (!desc_ || knob_index >= hw_.knob_count) {
        return false;
    }
    ControlBinding& b = knob_pages_[active_page_][knob_index];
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

bool ControlMapper::UpdateSwitchButton(uint8_t toggle_index, bool pressed, ControlEvent& out_event) {
    if (!desc_ || toggle_index >= hw_.toggle_count) {
        return false;
    }
    ControlBinding& b = toggle_bindings_[toggle_index];
    if (!b.bound) {
        return false;
    }
    const bool prev                    = switch_prev_pressed_[toggle_index];
    switch_prev_pressed_[toggle_index] = pressed;
    if (pressed == prev) {
        return false;
    }

    const PerennisParamDesc& pd           = desc_->params[b.param_index];
    const bool               is_momentary = (pd.flags & PERENNIS_PARAM_FLAG_MOMENTARY) != 0u ||
                                            pd.type == PERENNIS_PARAM_TRIGGER;
    if (is_momentary) {
        const float val              = pressed ? 1.0f : 0.0f;
        param_values_[b.param_index] = val;
        out_event.param_id           = pd.id;
        out_event.value              = val;
        return true;
    }

    // Latching: toggle or cycle on rising edge
    if (!pressed) {
        return false;
    }
    return TriggerSwitch(toggle_index, out_event);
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
    float                    val = 1.0f;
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
    uint32_t                 idx = 0u;
    const PerennisParamDesc* pd  = FindParamById(param_id, &idx);
    if (!pd || !std::isfinite(value)) {
        return false;
    }
    const float clamped = ClampRange(value, pd->min_value, pd->max_value);
    param_values_[idx]  = clamped;

    const float norm = MapParamToNormalized(*pd, clamped);
    for (uint8_t pg = 0; pg < page_count_; ++pg) {
        for (uint8_t k = 0; k < hw_.knob_count; ++k) {
            if (knob_pages_[pg][k].bound && knob_pages_[pg][k].param_id == param_id) {
                knob_pages_[pg][k].stored_norm   = norm;
                knob_pages_[pg][k].pickup_locked = true;
            }
        }
    }
    return true;
}

const ControlBinding* ControlMapper::KnobBinding(uint8_t knob_index) const {
    return knob_index < hw_.knob_count ? &knob_pages_[active_page_][knob_index] : nullptr;
}

const ControlBinding* ControlMapper::ToggleBinding(uint8_t toggle_index) const {
    return toggle_index < hw_.toggle_count ? &toggle_bindings_[toggle_index] : nullptr;
}

size_t ControlMapper::BoundKnobCount() const {
    size_t n = 0u;
    for (uint8_t k = 0; k < hw_.knob_count; ++k) {
        if (knob_pages_[active_page_][k].bound) {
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

// -----------------------------------------------------------------------------
// FootswitchTracker
// -----------------------------------------------------------------------------
void FootswitchTracker::Init(uint32_t hold_threshold_ms) {
    hold_ms_ = hold_threshold_ms > 20u ? hold_threshold_ms : 20u;
    Reset();
}

void FootswitchTracker::Reset() {
    prev_fs_[0] = prev_fs_[1] = false;
    hold_fired_[0] = hold_fired_[1] = false;
    press_ms_[0] = press_ms_[1] = 0u;
    combo_active_               = false;
    combo_seen_                 = false;
}

uint32_t FootswitchTracker::Update(bool fs1_pressed,
                                   bool fs2_pressed,
                                   uint32_t now_ms,
                                   ActionUpdate* out_events,
                                   uint32_t max_events) {
    uint32_t count = 0u;
    auto emit = [&](uint32_t aid, uint32_t ev, float val) {
        if (out_events && count < max_events) {
            out_events[count].action_id  = aid;
            out_events[count].event_type = ev;
            out_events[count].value      = val;
            ++count;
        }
    };

    const bool     cur[2]  = {fs1_pressed, fs2_pressed};
    const uint32_t aids[2] = {PERENNIS_ACTION_BYPASS_FS, PERENNIS_ACTION_AUX_1};

    // Detect dual-footswitch combo (FS1 + FS2 pressed together)
    const bool both = fs1_pressed && fs2_pressed;
    if (both && !combo_active_) {
        combo_active_ = true;
        combo_seen_   = true;
        emit(PERENNIS_ACTION_COMBO_1_2, PERENNIS_ACTION_PRESS, 1.0f);
    } else if (!both && combo_active_) {
        combo_active_ = false;
        emit(PERENNIS_ACTION_COMBO_1_2, PERENNIS_ACTION_RELEASE, 0.0f);
    }

    for (int i = 0; i < 2; ++i) {
        if (cur[i] && !prev_fs_[i]) {
            press_ms_[i]   = now_ms;
            hold_fired_[i] = false;
            emit(aids[i], PERENNIS_ACTION_PRESS, 1.0f);
        } else if (cur[i] && prev_fs_[i]) {
            if (!combo_seen_ && !hold_fired_[i] && (now_ms - press_ms_[i]) >= hold_ms_) {
                hold_fired_[i] = true;
                emit(aids[i], PERENNIS_ACTION_HOLD, 1.0f);
            }
        } else if (!cur[i] && prev_fs_[i]) {
            emit(aids[i], PERENNIS_ACTION_RELEASE, 0.0f);
            if (!combo_seen_ && !hold_fired_[i]) {
                emit(aids[i], PERENNIS_ACTION_TAP, 1.0f);
            }
            hold_fired_[i] = false;
        }
        prev_fs_[i] = cur[i];
    }

    if (!fs1_pressed && !fs2_pressed) {
        combo_seen_ = false;
    }

    return count;
}

} // namespace perennis::runtime
