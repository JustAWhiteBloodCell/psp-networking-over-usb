/* Host tests for the own hook of A (psp/shim/hook.c, DEC-25). Real Allegrex encodings. */
#include <stdio.h>

#include "hook.h"

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("[FAIL] %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void) {
	/* Instructions that cannot move to a trampoline. */
	const uint32_t bad[] = {
		0x03E00008, /* jr ra */        0x0320F809, /* jalr t9 */     0x0000000C, /* syscall */
		0x0000000D, /* break */        0x08000010, /* j */            0x0C000010, /* jal */
		0x10000003, /* b (beq) */      0x14400002, /* bnez v0 */      0x18400002, /* blez */
		0x1C400002, /* bgtz */         0x50400002, /* beql */         0x04400001, /* bltz */
		0x04110001, /* bal (bgezal) */ 0x42000018, /* eret */         0x45000002, /* bc1f */
		0x49000002, /* bvf (VFPU) */
	};
	for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(hook_insn_moves_badly(bad[i]));
	}
	/* A normal prologue and other plain instructions. */
	const uint32_t ok[] = {
		0x27BDFFF0, /* addiu sp,sp,-16 */ 0xAFBF000C, /* sw ra,12(sp) */ 0x3C028000, /* lui v0,0x8000 */
		0x00000000, /* nop */             0x00851021, /* addu v0,a0,a1 */ 0x40026000, /* mfc0 v0,$12 */
		0x8C820000, /* lw v0,0(a0) */     0x00041080, /* sll v0,a0,2 */
	};
	for (unsigned i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
		CHECK(!hook_insn_moves_badly(ok[i]));
	}

	/* j: same 256 MiB region as pc + 4 only. */
	CHECK(hook_encode_j(0x88012340, 0x88800100) == (0x08000000u | (0x88800100u >> 2 & 0x03FFFFFF)));
	CHECK(hook_encode_j(0x88012340, 0x08800100) == 0);  /* user memory from kernel: out of range */
	CHECK(hook_encode_j(0x88012340, 0x88800102) == 0);  /* not aligned */

	/* A hook with a trampoline. */
	const uint32_t prologue[2] = { 0x27BDFFF0, 0xAFBF000C };
	uint32_t patch[2], tramp[HOOK_TRAMP_WORDS];
	CHECK(hook_build(0x88050000, prologue, 0x88900000, 0x88910000, 1, patch, tramp) == 0);
	CHECK(patch[0] == hook_encode_j(0x88050000, 0x88900000) && patch[1] == 0);
	CHECK(tramp[0] == prologue[0] && tramp[1] == prologue[1]);
	CHECK(tramp[2] == hook_encode_j(0x88910008, 0x88050008) && tramp[3] == 0);  /* back to target + 8 */

	/* A short function ("jr ra" in the second word): no trampoline, but a hook with no original. */
	const uint32_t shortfn[2] = { 0x24020001 /* li v0,1 */, 0x03E00008 /* jr ra */ };
	CHECK(hook_build(0x88050000, shortfn, 0x88900000, 0x88910000, 1, patch, tramp) == -1);
	CHECK(hook_build(0x88050000, shortfn, 0x88900000, 0x88910000, 0, patch, tramp) == 0);
	/* A function that starts with a jump (a thunk). */
	const uint32_t thunk[2] = { 0x08000010, 0x00000000 };
	CHECK(hook_build(0x88050000, thunk, 0x88900000, 0x88910000, 1, patch, tramp) == -1);
	/* Hook function out of j range. */
	CHECK(hook_build(0x88050000, prologue, 0x08900000, 0x88910000, 0, patch, tramp) == -1);

	printf("[DONE] %d checks, %d failed\n", g_checks, g_fail);
	return g_fail ? 1 : 0;
}
