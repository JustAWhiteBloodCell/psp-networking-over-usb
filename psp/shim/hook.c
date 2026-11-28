/* The instruction part of the own hook (hook.h). No PSP calls: the host tests use this file too. */
#include "hook.h"

#define NOP 0x00000000u

int hook_insn_moves_badly(uint32_t insn) {
	const uint32_t op = insn >> 26;
	switch (op) {
	case 0x00: {  /* SPECIAL */
		const uint32_t fn = insn & 0x3F;
		return fn == 0x08 || fn == 0x09 || fn == 0x0C || fn == 0x0D;  /* jr, jalr, syscall, break */
	}
	case 0x01:  /* REGIMM: bltz, bgez, bltzal, bgezal and the "likely" forms */
	case 0x02:  /* j */
	case 0x03:  /* jal */
	case 0x04: case 0x05: case 0x06: case 0x07:  /* beq, bne, blez, bgtz */
	case 0x14: case 0x15: case 0x16: case 0x17:  /* beql, bnel, blezl, bgtzl */
		return 1;
	case 0x10: {  /* COP0: eret, and the branches of rs = 0x08 */
		const uint32_t rs = (insn >> 21) & 0x1F;
		return rs == 0x08 || (insn & 0x3F) == 0x18;
	}
	case 0x11:  /* COP1: bc1f, bc1t and the likely forms */
	case 0x12:  /* COP2 / VFPU: the branches */
		return ((insn >> 21) & 0x1F) == 0x08;
	default:
		return 0;
	}
}

uint32_t hook_encode_j(uint32_t pc, uint32_t target) {
	if ((target & 3) || ((pc + 4) & 0xF0000000u) != (target & 0xF0000000u)) {
		return 0;
	}
	return 0x08000000u | ((target >> 2) & 0x03FFFFFFu);
}

int hook_build(uint32_t target, const uint32_t orig[2], uint32_t func, uint32_t tramp, int want_tramp,
	uint32_t patch[2], uint32_t tramp_words[HOOK_TRAMP_WORDS]) {
	const uint32_t j = hook_encode_j(target, func);
	if (!j) return -1;
	patch[0] = j;
	patch[1] = NOP;
	if (!want_tramp) return 0;
	if (hook_insn_moves_badly(orig[0]) || hook_insn_moves_badly(orig[1])) return -1;
	const uint32_t back = hook_encode_j(tramp + 8, target + 8);
	if (!back) return -1;
	tramp_words[0] = orig[0];
	tramp_words[1] = orig[1];
	tramp_words[2] = back;
	tramp_words[3] = NOP;
	return 0;
}
