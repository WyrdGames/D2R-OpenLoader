#pragma once

#include <cstddef>
#include <cstdint>

namespace openloader::patching::x64 {

enum class OpcodeMap : uint8_t {
	Primary = 0,  // one-byte opcodes
	Map0F   = 1,
	Map0F38 = 2,
	Map0F3A = 3,
};

// Instructions whose immediate is a displacement from the next instruction.
enum class Branch : uint8_t {
	None = 0,
	CallRel32,  // E8
	JmpRel8,    // EB
	JmpRel32,   // E9
	JccRel8,    // 70-7F
	JccRel32,   // 0F 80-8F
	LoopRel8,   // E0-E3: LOOPNE, LOOPE, LOOP, JRCXZ (no rel32 form)
	XBeginRel,  // C7 F8: XBEGIN rel32 (rel16 with 0x66)
};

// Length and operand layout of one 64-bit mode instruction. Only what the
// trampoline builder needs: total length, opcode, ModRM, and where the
// displacement and immediate sit so RIP-relative and relative-branch operands
// can be rewritten.
struct Instruction {
	uint8_t   length     = 0;
	OpcodeMap map        = OpcodeMap::Primary;
	uint8_t   opcode     = 0;
	bool      vex        = false;  // VEX or EVEX encoded
	bool      hasModRM   = false;
	uint8_t   modrm      = 0;
	bool      ripRelative = false; // ModRM mod=00 rm=101
	uint8_t   dispOffset = 0;
	uint8_t   dispSize   = 0;
	uint8_t   immOffset  = 0;
	uint8_t   immSize    = 0;      // total immediate bytes (ENTER: 3)
	bool      rexW       = false;
	bool      operand16  = false;  // 0x66 prefix
	bool      address32  = false;  // 0x67 prefix
	Branch    branch     = Branch::None;
	uint8_t   condition  = 0;      // low nibble of a JccRel8/JccRel32 opcode
	int32_t   relative   = 0;      // branch displacement from the end of the instruction

	uint8_t ModRMReg() const noexcept { return static_cast<uint8_t>((modrm >> 3) & 7); }
};

// Decodes the instruction at `code`, reading at most `available` bytes (and
// never more than 15). Returns false for invalid or unsupported encodings.
bool Decode(const uint8_t* code, size_t available, Instruction& out) noexcept;

}
