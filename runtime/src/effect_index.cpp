#include <perennis/runtime/effect_index.hpp>

#include <cctype>
#include <cstdio>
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

} // namespace

void EffectIndex::Clear() {
    count_             = 0u;
    quarantined_count_ = 0u;
}

bool EffectIndex::HasPrxExtension(const char* filename) {
    if (!filename) {
        return false;
    }
    const size_t len = std::strlen(filename);
    if (len < 5u) {
        return false;
    }
    // Skip macOS / hidden metadata files such as "._gain.prx"
    if (filename[0] == '.') {
        return false;
    }
    const char* ext = filename + (len - 4u);
    return ext[0] == '.' &&
           std::tolower(static_cast<unsigned char>(ext[1])) == 'p' &&
           std::tolower(static_cast<unsigned char>(ext[2])) == 'r' &&
           std::tolower(static_cast<unsigned char>(ext[3])) == 'x';
}

StorageStatus EffectIndex::Scan(IStorage& storage,
                                const char* effects_dir,
                                const OverlayLimits& limits) {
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

    // Collect filenames first so we never nest OpenFileRead inside an active dir scan
    // if a storage backend prefers sequential handles, though most FatFS setups allow both.
    struct Candidate {
        char     name[kMaxFileNameLen];
        uint32_t size;
    };
    Candidate candidates[kMaxIndexedEffects + kMaxQuarantinedFiles]{};
    size_t    candidate_count = 0u;

    DirEntry dir_entry{};
    while (storage.NextDirEntry(dir_entry) == StorageStatus::Ok) {
        if (dir_entry.is_directory || !HasPrxExtension(dir_entry.name)) {
            continue;
        }
        if (candidate_count < (kMaxIndexedEffects + kMaxQuarantinedFiles)) {
            CopyString(candidates[candidate_count].name, kMaxFileNameLen, dir_entry.name);
            candidates[candidate_count].size = dir_entry.size_bytes;
            ++candidate_count;
        }
    }
    storage.CloseDir();

    const size_t dir_len         = std::strlen(effects_dir);
    const bool   trailing_slash  = dir_len > 0u && effects_dir[dir_len - 1u] == '/';

    for (size_t i = 0; i < candidate_count; ++i) {
        char full_path[kMaxFilePathLen]{};
        std::snprintf(full_path,
                      sizeof(full_path),
                      trailing_slash ? "%s%s" : "%s/%s",
                      effects_dir,
                      candidates[i].name);

        uint32_t      file_size = 0u;
        StorageStatus open_st   = storage.OpenFileRead(full_path, file_size);
        if (open_st != StorageStatus::Ok) {
            if (quarantined_count_ < kMaxQuarantinedFiles) {
                CopyString(quarantined_[quarantined_count_].filename, kMaxFileNameLen, candidates[i].name);
                quarantined_[quarantined_count_].reason = ValidationError::TooSmall;
                ++quarantined_count_;
            }
            continue;
        }

        PerennisPrxHeader hdr{};
        size_t            bytes_read = 0u;
        StorageStatus     read_st    = storage.ReadFile(&hdr, sizeof(hdr), bytes_read);
        storage.CloseFile();

        ValidationError verr = ValidationError::Ok;
        if (read_st != StorageStatus::Ok || bytes_read != sizeof(hdr)) {
            verr = ValidationError::TooSmall;
        } else {
            verr = ValidatePrxHeader(hdr, file_size, limits);
        }

        if (verr != ValidationError::Ok) {
            if (quarantined_count_ < kMaxQuarantinedFiles) {
                CopyString(quarantined_[quarantined_count_].filename, kMaxFileNameLen, candidates[i].name);
                quarantined_[quarantined_count_].reason = verr;
                ++quarantined_count_;
            }
            continue;
        }

        if (count_ < kMaxIndexedEffects) {
            EffectIndexEntry& e = entries_[count_++];
            CopyString(e.path, kMaxFilePathLen, full_path);
            CopyString(e.filename, kMaxFileNameLen, candidates[i].name);
            e.file_size = file_size;
            e.header    = hdr;
        }
    }

    SortEntries();
    return StorageStatus::Ok;
}

void EffectIndex::SortEntries() {
    // Simple deterministic insertion sort (zero heap, tiny N <= 64)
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
    if (!plugin_id) {
        return -1;
    }
    for (size_t i = 0; i < count_; ++i) {
        if (std::strcmp(entries_[i].header.plugin_id, plugin_id) == 0) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

const QuarantinedFile* EffectIndex::QuarantinedAt(size_t index) const {
    return index < quarantined_count_ ? &quarantined_[index] : nullptr;
}

} // namespace perennis::runtime
