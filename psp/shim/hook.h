/*
 * Function hooks for A (DOC-20 section 3.3). The CFW does the hook when it has
 * sctrlHENHijackFunction (ARK-4). Else A does it itself (PRO CFW has no such function, DEC-25).
 *
 * The own hook: the first 2 instructions of the target become "j func; nop". A trampoline runs
 * the 2 saved instructions, then jumps to target + 8. The trampoline is the "original function".
 */
#ifndef PNOU_HOOK_H
#define PNOU_HOOK_H

#include <stdint.h>

#define HOOK_TRAMP_WORDS 4

/* 1 if the instruction changes the control flow (jump, branch, eret, syscall, break) or reads
 * the PC. Such an instruction cannot move to a trampoline. */
int hook_insn_moves_badly(uint32_t insn);

/* "j target" at pc, or 0 if target is not in the same 256 MiB region as pc + 4. */
uint32_t hook_encode_j(uint32_t pc, uint32_t target);

/*
 * Makes the patch for the target and, if want_tramp, the trampoline. orig[0..1] are the first 2
 * words of the target. Returns 0, or -1 if the hook is not possible (out of j range, or with
 * want_tramp: a saved instruction that cannot move).
 */
int hook_build(uint32_t target, const uint32_t orig[2], uint32_t func, uint32_t tramp, int want_tramp,
	uint32_t patch[2], uint32_t tramp_words[HOOK_TRAMP_WORDS]);

#endif
