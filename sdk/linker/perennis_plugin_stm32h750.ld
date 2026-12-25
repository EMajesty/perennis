/*
 * Perennis Native Plugin Fixed-Address Overlay Linker Script (STM32H750IB)
 *
 * Targets the Electrosmith Daisy Seed / Seed3 host plugin overlay slot:
 *   - PLUGIN_SLOT  : 0x24040000 .. 0x2407FFFF (256 KB in D1 AXI SRAM)
 *   - PLUGIN_SDRAM : 0xC0400000 .. 0xC3FFFFFF (60 MB in external SDRAM, optional static .sdram_bss)
 *
 * All addresses MUST match sdk/include/perennis/memory_map.h.
 * No startup files or interrupt vectors are included; execution enters via
 * PerennisImageHeader.entry_fn_addr (perennis_plugin_entry).
 */

ENTRY(perennis_plugin_entry)

MEMORY
{
    PLUGIN_SLOT  (RWX) : ORIGIN = 0x24040000, LENGTH = 256K
    PLUGIN_SDRAM (RW)  : ORIGIN = 0xC0400000, LENGTH = 60M
}

SECTIONS
{
    .perennis_header : ALIGN(32)
    {
        _perennis_image_start = .;
        KEEP(*(.perennis_header))
        . = ALIGN(32);
    } > PLUGIN_SLOT

    .text : ALIGN(4)
    {
        *(.text)
        *(.text.*)
        *(.glue_7)
        *(.glue_7t)
        . = ALIGN(4);
    } > PLUGIN_SLOT

    .rodata : ALIGN(4)
    {
        *(.rodata)
        *(.rodata.*)
        . = ALIGN(4);
    } > PLUGIN_SLOT

    .init_array : ALIGN(4)
    {
        _perennis_init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array*))
        . = ALIGN(4);
        _perennis_init_array_end = .;
    } > PLUGIN_SLOT

    .fini_array : ALIGN(4)
    {
        _perennis_fini_array_start = .;
        KEEP(*(.fini_array*))
        KEEP(*(SORT(.fini_array.*)))
        . = ALIGN(4);
        _perennis_fini_array_end = .;
    } > PLUGIN_SLOT

    .data : ALIGN(4)
    {
        _perennis_data_start = .;
        *(.data)
        *(.data.*)
        . = ALIGN(4);
        _perennis_data_end = .;
        _perennis_image_load_end = .;
    } > PLUGIN_SLOT

    .bss (NOLOAD) : ALIGN(4)
    {
        _perennis_bss_start = .;
        *(.bss)
        *(.bss.*)
        *(COMMON)
        . = ALIGN(4);
        _perennis_bss_end = .;
    } > PLUGIN_SLOT

    .sdram_bss (NOLOAD) : ALIGN(32)
    {
        _perennis_sdram_bss_start = .;
        *(.sdram_bss)
        *(.sdram_bss.*)
        . = ALIGN(32);
        _perennis_sdram_bss_end = .;
    } > PLUGIN_SDRAM

    _perennis_image_load_size = _perennis_image_load_end - _perennis_image_start;
    _perennis_bss_size        = _perennis_bss_end - _perennis_bss_start;
    _perennis_sdram_bss_size  = _perennis_sdram_bss_end - _perennis_sdram_bss_start;

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.eh_frame*)
        *(.comment)
        *(.note*)
    }
}
