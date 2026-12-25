#include <perennis/runtime/effect_index.hpp>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace perennis::runtime {

namespace {

int CaseInsensitiveCompare(const char* a, const char* b) {
    while (*a && *b) {
        const int ca = std::tolower(static_cast<unsigned char>(*a));
        const int cb = std::tolower(static_cast<unsigned char>(*b));
        if (ca != cb) {
            return ca - cb;
        }
        ++a;
        ++b;
    }
    return std::tolower(static_cast<unsigned char>(*a)) - std::tolower(static_cast<unsigned char>(*b));
}

void CopyString(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0u;
    while (i + 1u < dst_cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

EffectSummary SummarizeHeader(const PerennisPrxHeader& hdr) {
    EffectSummary s{};
    CopyString(s.plugin_id, sizeof(s.plugin_id), hdr.plugin_id);
    CopyString(s.name, sizeof(s.name), hdr.name);
    CopyString(s.author, sizeof(s.author), hdr.author);
    CopyString(s.version_str, sizeof(s.version_str), hdr.version_str);
    s.abi_version       = hdr.abi_version;
    s.category          = hdr.category;
    s.audio_io_caps     = hdr.audio_io_caps;
    s.plugin_flags      = hdr.plugin_flags;
    s.param_count       = hdr.param_count;
    s.payload_size      = hdr.payload_size;
    s.bss_size          = hdr.bss_size;
    s.sdram_bss_size    = hdr.sdram_bss_size;
    s.required_fast_ram = hdr.required_fast_ram;
    s.required_sdram    = hdr.required_sdram;
    s.payload_crc32     = hdr.payload_crc32;
    return s;
}

void ParseSemVer(const char* str, uint32_t out[3]) {
    out[0] = out[1] = out[2] = 0u;
    if (!str) {
        return;
    }
    const char* p = str;
    for (int i = 0; i < 3 && *p != '\0'; ++i) {
        char* end = nullptr;
        out[i]    = static_cast<uint32_t>(std::strtoul(p, &end, 10));
        if (!end || end == p) {
            break;
        }
        p = (*end == '.') ? (end + 1) : end;
    }
}

} // namespace

void EffectIndex::Clear() {
    count_             = 0u;
    quarantined_count_ = 0u;
    stats_             = EffectScanStats{};
}

bool EffectIndex::HasPrxExtension(const char* filename) {
    if (!filename) {
        return false;
    }
    const size_t len = std::strlen(filename);
    if (len < 5u || filename[0] == '.') {
        return false;
    }
    const char* ext = filename + (len - 4u);
    return ext[0] == '.' &&
           std::tolower(static_cast<unsigned char>(ext[1])) == 'p' &&
           std::tolower(static_cast<unsigned char>(ext[2])) == 'r' &&
           std::tolower(static_cast<unsigned char>(ext[3])) == 'x';
}

int EffectIndex::CompareSemVer(const char* a, const char* b) {
    uint32_t va[3], vb[3];
    ParseSemVer(a, va);
    ParseSemVer(b, vb);
    for (int i = 0; i < 3; ++i) {
        if (va[i] != vb[i]) {
            return va[i] > vb[i] ? 1 : -1;
        }
    }
    return 0;
}

void EffectIndex::AddQuarantined(const char* filename, ValidationError reason) {
    ++stats_.quarantined_count;
    if (quarantined_count_ < kMaxQuarantinedFiles) {
        CopyString(quarantined_[quarantined_count_].filename, kMaxFileNameLen, filename);
        quarantined_[quarantined_count_].reason = reason;
        ++quarantined_count_;
    }
}

StorageStatus EffectIndex::Scan(IStorage& storage,
                                const char* effects_dir,
                                const OverlayLimits& limits,
                                uint8_t* io_buf,
                                size_t io_buf_len) {
    Clear();
    if (!storage.IsMounted()) {
        return StorageStatus::NotMounted;
    }
    if (!effects_dir || effects_dir[0] == '\0') {
        effects_dir = "/EFFECTS";
    }

    StorageStatus st = storage.OpenDir(effects_dir);
    if (st != StorageStatus::Ok) {
        return st;
    }

    // Collect filenames sequentially before opening files (prevents nested handles)
    struct Candidate {
        char     name[kMaxFileNameLen];
        uint32_t size;
    };
    constexpr size_t kMaxCandidates = kMaxIndexedEffects + kMaxQuarantinedFiles;
    static Candidate s_candidates[kMaxCandidates];
    size_t           candidate_count = 0u;

    DirEntry dir_entry{};
    while (storage.NextDirEntry(dir_entry) == StorageStatus::Ok) {
        if (dir_entry.is_directory || !HasPrxExtension(dir_entry.name)) {
            continue;
        }
        ++stats_.prx_files_seen;
        if (candidate_count < kMaxCandidates) {
            CopyString(s_candidates[candidate_count].name, kMaxFileNameLen, dir_entry.name);
            s_candidates[candidate_count].size = dir_entry.size_bytes;
            ++candidate_count;
        } else {
            stats_.truncated_by_capacity = true;
        }
    }
    storage.CloseDir();

    // Sort candidate filenames deterministically before duplicate resolution
    for (size_t i = 1; i < candidate_count; ++i) {
        Candidate key = s_candidates[i];
        size_t    j   = i;
        while (j > 0u && CaseInsensitiveCompare(s_candidates[j - 1u].name, key.name) > 0) {
            s_candidates[j] = s_candidates[j - 1u];
            --j;
        }
        s_candidates[j] = key;
    }

    const size_t dir_len        = std::strlen(effects_dir);
    const bool   trailing_slash = dir_len > 0u && effects_dir[dir_len - 1u] == '/';

    // Fallback aligned buffer if caller didn't provide an explicit AXI SRAM staging buffer
    alignas(32) static uint8_t s_fallback_hdr_buf[PERENNIS_PRX_HEADER_SIZE];
    uint8_t*                   read_buf = (io_buf && io_buf_len >= sizeof(PerennisPrxHeader))
                                              ? io_buf
                                              : s_fallback_hdr_buf;

    for (size_t i = 0; i < candidate_count; ++i) {
        char full_path[kMaxFilePathLen]{};
        std::snprintf(full_path,
                      sizeof(full_path),
                      trailing_slash ? "%s%s" : "%s/%s",
                      effects_dir,
                      s_candidates[i].name);

        uint32_t      file_size = 0u;
        StorageStatus open_st   = storage.OpenFileRead(full_path, file_size);
        if (open_st != StorageStatus::Ok) {
            AddQuarantined(s_candidates[i].name, ValidationError::TooSmall);
            continue;
        }

        size_t        bytes_read = 0u;
        StorageStatus read_st    = storage.ReadFile(read_buf, sizeof(PerennisPrxHeader), bytes_read);
        storage.CloseFile();

        PerennisPrxHeader hdr{};
        ValidationError   verr = ValidationError::Ok;
        if (read_st != StorageStatus::Ok || bytes_read != sizeof(PerennisPrxHeader)) {
            verr = ValidationError::TooSmall;
        } else {
            std::memcpy(&hdr, read_buf, sizeof(hdr));
            verr = ValidatePrxHeader(hdr, file_size, limits);
        }

        if (verr != ValidationError::Ok) {
            AddQuarantined(s_candidates[i].name, verr);
            continue;
        }

        // Duplicate plugin_id resolution: keep highest semantic version (tie -> first filename)
        const int32_t existing = FindById(hdr.plugin_id);
        if (existing >= 0) {
            ++stats_.duplicate_count;
            EffectIndexEntry& cur = entries_[static_cast<size_t>(existing)];
            if (CompareSemVer(hdr.version_str, cur.header.version_str) > 0) {
                AddQuarantined(cur.filename, ValidationError::DuplicatePluginId);
                CopyString(cur.path, kMaxFilePathLen, full_path);
                CopyString(cur.filename, kMaxFileNameLen, s_candidates[i].name);
                cur.file_size = file_size;
                cur.header    = SummarizeHeader(hdr);
            } else {
                AddQuarantined(s_candidates[i].name, ValidationError::DuplicatePluginId);
            }
            continue;
        }

        if (count_ < kMaxIndexedEffects) {
            EffectIndexEntry& e = entries_[count_++];
            CopyString(e.path, kMaxFilePathLen, full_path);
            CopyString(e.filename, kMaxFileNameLen, s_candidates[i].name);
            e.file_size = file_size;
            e.header    = SummarizeHeader(hdr);
        } else {
            stats_.truncated_by_capacity = true;
        }
    }

    stats_.valid_count = static_cast<uint32_t>(count_);
    SortEntries();
    return StorageStatus::Ok;
}

void EffectIndex::SortEntries() {
    for (size_t i = 1; i < count_; ++i) {
        EffectIndexEntry key = entries_[i];
        size_t           j   = i;
        while (j > 0u) {
            const int cmp = CaseInsensitiveCompare(entries_[j - 1u].header.name, key.header.name);
            if (cmp < 0 || (cmp == 0 && CaseInsensitiveCompare(entries_[j - 1u].header.plugin_id, key.header.plugin_id) <= 0)) {
                break;
            }
            entries_[j] = entries_[j - 1u];
            --j;
        }
        entries_[j] = key;
    }
}

const EffectIndexEntry* EffectIndex::At(size_t index) const {
    return index < count_ ? &entries_[index] : nullptr;
}

int32_t EffectIndex::FindById(const char* plugin_id) const {
    if (!plugin_id || plugin_id[0] == '\0') {
        return -1;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (std::strcmp(entries_[i].header.plugin_id, plugin_id) == 0) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

size_t EffectIndex::CountByCategory(uint32_t category) const {
    size_t n = 0u;
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].header.category == category) {
            ++n;
        }
    }
    return n;
}

int32_t EffectIndex::IndexOfNthInCategory(uint32_t category, size_t n) const {
    size_t seen = 0u;
    for (size_t i = 0; i < count_; ++i) {
        if (entries_[i].header.category == category) {
            if (seen == n) {
                return static_cast<int32_t>(i);
            }
            ++seen;
        }
    }
    return -1;
}

const EffectIndexEntry* EffectIndex::AtCategory(uint32_t category, size_t n) const {
    const int32_t idx = IndexOfNthInCategory(category, n);
    return idx >= 0 ? &entries_[static_cast<size_t>(idx)] : nullptr;
}

const QuarantinedFile* EffectIndex::QuarantinedAt(size_t index) const {
    return index < quarantined_count_ ? &quarantined_[index] : nullptr;
}

} // namespace perennis::runtime
