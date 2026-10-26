/* loopproof — proves the full lift -> compile -> link -> run loop on native
 * Windows, using real PSP code (Metal Gear Solid: Peace Walker's r_title.prx,
 * module "mgp_stage").
 *
 * allegrexrecomp decoded the MIPS/Allegrex .text into the native C in
 * gen/rt_funcs.c. The host compiler (MSVC) compiles that C and links it
 * against the psprecomp runtime. This driver runs one lifted function and
 * checks the result it produces, so a PASS is a *verified* loop, not merely
 * "did the process not crash."
 *
 * Why 0x00000064: it is the module's self-describe function. It has no
 * firmware imports, no computed jumps and no untranslatable instructions --
 * the emitter translated every one of its 15 instructions -- so a correct run
 * exercises the whole pipeline (register file, HI/LO, guest memory, dispatch
 * registration) end to end.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include <psprecomp/cpu.h>
#include <psprecomp/mem.h>
#include <psprecomp/dispatch.h>

#include "rt_funcs.h"   /* declared: psp_unimplemented / psp_syscall / psp_func_* */

/* ---- host-provided symbols (the two only ones the generated C needs) ------ */

/* An instruction the lifter could not translate. We deliberately chose a
 * function that reaches neither of these; if it ever does, fail loudly and
 * report exactly which opcode, rather than fabricate a result. */
void psp_unimplemented(uint32_t addr, const char *what) {
    printf("untranslated instruction at 0x%08x: '%s'\n", (unsigned)addr, what);
    exit(2);
}

/* A firmware import called through the HLE layer. r_title.prx imports none,
 * so hitting this means the analysis is surprising us -- stop and say so. */
void psp_syscall(uint32_t id) {
    printf("unexpected firmware call (NID 0x%08x)\n", (unsigned)id);
    exit(3);
}

int main(void) {
    printf("=== PSP recomp loop proof (native Windows x86-64) =================\n");
    printf("module:   Metal Gear Solid: PeaceWalker  r_title.prx  (mgp_stage)\n");

    /* 1. Back the guest memory map: 16 KB scratch + 2 MB VRAM + 32 MB RAM.
     *    Without this, psp_read32/psp_write32 have nowhere to point. */
    if (psp_mem_init() != 0) {
        printf("FAIL: psp_mem_init()\n");
        return 1;
    }

    /* 2. Register the 14 lifted functions (and 5 interior entry points) in the
     *    address -> function dispatch table, as the runtime expects. */
    psp_recomp_register();
    printf("functions registered in dispatch table: %u\n", psp_dispatch_count());

    /* 3. Prepare known guest inputs.
     *      $a1      = src   (the function does:  lw $a2, 0($a1))
     *    *($a1)    = dst   (the struct the function fills)
     *    Both are main RAM, so both resolve to the host allocation above. */
    const uint32_t src = 0x08000000;   /* $a1                     */
    const uint32_t dst = 0x08000020;   /* the 16-byte output struct */
    psp_cpu_reset();
    psp_write32(src, dst);             /* *($a1) -> output pointer */
    psp_set_reg(PSP_REG_A1, src);      /* $a1    = src            */

    /* 4. RUN the lifted function. This is ordinary x86-64 machine code that
     *    was decoded out of PW's MIPS .text by allegrexrecomp -- the whole
     *    point of the project. */
    psp_func_00000064();

    /* 5. Verify. The MIPS it was lifted from is:
     *      lw   $a2, 0($a1)        ; r_a2 = *$a1 = dst
     *      lui  $v0, 0x0 ; addiu $v0,$v0,1276
     *      sw   $v1(=0),  0($a2)
     *      sw   $v0 (=1276), 12($a2)
     *      sw   $a0(=0),  4($a2)
     *      sw   $v1(=0),  8($a2)
     *    so the struct must read { 0, 0, 0, 1276 }  -- 1276 being the module's
     *    code size, exactly as reported by `allegrexrecomp info`. We check the
     *    real bytes the function wrote into guest RAM. */
    const unsigned got0  = psp_read32(dst + 0);
    const unsigned got4  = psp_read32(dst + 4);
    const unsigned got8  = psp_read32(dst + 8);
    const unsigned got12 = psp_read32(dst + 12);
    printf("lifted function wrote into guest RAM: [0]=%u [4]=%u [8]=%u [12]=%u\n",
           got0, got4, got8, got12);
    printf("guest bad-access counter: %llu\n", (unsigned long long)psp_mem_bad_access);

    const int ok = (got0 == 0u) && (got4 == 0u) && (got8 == 0u) && (got12 == 1276u)
                   && psp_mem_bad_access == 0;

    if (ok) {
        printf("\nPASS: native Windows x86-64 code decoded from PSP MIPS executed,\n"
               "       computed the expected result (module size %u bytes), and\n"
               "       touched guest RAM with zero bad accesses.\n", got12);
        printf("      lift -> compile -> link -> run  ==>  LOOP PROVEN on this box\n");
    } else {
        printf("\nFAIL: output does not match the hand-traced MIPS semantics.\n");
    }
    return ok ? 0 : 1;
}
