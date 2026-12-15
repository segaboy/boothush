/* ST018 custom board, little-endian ARM state. The loader sets SP=0x3ff0. */
ENTRY(boot)
mailbox = 0x10000;
SECTIONS {
    .text 0 : { KEEP(*(.text.entry)) *(.text*) *(.rodata*) }
    .data : { *(.data*) }
    ASSERT(. <= 0x800, "ST018 code overlaps results")
    .pvs_result 0x800 : { *(.pvs_result) }
    .pvs_job 0x1000 : { *(.pvs_job) }
    .pvs_nodes 0x1800 (NOLOAD) : { *(.pvs_nodes) *(.bss*) }
    ASSERT(. <= 0x3000, "ST018 workspace overlaps stack")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }
}
