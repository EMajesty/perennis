#include <perennis/runtime/preset_store.hpp>
#include <perennis/runtime/container.hpp>
#include <perennis/runtime/crc32.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace perennis::runtime {

namespace {

constexpr size_t kPresetBufSize = 2048u;
alignas(32) uint8_t g_preset_io_buf[kPresetBufSize];

void CopyStrSafe(char* dst, size_t cap, const char* src) {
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

void SanitizeName(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0u) {
        return;
    }
    size_t w = 0u;
    if (src) {
        for (size_t i = 0u; src[i] != '\0' && w + 1u < cap; ++i) {
            const char c = src[i];
            if (c >= 32 && c <= 126 && c != '\r' && c != '\n') {
                dst[w++] = c;
            }
        }
    }
    dst[w] = '\0';
}

} // namespace

const char* PresetStatusToString(PresetStatus st) {
    switch (st) {
        case PresetStatus::Ok:             return "ok";
        case PresetStatus::InvalidArg:     return "invalid argument";
        case PresetStatus::NotMounted:     return "storage not mounted";
        case PresetStatus::NotFound:       return "preset not found";
        case PresetStatus::IoError:        return "storage I/O error";
        case PresetStatus::Corrupted:      return "corrupted preset or bad CRC32";
        case PresetStatus::PluginMismatch: return "preset belongs to a different plugin";
    }
    return "unknown preset error";
}

bool PresetStore::BuildPaths(const char* presets_root,
                             const char* plugin_id,
                             uint32_t slot,
                             char* out_dir,
                             size_t dir_cap,
                             char* out_file,
                             size_t file_cap) {
    if (!IsValidPluginId(plugin_id) || slot >= kMaxPresetSlots) {
        return false;
    }
    const char* root = (presets_root && presets_root[0] != '\0') ? presets_root : "/PRESETS";
    const size_t rlen = std::strlen(root);
    const bool slash  = rlen > 0u && root[rlen - 1u] == '/';

    const int n1 = std::snprintf(out_dir, dir_cap, slash ? "%s%s" : "%s/%s", root, plugin_id);
    if (n1 <= 0 || static_cast<size_t>(n1) >= dir_cap) {
        return false;
    }
    if (out_file && file_cap > 0u) {
        const int n2 = std::snprintf(out_file, file_cap, "%s/slot_%02u.prs", out_dir, static_cast<unsigned>(slot));
        if (n2 <= 0 || static_cast<size_t>(n2) >= file_cap) {
            return false;
        }
    }
    return true;
}

