/*
 * Perennis Host Firmware Linker Script for STM32H750IB (BOOT_QSPI via DaisyBootloader)
 *
 * Adapted from libDaisy core/STM32H750IB_qspi.lds (MIT/BSD) with explicit
 * non-overlapping reservation of the Perennis native plugin memory regions:
 *   - HOST_SRAM       : 0x24000000 .. 0x2403FFFF (256 KB) Host .data/.bss/FatFS/SD DMA staging
 *   - PLUGIN_SLOT     : 0x24040000 .. 0x2407FFFF (256 KB) Fixed-address native plugin overlay
 *   - RAM_D2_DMA      : 0x30000000 .. 0x30007FFF (32 KB)  Non-cacheable SAI audio DMA buffers
 *   - PLUGIN_FAST_RAM : 0x30008000 .. 0x30047FFF (256 KB) Host-managed plugin fast RAM arena
 *   - HOST_SDRAM      : 0xC0000000 .. 0xC03FFFFF (4 MB)   Host SDRAM
 *   - PLUGIN_SDRAM    : 0xC0400000 .. 0xC3FFFFFF (60 MB)  Plugin static .sdram_bss + SDRAM arena
 */

ENTRY(Reset_Handler)

MEMORY
{
    FLASH           (RX)  : ORIGIN = 0x08000000, LENGTH = 128K
    DTCMRAM         (RWX) : ORIGIN = 0x20000000, LENGTH = 128K
    HOST_SRAM       (RWX) : ORIGIN = 0x24000000, LENGTH = 256K
    PLUGIN_SLOT     (RWX) : ORIGIN = 0x24040000, LENGTH = 256K
    RAM_D2_DMA      (RWX) : ORIGIN = 0x30000000, LENGTH = 32K
    PLUGIN_FAST_RAM (RWX) : ORIGIN = 0x30008000, LENGTH = 256K
    RAM_D3          (RWX) : ORIGIN = 0x38000000, LENGTH = 64K
    BACKUP_SRAM     (RWX) : ORIGIN = 0x38800000, LENGTH = 4K
    ITCMRAM         (RWX) : ORIGIN = 0x00000000, LENGTH = 64K
    HOST_SDRAM      (RWX) : ORIGIN = 0xC0000000, LENGTH = 4M
    PLUGIN_SDRAM    (RWX) : ORIGIN = 0xC0400000, LENGTH = 60M
    QSPIFLASH       (RX)  : ORIGIN = 0x90040000, LENGTH = 7936K
}

_estack = 0x20020000;

