/* 0x00166230 — Crashbreaker callback (workaround).
 * Called via function pointer from fn_00165CE0 -> fn_001B0030.
 * Original x86 function not yet lifted.
 * fn_00165CE0 passes a pointer to a result byte (set to 0, then checked).
 * This workaround writes 1 to that byte so the success path is taken. */
#include "decomp/decomp.h"
extern void boot_log(const char *, ...);

uint32_t fn_00166230(uint32_t result_byte_ptr, uint32_t unused1, uint32_t unused2, uint32_t unused3, uint32_t a_s0)
{
    XB_COV(3786);  /* different from fn_00165CE0's 3404 */
    (void)unused1; (void)unused2; (void)unused3; (void)a_s0;
    if (result_byte_ptr) {
        *(volatile uint8_t *)result_byte_ptr = 1;
    }
    return 1;
}