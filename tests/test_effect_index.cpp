#include <perennis/runtime/crc32.h>
#include <perennis/runtime/effect_index.hpp>
#include <perennis/runtime/plugin_loader.hpp>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace perennis::runtime;
namespace fs = std::filesystem;

namespace {

class PosixStorage final : public IStorage {
  public:
    bool IsMounted() const override { return mounted_; }

    StorageStatus OpenDir(const char* path) override {
        CloseDir();
        if (!mounted_ || !path || !fs::exists(path) || !fs::is_directory(path)) {
            return StorageStatus::NotFound;
        }
        entries_.clear();
        for (const auto& entry : fs::directory_iterator(path)) {
            DirEntry de{};
            std::strncpy(de.name, entry.path().filename().string().c_str(), kMaxFileNameLen - 1u);
            de.is_directory = entry.is_directory();
            de.size_bytes   = de.is_directory ? 0u : static_cast<uint32_t>(entry.file_size());
            entries_.push_back(de);
        }
        dir_cursor_ = 0u;
        dir_open_   = true;
        return StorageStatus::Ok;
    }

    StorageStatus NextDirEntry(DirEntry& out_entry) override {
        if (!dir_open_) {
            return StorageStatus::IoError;
        }
        if (dir_cursor_ >= entries_.size()) {
            return StorageStatus::EndOfDirectory;
        }
        out_entry = entries_[dir_cursor_++];
        return StorageStatus::Ok;
    }

    void CloseDir() override {
        dir_open_   = false;
        dir_cursor_ = 0u;
        entries_.clear();
    }

    StorageStatus OpenFileRead(const char* path, uint32_t& out_size) override {
        CloseFile();
        if (!mounted_ || !path || !fs::exists(path)) {
            return StorageStatus::NotFound;
        }
        file_.open(path, std::ios::binary);
        if (!file_.is_open()) {
            return StorageStatus::IoError;
        }
        out_size = static_cast<uint32_t>(fs::file_size(path));
        return StorageStatus::Ok;
    }

    StorageStatus ReadFile(void* dst, size_t bytes, size_t& out_read) override {
        out_read = 0u;
        if (!file_.is_open()) {
            return StorageStatus::IoError;
        }
        file_.read(static_cast<char*>(dst), static_cast<std::streamsize>(bytes));
        out_read = static_cast<size_t>(file_.gcount());
        return StorageStatus::Ok;
    }

    void CloseFile() override {
        if (file_.is_open()) {
            file_.close();
        }
    }

    bool mounted_ = true;

  private:
    std::vector<DirEntry> entries_;
    size_t                dir_cursor_ = 0u;
    bool                  dir_open_   = false;
    std::ifstream         file_;
};

void WriteFakePrx(const fs::path& path, const char* id, const char* name, bool corrupt_payload = false, bool corrupt_hdr = false) {
    std::vector<uint8_t> payload(512u, 0x11u);

    PerennisImageHeader ihdr{};
    ihdr.magic           = PERENNIS_IMAGE_HEADER_MAGIC;
    ihdr.abi_version     = PERENNIS_ABI_VERSION;
    ihdr.struct_size     = sizeof(PerennisImageHeader);
    ihdr.image_base      = PERENNIS_PLUGIN_SLOT_BASE;
    ihdr.image_load_size = static_cast<uint32_t>(payload.size());
    ihdr.bss_start       = PERENNIS_PLUGIN_SLOT_BASE + static_cast<uint32_t>(payload.size());
    ihdr.bss_size        = 64u;
    ihdr.entry_fn_addr   = PERENNIS_PLUGIN_SLOT_BASE + sizeof(PerennisImageHeader) + 1u;
    std::memcpy(payload.data(), &ihdr, sizeof(ihdr));

    PerennisPrxHeader hdr{};
    hdr.magic          = PERENNIS_PRX_MAGIC;
    hdr.format_version = PERENNIS_PRX_FORMAT_VERSION;
    hdr.header_size    = PERENNIS_PRX_HEADER_SIZE;
    hdr.abi_version    = PERENNIS_ABI_VERSION;
    hdr.target_arch    = PERENNIS_ARCH_CORTEX_M7_FPV5_D16;
    hdr.target_flags   = PERENNIS_TARGET_FLAG_FIXED_OVERLAY;
    std::strcpy(hdr.plugin_id, id);
    std::strcpy(hdr.name, name);
    std::strcpy(hdr.author, "Perennis");
    std::strcpy(hdr.version_str, "0.1.0");
    hdr.load_address   = ihdr.image_base;
    hdr.entry_address  = ihdr.entry_fn_addr;
    hdr.payload_offset = PERENNIS_PRX_HEADER_SIZE;
    hdr.payload_size   = ihdr.image_load_size;
    hdr.bss_address    = ihdr.bss_start;
    hdr.bss_size       = ihdr.bss_size;
    hdr.payload_crc32  = perennis_crc32(payload.data(), payload.size());
    hdr.header_crc32   = perennis_crc32(reinterpret_cast<const uint8_t*>(&hdr), offsetof(PerennisPrxHeader, header_crc32));

    if (corrupt_hdr) {
        hdr.header_crc32 ^= 0xFFu;
    }
    if (corrupt_payload) {
        payload[200] ^= 0xAAu;
    }

    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
}

} // namespace

