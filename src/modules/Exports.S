// The addresses of everything in exports.inc, in flash. Not what modules read:
// Store.cpp copies this table to a fixed sector (kTableAddress), because this
// one moves with every build. Listing a function here also keeps it in the
// firmware when no built-in effect calls it.
#ifdef LAMP_MODULES
#define EXPORT(symbol) .word symbol;
    .section .irom0.text.modules_exports, "a"
    .align 4
    .global modules_exports
    .global modules_exports_end
modules_exports:
#include "exports.inc"
modules_exports_end:
#endif
