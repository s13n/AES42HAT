MEMORY {
    FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 64K
    RAM (rwx)  : ORIGIN = 0x10000000, LENGTH = 8K
}

SECTIONS {
    /* Place vector table at the beginning of flash */
    /* Then fill the rest of the first sector with 0xFF: user code starts in
       the second sector, clear of the CRP word at 0x2FC. Inside a section,
       the location counter is relative to the section's start, which is 0
       here; FILL takes effect as the section has contents. */
    .isr_vector : {
        KEEP(*(.isr_vector))
        FILL(0xFF)
        . = 0x400;
    } > FLASH

    /* User code starts at second sector */
    .text : {
        /* Global Section Table */
        . = ALIGN(4) ;
        __section_table_start = .;
        __data_section_table = .;
        LONG(LOADADDR(.data));
        LONG(    ADDR(.data)) ;
        LONG(  SIZEOF(.data));
        __data_section_table_end = .;
        __bss_section_table = .;
        LONG(    ADDR(.bss));
        LONG(  SIZEOF(.bss));
        __bss_section_table_end = .;
        __section_table_end = . ;
        /* End of Global Section Table */

        *(.text*)
        
        /* C++ constructors etc */
        . = ALIGN(4);
        __preinit_array_start = .;
        KEEP (*(.preinit_array))
        __preinit_array_end = .;
        
        . = ALIGN(4);
        __init_array_start = .;
        KEEP (*(SORT(.init_array.*)))
        KEEP (*(.init_array))
        __init_array_end = .;
        
        . = ALIGN(4);
        KEEP(*(.init))
        KEEP(*(.fini));
        
        . = ALIGN(4);
        KEEP (*crtbegin.o(.ctors))
        KEEP (*(EXCLUDE_FILE (*crtend.o) .ctors))
        KEEP (*(SORT(.ctors.*)))
        KEEP (*crtend.o(.ctors))
        
        . = ALIGN(4);
        KEEP (*crtbegin.o(.dtors))
        KEEP (*(EXCLUDE_FILE (*crtend.o) .dtors))
        KEEP (*(SORT(.dtors.*)))
        KEEP (*crtend.o(.dtors))
        /* End C++ */

        *(.rodata*)
    } > FLASH

    .bss : {
        /* First, as RAM starts 512-byte aligned: the DMA descriptor table */
        KEEP(*(.bss.dma_descs))
        *(.bss*)
        *(COMMON)
    } > RAM

    /* Initialized data: runs in RAM, its initial values are stored in flash
       (LOADADDR, used by the section table above). After .bss, so that the
       DMA descriptor table stays at the start of RAM. */
    .data : ALIGN(4) {
        *(.data*)
        . = ALIGN(4);
    } > RAM AT> FLASH
}

/* Stack placement */
PROVIDE(__stack = ORIGIN(RAM) + LENGTH(RAM));
PROVIDE(__stacklimit = __stack - 0x800);    /* reserve 2k for stack */