SECTIONS
{
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > QSPIFLASH

    .text :
    {
        . = ALIGN(4);
        _stext = .;
        *(.text)
        *(.text*)
        *(.rodata)
        *(.rodata*)
        *(.glue_7)
        *(.glue_7t)
        KEEP(*(.init))
        KEEP(*(.fini))
        . = ALIGN(4);
        _etext = .;
    } > QSPIFLASH

    .ARM.extab :
    {
        . = ALIGN(4);
        *(.ARM.extab)
        *(.gnu.linkonce.armextab.*)
        . = ALIGN(4);
    } > QSPIFLASH

    .exidx :
    {
        . = ALIGN(4);
        PROVIDE(__exidx_start = .);
        *(.ARM.exidx*)
        . = ALIGN(4);
        PROVIDE(__exidx_end = .);
    } > QSPIFLASH

    .ARM.attributes 0 : { *(.ARM.attributes) }

    .preinit_array :
    {
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array*))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } > QSPIFLASH

    .init_array :
    {
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array*))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > QSPIFLASH

    .fini_array :
    {
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(.fini_array*))
        KEEP(*(SORT(.fini_array.*)))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } > QSPIFLASH

    .sram1_bss (NOLOAD) :
    {
        . = ALIGN(4);
        _ssram1_bss = .;
        PROVIDE(__sram1_bss_start__ = _ssram1_bss);
        *(.sram1_bss)
        *(.sram1_bss*)
        . = ALIGN(4);
        _esram1_bss = .;
        PROVIDE(__sram1_bss_end__ = _esram1_bss);
    } > RAM_D2_DMA

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        PROVIDE(__data_start__ = _sdata);
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
        PROVIDE(__data_end__ = _edata);
    } > HOST_SRAM AT > QSPIFLASH

    _sidata = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        PROVIDE(__bss_start__ = _sbss);
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
        PROVIDE(__bss_end__ = _ebss);
    } > HOST_SRAM

    .plugin_slot (NOLOAD) : ALIGN(32)
    {
        PROVIDE(_perennis_plugin_slot_start = ORIGIN(PLUGIN_SLOT));
        PROVIDE(_perennis_plugin_slot_end = ORIGIN(PLUGIN_SLOT) + LENGTH(PLUGIN_SLOT));
        . = ORIGIN(PLUGIN_SLOT) + LENGTH(PLUGIN_SLOT);
    } > PLUGIN_SLOT

    .plugin_fast_ram (NOLOAD) : ALIGN(32)
    {
        PROVIDE(_perennis_plugin_fast_ram_start = ORIGIN(PLUGIN_FAST_RAM));
        PROVIDE(_perennis_plugin_fast_ram_end = ORIGIN(PLUGIN_FAST_RAM) + LENGTH(PLUGIN_FAST_RAM));
        . = ORIGIN(PLUGIN_FAST_RAM) + LENGTH(PLUGIN_FAST_RAM);
    } > PLUGIN_FAST_RAM

    .dtcmram_bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sdtcmram_bss = .;
        PROVIDE(__dtcmram_bss_start__ = _sdtcmram_bss);
        *(.dtcmram_bss)
        *(.dtcmram_bss*)
        . = ALIGN(4);
        _edtcmram_bss = .;
        PROVIDE(__dtcmram_bss_end__ = _edtcmram_bss);
    } > DTCMRAM

    .sdram_bss (NOLOAD) :
    {
        . = ALIGN(4);
        _ssdram_bss = .;
        PROVIDE(__sdram_bss_start = _ssdram_bss);
        *(.sdram_bss)
        *(.sdram_bss*)
        . = ALIGN(4);
        _esdram_bss = .;
        PROVIDE(__sdram_bss_end = _esdram_bss);
    } > HOST_SDRAM

    .plugin_sdram (NOLOAD) : ALIGN(32)
    {
        PROVIDE(_perennis_plugin_sdram_start = ORIGIN(PLUGIN_SDRAM));
        PROVIDE(_perennis_plugin_sdram_end = ORIGIN(PLUGIN_SDRAM) + LENGTH(PLUGIN_SDRAM));
        . = ORIGIN(PLUGIN_SDRAM) + LENGTH(PLUGIN_SDRAM);
    } > PLUGIN_SDRAM

    .backup_sram (NOLOAD) :
    {
        . = ALIGN(4);
        _sbackup_sram = .;
        PROVIDE(__backup_sram_start = _sbackup_sram);
        *(.backup_sram)
        *(.backup_sram*)
        . = ALIGN(4);
        _ebackup_sram = .;
        PROVIDE(__backup_sram_end = _ebackup_sram);
    } > BACKUP_SRAM

    .heap (NOLOAD) :
    {
        . = ALIGN(4);
        PROVIDE(__heap_start__ = .);
        PROVIDE(__heap_start = .);
        KEEP(*(.heap))
        . = ALIGN(4);
        PROVIDE(__heap_end = .);
        PROVIDE(__heap_end__ = .);
    } > HOST_SRAM

    PROVIDE(end = .);

    .reserved_for_stack (NOLOAD) :
    {
        . = ALIGN(4);
        PROVIDE(__reserved_for_stack_start__ = .);
        KEEP(*(.reserved_for_stack))
        . = ALIGN(4);
        PROVIDE(__reserved_for_stack_end__ = .);
    } > DTCMRAM

    DISCARD :
    {
        libc.a ( * )
        libm.a ( * )
        libgcc.a ( * )
    }
}