PresetStatus PresetStore::Save(IStorage& storage,
                               const char* presets_root,
                               uint32_t slot,
                               const PresetData& data) {
    if (!storage.IsMounted()) {
        return PresetStatus::NotMounted;
    }
    if (!IsValidPluginId(data.plugin_id) || slot >= kMaxPresetSlots || data.param_count > PERENNIS_MAX_PARAMS) {
        return PresetStatus::InvalidArg;
    }

    const char* root = (presets_root && presets_root[0] != '\0') ? presets_root : "/PRESETS";
    char dir_path[kMaxFilePathLen]{};
    char file_path[kMaxFilePathLen]{};
    if (!BuildPaths(root, data.plugin_id, slot, dir_path, sizeof(dir_path), file_path, sizeof(file_path))) {
        return PresetStatus::InvalidArg;
    }

    // Ensure root and per-plugin directories exist
    const StorageStatus st_root = storage.EnsureDir(root);
    if (st_root != StorageStatus::Ok) {
        return PresetStatus::IoError;
    }
    const StorageStatus st_dir = storage.EnsureDir(dir_path);
    if (st_dir != StorageStatus::Ok) {
        return PresetStatus::IoError;
    }

    char clean_name[kPresetNameMax]{};
    SanitizeName(clean_name, sizeof(clean_name), data.name[0] ? data.name : "Preset");

    char*  buf = reinterpret_cast<char*>(g_preset_io_buf);
    size_t pos = 0u;

    auto append = [&](const char* line) -> bool {
        const size_t len = std::strlen(line);
        if (pos + len >= kPresetBufSize - 32u) {
            return false;
        }
        std::memcpy(buf + pos, line, len);
        pos += len;
        return true;
    };

    char tmp[128]{};
    if (!append("perennis_preset_v1\n")) {
        return PresetStatus::IoError;
    }
    std::snprintf(tmp, sizeof(tmp), "plugin_id=%s\n", data.plugin_id);
    if (!append(tmp)) {
        return PresetStatus::IoError;
    }
    std::snprintf(tmp, sizeof(tmp), "abi_version=%u\n", static_cast<unsigned>(data.abi_version));
    if (!append(tmp)) {
        return PresetStatus::IoError;
    }
    std::snprintf(tmp, sizeof(tmp), "name=%s\n", clean_name);
    if (!append(tmp)) {
        return PresetStatus::IoError;
    }

    for (uint32_t i = 0; i < data.param_count; ++i) {
        const float v = std::isfinite(data.params[i].value) ? data.params[i].value : 0.0f;
        std::snprintf(tmp, sizeof(tmp), "param.%u=%.6f\n", static_cast<unsigned>(data.params[i].param_id), v);
        if (!append(tmp)) {
            return PresetStatus::IoError;
        }
    }

    const uint32_t crc = perennis_crc32(g_preset_io_buf, pos);
    std::snprintf(tmp, sizeof(tmp), "crc32=%08X\n", static_cast<unsigned>(crc));
    const size_t crc_len = std::strlen(tmp);
    std::memcpy(buf + pos, tmp, crc_len);
    pos += crc_len;

    if (storage.OpenFileWrite(file_path) != StorageStatus::Ok) {
        return PresetStatus::IoError;
    }
    size_t written = 0u;
    const StorageStatus wst = storage.WriteFile(g_preset_io_buf, pos, written);
    storage.CloseFile();

    return (wst == StorageStatus::Ok && written == pos) ? PresetStatus::Ok : PresetStatus::IoError;
}

