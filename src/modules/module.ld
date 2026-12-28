/* One effect as one block: header, constants, code, vtable. Linked twice at
   different addresses by tools/module.py; the words that differ are the ones
   the lamp has to relocate. */
SECTIONS
{
    . = BASE;
    .image :
    {
        . = . + 64;                         /* modules::Header, filled in by the tool */
        KEEP(*effect.o(.irom.text*))        /* the descriptor is among these: the root */
        *(.irom0.pstr.*)
        *(.irom.text*)
        *(.rodata._ZTV*)
        *(.literal .literal.* .text .text.*)
        . = ALIGN(4);
    }
    /* Would need RAM or byte reads from flash: the tool refuses a module where
       this is not empty. */
    .forbidden : { *(.data .data.* .bss .bss.* COMMON .rodata .rodata.*) }
    /DISCARD/ : { *(.ctors .ctors.* .init_array* .comment .debug* .xtensa.info .xt.*) }
}
