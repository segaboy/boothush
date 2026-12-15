ENTRY(boot)
SECTIONS {
    .text 0 : { KEEP(*(.text.entry)) *(.text*) *(.rodata*) }
    .data : { *(.data*) }
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
    ASSERT(. <= 0x10000, "code overlaps telemetry")
    .state 0x10000 (NOLOAD) : { KEEP(*(.state)) }
    ASSERT(. <= 0x10100, "state too large")
    .visibility 0x10100 : { KEEP(*(.visibility)) }
    .vmstats 0x10110 (NOLOAD) : { KEEP(*(.vmstats)) }
    ASSERT(. <= 0x10140, "visibility overlaps renderer mailbox")
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) }
}