int main() {
    const fs::path tmp = fs::temp_directory_path() / "perennis_test_effect_index";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    // Populate virtual SD EFFECTS folder with unsorted valid plugins, hidden macOS files,
    // non-PRX files, header-corrupt file, and payload-corrupt file.
    WriteFakePrx(tmp / "z_reverb.prx", "perennis.reverb", "Zeta Reverb");
    WriteFakePrx(tmp / "a_delay.prx", "perennis.delay", "Alpha Delay");
    WriteFakePrx(tmp / "._a_delay.prx", "ignored", "Hidden");
    WriteFakePrx(tmp / "bad_hdr.prx", "bad.hdr", "Bad Header", false, true);
    WriteFakePrx(tmp / "bad_payload.prx", "bad.payload", "Bad Payload", true, false);
    {
        std::ofstream txt(tmp / "README.txt");
        txt << "ignore me";
    }

    PosixStorage storage;
    EffectIndex  index;
    assert(index.Scan(storage, tmp.string().c_str()) == StorageStatus::Ok);

    // 3 valid headers (bad_payload has valid header, bad payload CRC caught at load time!)
    assert(index.Count() == 3u);
    assert(index.QuarantinedCount() == 1u);
    assert(std::strcmp(index.QuarantinedAt(0)->filename, "bad_hdr.prx") == 0);
    assert(index.QuarantinedAt(0)->reason == ValidationError::HeaderCrcMismatch);

    // Sorted alphabetically by display name: Alpha Delay, Bad Payload, Zeta Reverb
    assert(std::strcmp(index.At(0)->header.name, "Alpha Delay") == 0);
    assert(std::strcmp(index.At(1)->header.name, "Bad Payload") == 0);
    assert(std::strcmp(index.At(2)->header.name, "Zeta Reverb") == 0);
    assert(index.FindById("perennis.reverb") == 2);

    // Attempt to load bad_payload.prx into simulated overlay -> must reject via PayloadCrcMismatch cleanly!
    std::vector<uint8_t> sim_overlay(PERENNIS_PLUGIN_SLOT_SIZE, 0u);
    std::vector<uint8_t> sim_fast(4096u, 0u);
    std::vector<uint8_t> sim_sdram(65536u, 0u);
    alignas(32) uint8_t  staging[512]{};

    PluginLoader::Config lcfg{};
    lcfg.overlay_base   = sim_overlay.data();
    lcfg.overlay_size   = static_cast<uint32_t>(sim_overlay.size());
    lcfg.fast_ram_base  = sim_fast.data();
    lcfg.fast_ram_size  = sim_fast.size();
    lcfg.sdram_base     = sim_sdram.data();
    lcfg.sdram_size     = sim_sdram.size();
    lcfg.io_staging_buf = staging;
    lcfg.io_staging_len = sizeof(staging);

    PluginLoader loader;
    loader.Init(lcfg);

    ValidationError verr = ValidationError::Ok;
    const LoadError lerr = loader.LoadFromStorage(storage, index.At(1)->path, 48000.0f, 48u, 2u, &verr);
    assert(lerr == LoadError::ValidationFailed);
    assert(verr == ValidationError::PayloadCrcMismatch);
    assert(!loader.IsLoaded());

    fs::remove_all(tmp);
    std::printf("test_effect_index: PASS\n");
    return 0;
}
