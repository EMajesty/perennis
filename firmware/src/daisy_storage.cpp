#include "daisy_storage.hpp"

#include <cstring>

namespace perennis::firmware {

bool DaisySdStorage::InitAndMount(bool four_bit_bus) {
    Unmount();

    daisy::SdmmcHandler::Config sd_cfg{};
    sd_cfg.Defaults();
    sd_cfg.speed = daisy::SdmmcHandler::Speed::STANDARD; // 25 MHz: reliable across cards & wiring
    sd_cfg.width = four_bit_bus ? daisy::SdmmcHandler::BusWidth::BITS_4
                                : daisy::SdmmcHandler::BusWidth::BITS_1;
    if (sdmmc_.Init(sd_cfg) != daisy::SdmmcHandler::Result::OK) {
        return false;
    }

    if (fsi_.Init(daisy::FatFSInterface::Config::MEDIA_SD) != daisy::FatFSInterface::Result::OK) {
        return false;
    }

    FATFS& fs = fsi_.GetSDFileSystem();
    if (f_mount(&fs, fsi_.GetSDPath(), 1) != FR_OK) {
        return false;
    }

    mounted_ = true;
    return true;
}

void DaisySdStorage::Unmount() {
    CloseFile();
    CloseDir();
    if (mounted_) {
        f_mount(nullptr, fsi_.GetSDPath(), 0);
        mounted_ = false;
    }
}

runtime::StorageStatus DaisySdStorage::OpenDir(const char* path) {
    if (!mounted_) {
        return runtime::StorageStatus::NotMounted;
    }
    CloseDir();
    const char* target = (path && path[0] != '\0') ? path : "/";
    if (f_opendir(&dir_, target) != FR_OK) {
        return runtime::StorageStatus::NotFound;
    }
    dir_open_ = true;
    return runtime::StorageStatus::Ok;
}

runtime::StorageStatus DaisySdStorage::NextDirEntry(runtime::DirEntry& out_entry) {
    if (!dir_open_) {
        return runtime::StorageStatus::IoError;
    }
    FILINFO fno{};
    if (f_readdir(&dir_, &fno) != FR_OK) {
        return runtime::StorageStatus::IoError;
    }
    if (fno.fname[0] == '\0') {
        return runtime::StorageStatus::EndOfDirectory;
    }
    std::memset(&out_entry, 0, sizeof(out_entry));
    std::strncpy(out_entry.name, fno.fname, runtime::kMaxFileNameLen - 1u);
    out_entry.name[runtime::kMaxFileNameLen - 1u] = '\0';
    out_entry.size_bytes                          = static_cast<uint32_t>(fno.fsize);
    out_entry.is_directory                        = (fno.fattrib & AM_DIR) != 0u;
    return runtime::StorageStatus::Ok;
}

void DaisySdStorage::CloseDir() {
    if (dir_open_) {
        f_closedir(&dir_);
        dir_open_ = false;
    }
}

runtime::StorageStatus DaisySdStorage::OpenFileRead(const char* path, uint32_t& out_size) {
    if (!mounted_) {
        return runtime::StorageStatus::NotMounted;
    }
    CloseFile();
    if (!path || f_open(&file_, path, FA_READ) != FR_OK) {
        return runtime::StorageStatus::NotFound;
    }
    file_open_ = true;
    out_size   = static_cast<uint32_t>(f_size(&file_));
    return runtime::StorageStatus::Ok;
}

runtime::StorageStatus DaisySdStorage::ReadFile(void* dst, size_t bytes, size_t& out_read) {
    out_read = 0u;
    if (!file_open_ || !dst) {
        return runtime::StorageStatus::IoError;
    }
    UINT br = 0u;
    if (f_read(&file_, dst, static_cast<UINT>(bytes), &br) != FR_OK) {
        return runtime::StorageStatus::IoError;
    }
    out_read = static_cast<size_t>(br);
    return runtime::StorageStatus::Ok;
}

void DaisySdStorage::CloseFile() {
    if (file_open_) {
        f_close(&file_);
        file_open_ = false;
    }
}

} // namespace perennis::firmware