PresetStatus PresetStore::Load(IStorage& storage,
                               const char* presets_root,
                               const char* expected_plugin_id,
                               uint32_t slot,
                               PresetData& out_data) {
    out_data = PresetData{};
    if (!storage.IsMounted()) {
        return PresetStatus::NotMounted;
    }
    char dir_path[kMaxFilePathLen]{};
    char file_path[kMaxFilePathLen]{};
    if (!BuildPaths(presets_root, expected_plugin_id, slot, dir_path, sizeof(dir_path), file_path, sizeof(file_path))) {
        return PresetStatus::InvalidArg;
    }

    uint32_t file_size = 0u;
    const StorageStatus ost = storage.OpenFileRead(file_path, file_size);
    if (ost == StorageStatus::NotFound) {
        return PresetStatus::NotFound;
    }
    if (ost != StorageStatus::Ok) {
        return PresetStatus::IoError;
    }
    if (file_size == 0u || file_size >= kPresetBufSize) {
        storage.CloseFile();
        return PresetStatus::Corrupted;
    }

    size_t bytes_read = 0u;
    const StorageStatus rst = storage.ReadFile(g_preset_io_buf, file_size, bytes_read);
    storage.CloseFile();
    if (rst != StorageStatus::Ok || bytes_read != file_size) {
        return PresetStatus::IoError;
    }
    g_preset_io_buf[bytes_read] = '\0';

    char* text = reinterpret_cast<char*>(g_preset_io_buf);
    if (std::strncmp(text, "perennis_preset_v1\n", 19u) != 0) {
        return PresetStatus::Corrupted;
    }

    // Locate "crc32=" trailer and verify exact hex digits, no trailing garbage, and CRC32 match
    char* crc_line = std::strstr(text, "\ncrc32=");
    if (!crc_line) {
        return PresetStatus::Corrupted;
    }
    const size_t   payload_len = static_cast<size_t>((crc_line + 1) - text);
    char*          crc_start   = crc_line + 7;
    char*          crc_end     = nullptr;
    const uint32_t stored_crc  = static_cast<uint32_t>(std::strtoul(crc_start, &crc_end, 16));
    if (crc_end != crc_start + 8) {
        return PresetStatus::Corrupted;
    }
    while (*crc_end == '\r' || *crc_end == '\n') {
        ++crc_end;
    }
    if (*crc_end != '\0') {
        return PresetStatus::Corrupted;
    }
    const uint32_t calc_crc    = perennis_crc32(g_preset_io_buf, payload_len);
    if (stored_crc != calc_crc) {
        return PresetStatus::Corrupted;
    }

    // Parse lines before crc32=
    char* cur = text + 19u;
    char* end = text + payload_len;
    while (cur < end) {
        char* nl = static_cast<char*>(std::memchr(cur, '\n', static_cast<size_t>(end - cur)));
        if (!nl) {
            break;
        }
        *nl = '\0';

        if (std::strncmp(cur, "plugin_id=", 10u) == 0) {
            CopyStrSafe(out_data.plugin_id, sizeof(out_data.plugin_id), cur + 10u);
        } else if (std::strncmp(cur, "abi_version=", 12u) == 0) {
            out_data.abi_version = static_cast<uint32_t>(std::strtoul(cur + 12u, nullptr, 10));
        } else if (std::strncmp(cur, "name=", 5u) == 0) {
            SanitizeName(out_data.name, sizeof(out_data.name), cur + 5u);
        } else if (std::strncmp(cur, "param.", 6u) == 0) {
            char* eq = std::strchr(cur + 6u, '=');
            if (eq && out_data.param_count < PERENNIS_MAX_PARAMS) {
                *eq              = '\0';
                const uint32_t id = static_cast<uint32_t>(std::strtoul(cur + 6u, nullptr, 10));
                const float    v  = std::strtof(eq + 1, nullptr);
                if (std::isfinite(v)) {
                    out_data.params[out_data.param_count].param_id = id;
                    out_data.params[out_data.param_count].value    = v;
                    ++out_data.param_count;
                }
            }
        }
        cur = nl + 1;
    }

    if (std::strcmp(out_data.plugin_id, expected_plugin_id) != 0) {
        return PresetStatus::PluginMismatch;
    }
    return PresetStatus::Ok;
}

PresetStatus PresetStore::Delete(IStorage& storage,
                                 const char* presets_root,
                                 const char* plugin_id,
                                 uint32_t slot) {
    if (!storage.IsMounted()) {
        return PresetStatus::NotMounted;
    }
    char dir_path[kMaxFilePathLen]{};
    char file_path[kMaxFilePathLen]{};
    if (!BuildPaths(presets_root, plugin_id, slot, dir_path, sizeof(dir_path), file_path, sizeof(file_path))) {
        return PresetStatus::InvalidArg;
    }
    const StorageStatus st = storage.DeleteFile(file_path);
    if (st == StorageStatus::NotFound) {
        return PresetStatus::NotFound;
    }
    return st == StorageStatus::Ok ? PresetStatus::Ok : PresetStatus::IoError;
}

PresetStatus PresetStore::ListSlots(IStorage& storage,
                                    const char* presets_root,
                                    const char* plugin_id,
                                    PresetSlotInfo out_slots[kMaxPresetSlots]) {
    if (!out_slots || !IsValidPluginId(plugin_id)) {
        return PresetStatus::InvalidArg;
    }
    for (uint32_t s = 0; s < kMaxPresetSlots; ++s) {
        out_slots[s] = PresetSlotInfo{};
    }
    if (!storage.IsMounted()) {
        return PresetStatus::NotMounted;
    }
    for (uint32_t s = 0; s < kMaxPresetSlots; ++s) {
        PresetData tmp{};
        if (Load(storage, presets_root, plugin_id, s, tmp) == PresetStatus::Ok) {
            out_slots[s].occupied = true;
            CopyStrSafe(out_slots[s].name, sizeof(out_slots[s].name), tmp.name);
        }
    }
    return PresetStatus::Ok;
}

} // namespace perennis::runtime
