#pragma once

#include <daisy_seed.h>
#include <perennis/runtime/storage_interface.hpp>

namespace perennis::firmware {

/**
 * FatFS / SDMMC1 implementation of perennis::runtime::IStorage.
 *
 * IMPORTANT STM32H750IB requirement:
 * Instances of DaisySdStorage MUST reside in D1 AXI SRAM (HOST_SRAM, .bss),
 * NOT in DTCMRAM, because SDMMC1 IDMA cannot access DTCMRAM.
 */
class DaisySdStorage : public runtime::IStorage {
  public:
    bool InitAndMount(bool four_bit_bus = true);
    void Unmount();

    bool                   IsMounted() const override { return mounted_; }
    runtime::StorageStatus OpenDir(const char* path) override;
    runtime::StorageStatus NextDirEntry(runtime::DirEntry& out_entry) override;
    void                   CloseDir() override;

    runtime::StorageStatus OpenFileRead(const char* path, uint32_t& out_size) override;
    runtime::StorageStatus ReadFile(void* dst, size_t bytes, size_t& out_read) override;
    void                   CloseFile() override;

  private:
    daisy::SdmmcHandler   sdmmc_{};
    daisy::FatFSInterface fsi_{};
    DIR                   dir_{};
    FIL                   file_{};
    bool                  mounted_  = false;
    bool                  dir_open_ = false;
    bool                  file_open_ = false;
};

} // namespace perennis::firmware
