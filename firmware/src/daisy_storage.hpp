#pragma once

#include <daisy_seed.h>
#include <perennis/runtime/storage_interface.hpp>

namespace perennis::firmware {

/**
 * FatFS / SDMMC1 implementation of perennis::runtime::IStorage (read + write).
 *
 * IMPORTANT STM32H750IB requirement:
 * Instances of DaisySdStorage MUST reside in D1 AXI SRAM (HOST_SRAM, .bss),
 * NOT in DTCMRAM, because SDMMC1 IDMA cannot access DTCMRAM.
 *
 * Any caller buffer that is not 32-byte aligned or resides outside D1 AXI SRAM
 * is automatically bounced through an internal 32B-aligned AXI SRAM buffer to
 * guarantee DMA reliability and prevent L1 D-Cache line tearing.
 */
class DaisySdStorage : public runtime::IStorage {
  public:
    bool InitAndMount(bool four_bit_bus = true);
    void Unmount();

    bool                   IsMounted() const override { return mounted_; }
    runtime::StorageStatus EnsureDir(const char* path) override;
    runtime::StorageStatus OpenDir(const char* path) override;
    runtime::StorageStatus NextDirEntry(runtime::DirEntry& out_entry) override;
    void                   CloseDir() override;

    runtime::StorageStatus OpenFileRead(const char* path, uint32_t& out_size) override;
    runtime::StorageStatus ReadFile(void* dst, size_t bytes, size_t& out_read) override;
    void                   CloseFile() override;

    runtime::StorageStatus OpenFileWrite(const char* path) override;
    runtime::StorageStatus WriteFile(const void* src, size_t bytes, size_t& out_written) override;
    runtime::StorageStatus DeleteFile(const char* path) override;

  private:
    static bool IsAxiDmaSafe(const void* ptr, size_t len);

    daisy::SdmmcHandler   sdmmc_{};
    daisy::FatFSInterface fsi_{};
    DIR                   dir_{};
    FIL                   file_{};
    alignas(32) uint8_t   dma_bounce_[512]{};
    bool                  mounted_   = false;
    bool                  dir_open_  = false;
    bool                  file_open_ = false;
};

} // namespace perennis::firmware
