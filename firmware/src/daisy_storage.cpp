#include "daisy_storage.hpp"

#include <perennis/memory_map.h>

#include <cstring>

namespace perennis::firmware {

bool DaisySdStorage::IsAxiDmaSafe(const void* ptr, size_t len) {
    if (!ptr || len == 0u) {
        return false;
    }
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    if ((addr & (PERENNIS_CACHE_LINE_SIZE - 1u)) != 0u) {
        return false;
    }
    // STM32H750 SDMMC1 IDMA accesses D1 AXI SRAM (0x24000000 .. 0x2407FFFF) safely
    constexpr uintptr_t kAxiStart = PERENNIS_HOST_SRAM_BASE;
    constexpr uintptr_t kAxiEnd   = PERENNIS_PLUGIN_SLOT_END;
    return addr >= kAxiStart && len <= (kAxiEnd - addr);
}

bool DaisySdStorage::InitAndMount(bool four_bit_bus) {
    Unmount();

    daisy::SdmmcHandler::Config sd_cfg{};
    sd_cfg.Defaults();
    sd_cfg.speed = daisy::SdmmcHandler::Speed::STANDARD;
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

runtime::StorageStatus DaisySdStorage::EnsureDir(const char* path) {
    if (!mounted_) {
        return runtime::StorageStatus::NotMounted;
    }
    if (!path || path[0] == '\0') {
        return runtime::StorageStatus::IoError;
    }
    const FRESULT fr = f_mkdir(path);
    if (fr == FR_OK || fr == FR_EXIST) {
        return runtime::StorageStatus::Ok;
    }
    return runtime::StorageStatus::IoError;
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
    size_t nlen = std::strlen(fno.fname);
    if (nlen >= runtime::kMaxFileNameLen) {
        nlen = runtime::kMaxFileNameLen - 1u;
    }
    std::memcpy(out_entry.name, fno.fname, nlen);
    out_entry.name[nlen]   = '\0';
    out_entry.size_bytes   = static_cast<uint32_t>(fno.fsize);
    out_entry.is_directory = (fno.fattrib & AM_DIR) != 0u;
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
    if (!path) {
        return runtime::StorageStatus::NotFound;
    }
    const FRESULT fr = f_open(&file_, path, FA_READ);
    if (fr == FR_NO_FILE || fr == FR_NO_PATH) {
        return runtime::StorageStatus::NotFound;
    }
    if (fr != FR_OK) {
        return runtime::StorageStatus::IoError;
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
    if (bytes == 0u) {
        return runtime::StorageStatus::Ok;
    }

    if (IsAxiDmaSafe(dst, bytes) && ((bytes & (PERENNIS_CACHE_LINE_SIZE - 1u)) == 0u)) {
        UINT br = 0u;
        if (f_read(&file_, dst, static_cast<UINT>(bytes), &br) != FR_OK) {
            return runtime::StorageStatus::IoError;
        }
        out_read = static_cast<size_t>(br);
        return runtime::StorageStatus::Ok;
    }

    // Bounce through 32B-aligned AXI SRAM DMA buffer for DTCMRAM/unaligned callers
    uint8_t* dst_bytes = static_cast<uint8_t*>(dst);
    size_t   remaining = bytes;
    while (remaining > 0u) {
        const size_t chunk = remaining < sizeof(dma_bounce_) ? remaining : sizeof(dma_bounce_);
        UINT         br    = 0u;
        if (f_read(&file_, dma_bounce_, static_cast<UINT>(chunk), &br) != FR_OK) {
            return runtime::StorageStatus::IoError;
        }
        if (br == 0u) {
            break;
        }
        std::memcpy(dst_bytes + out_read, dma_bounce_, br);
        out_read += static_cast<size_t>(br);
        remaining -= static_cast<size_t>(br);
        if (br < chunk) {
            break;
        }
    }
    return runtime::StorageStatus::Ok;
}

void DaisySdStorage::CloseFile() {
    if (file_open_) {
        f_close(&file_);
        file_open_ = false;
    }
}

runtime::StorageStatus DaisySdStorage::OpenFileWrite(const char* path) {
    if (!mounted_) {
        return runtime::StorageStatus::NotMounted;
    }
    CloseFile();
    if (!path || f_open(&file_, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        return runtime::StorageStatus::IoError;
    }
    file_open_ = true;
    return runtime::StorageStatus::Ok;
}

runtime::StorageStatus DaisySdStorage::WriteFile(const void* src, size_t bytes, size_t& out_written) {
    out_written = 0u;
    if (!file_open_ || !src) {
        return runtime::StorageStatus::IoError;
    }
    const uint8_t* src_bytes = static_cast<const uint8_t*>(src);
    size_t         remaining = bytes;
    while (remaining > 0u) {
        const size_t chunk = remaining < sizeof(dma_bounce_) ? remaining : sizeof(dma_bounce_);
        std::memcpy(dma_bounce_, src_bytes + out_written, chunk);
        UINT bw = 0u;
        if (f_write(&file_, dma_bounce_, static_cast<UINT>(chunk), &bw) != FR_OK) {
            return runtime::StorageStatus::IoError;
        }
        out_written += static_cast<size_t>(bw);
        remaining -= static_cast<size_t>(bw);
        if (bw < chunk) {
            return runtime::StorageStatus::IoError;
        }
    }
    return runtime::StorageStatus::Ok;
}

runtime::StorageStatus DaisySdStorage::DeleteFile(const char* path) {
    if (!mounted_) {
        return runtime::StorageStatus::NotMounted;
    }
    if (!path) {
        return runtime::StorageStatus::NotFound;
    }
    const FRESULT fr = f_unlink(path);
    if (fr == FR_OK) {
        return runtime::StorageStatus::Ok;
    }
    if (fr == FR_NO_FILE || fr == FR_NO_PATH) {
        return runtime::StorageStatus::NotFound;
    }
    return runtime::StorageStatus::IoError;
}

} // namespace perennis::firmware
