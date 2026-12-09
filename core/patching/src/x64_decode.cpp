#include "x64_decode.h"

namespace openloader::patching::x64 {
namespace {

constexpr size_t MaxLength = 15;

enum Imm : uint8_t {
	ImmNone = 0,
	Imm8,
	Imm16,
	ImmZ,      // 16 with operand-size prefix, else 32
	ImmRel32,  // always 32 in 64-bit mode
	ImmMov,    // B8-BF: 64 with REX.W, else ImmZ
	ImmMoffs,  // A0-A3: 64-bit address, 32 with address-size prefix
	ImmEnter,  // imm16 + imm8
	ImmGroup3, // F6/F7: immediate only for /0 and /1
	ImmSse4a,  // 0F 78: EXTRQ/INSERTQ imm8, imm8
};

struct OpInfo {
	bool    valid;
	bool    modrm;
	uint8_t imm;
};

constexpr OpInfo PrimaryInfo(uint8_t op) noexcept {
	// Opcodes that are invalid in 64-bit mode. 0x62, 0xC4 and 0xC5 are EVEX and
	// VEX escapes and are handled before the table lookup.
	switch (op) {
	case 0x06: case 0x07: case 0x0E: case 0x16: case 0x17: case 0x1E: case 0x1F:
	case 0x27: case 0x2F: case 0x37: case 0x3F: case 0x60: case 0x61: case 0x82:
	case 0x9A: case 0xCE: case 0xD4: case 0xD5: case 0xD6: case 0xEA:
		return {false, false, ImmNone};
	default:
		break;
	}
	if (op <= 0x3F) {
		switch (op & 7) {
		case 0: case 1: case 2: case 3: return {true, true, ImmNone};
		case 4: return {true, false, Imm8};
		case 5: return {true, false, ImmZ};
		default: return {true, false, ImmNone};
		}
	}
	if (op >= 0x70 && op <= 0x7F) return {true, false, Imm8};
	if (op >= 0x80 && op <= 0x8F) {
		switch (op) {
		case 0x80: case 0x83: return {true, true, Imm8};
		case 0x81: return {true, true, ImmZ};
		default: return {true, true, ImmNone};
		}
	}
	if (op >= 0xB0 && op <= 0xB7) return {true, false, Imm8};
	if (op >= 0xB8 && op <= 0xBF) return {true, false, ImmMov};
	if (op >= 0xD8 && op <= 0xDF) return {true, true, ImmNone};
	if (op >= 0xE0 && op <= 0xE7) return {true, false, Imm8};
	if (op >= 0xA0 && op <= 0xA3) return {true, false, ImmMoffs};
	switch (op) {
	case 0x63: return {true, true, ImmNone};
	case 0x68: return {true, false, ImmZ};
	case 0x69: return {true, true, ImmZ};
	case 0x6A: return {true, false, Imm8};
	case 0x6B: return {true, true, Imm8};
	case 0xA8: return {true, false, Imm8};
	case 0xA9: return {true, false, ImmZ};
	case 0xC0: case 0xC1: return {true, true, Imm8};
	case 0xC2: case 0xCA: return {true, false, Imm16};
	case 0xC6: return {true, true, Imm8};
	case 0xC7: return {true, true, ImmZ};
	case 0xC8: return {true, false, ImmEnter};
	case 0xCD: return {true, false, Imm8};
	case 0xD0: case 0xD1: case 0xD2: case 0xD3: return {true, true, ImmNone};
	case 0xE8: case 0xE9: return {true, false, ImmRel32};
	case 0xEB: return {true, false, Imm8};
	case 0xF6: case 0xF7: return {true, true, ImmGroup3};
	case 0xFE: case 0xFF: return {true, true, ImmNone};
	default: return {true, false, ImmNone};
	}
}

constexpr OpInfo Map0FInfo(uint8_t op) noexcept {
	switch (op) {
	// No ModRM.
	case 0x05: case 0x06: case 0x07: case 0x08: case 0x09: case 0x0B: case 0x0E:
	case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x37:
	case 0x77: case 0xA0: case 0xA1: case 0xA2: case 0xA8: case 0xA9: case 0xAA:
		return {true, false, ImmNone};
	// Invalid or reserved.
	case 0x04: case 0x0A: case 0x0C: case 0x24: case 0x25: case 0x26: case 0x27:
	case 0x36: case 0x39: case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
		return {false, false, ImmNone};
	// ModRM plus imm8.
	case 0x0F: case 0x70: case 0x71: case 0x72: case 0x73: case 0xA4: case 0xAC:
	case 0xBA: case 0xC2: case 0xC4: case 0xC5: case 0xC6:
		return {true, true, Imm8};
	default:
		break;
	}
	if (op == 0x78) return {true, true, ImmSse4a};
	if (op >= 0x80 && op <= 0x8F) return {true, false, ImmRel32};
	if (op >= 0xC8 && op <= 0xCF) return {true, false, ImmNone};
	return {true, true, ImmNone};
}

// VEX/EVEX map 0F opcodes that carry an imm8.
constexpr bool VexMap1HasImm8(uint8_t op) noexcept {
	return (op >= 0x70 && op <= 0x73) || op == 0xC2 || op == 0xC4 || op == 0xC5 || op == 0xC6;
}

// Parses ModRM, SIB and displacement starting at code[pos]. Updates pos.
bool ParseModRM(const uint8_t* code, size_t available, size_t& pos, Instruction& out) noexcept {
	if (pos >= available) return false;
	out.hasModRM = true;
	out.modrm    = code[pos++];
	const uint8_t mod = out.modrm >> 6;
	const uint8_t rm  = out.modrm & 7;
	if (mod == 3) return true;
	uint8_t dispSize = 0;
	if (rm == 4) {
		if (pos >= available) return false;
		const uint8_t sib = code[pos++];
		if (mod == 0 && (sib & 7) == 5) dispSize = 4;
	}
	else if (mod == 0 && rm == 5) {
		dispSize        = 4;
		out.ripRelative = true;
	}
	if (mod == 1) dispSize = 1;
	if (mod == 2) dispSize = 4;
	if (dispSize != 0) {
		out.dispOffset = static_cast<uint8_t>(pos);
		out.dispSize   = dispSize;
		pos += dispSize;
	}
	return pos <= available;
}

bool FinishImmediate(size_t available, size_t& pos, uint8_t size, Instruction& out) noexcept {
	if (size != 0) {
		out.immOffset = static_cast<uint8_t>(pos);
		out.immSize   = size;
		pos += size;
	}
	if (pos > available || pos > MaxLength) return false;
	out.length = static_cast<uint8_t>(pos);
	return true;
}

void ClassifyBranch(const uint8_t* code, Instruction& out) noexcept {
	const uint8_t op = out.opcode;
	if (out.map == OpcodeMap::Primary) {
		if (op == 0xE8) out.branch = Branch::CallRel32;
		else if (op == 0xE9) out.branch = Branch::JmpRel32;
		else if (op == 0xEB) out.branch = Branch::JmpRel8;
		else if ((op & 0xF0) == 0x70) out.branch = Branch::JccRel8;
		else if ((op & 0xFC) == 0xE0) out.branch = Branch::LoopRel8;
		else if (op == 0xC7 && out.modrm == 0xF8) out.branch = Branch::XBeginRel;
	}
	else if (out.map == OpcodeMap::Map0F && (op & 0xF0) == 0x80) {
		out.branch = Branch::JccRel32;
	}
	if (out.branch == Branch::None) return;
	if (out.branch == Branch::JccRel8 || out.branch == Branch::JccRel32) out.condition = static_cast<uint8_t>(op & 0x0F);
	const uint8_t* imm = code + out.immOffset;
	switch (out.immSize) {
	case 1: out.relative = static_cast<int8_t>(imm[0]); break;
	case 2: out.relative = static_cast<int16_t>(imm[0] | (imm[1] << 8)); break;
	default: out.relative = static_cast<int32_t>(static_cast<uint32_t>(imm[0]) | (static_cast<uint32_t>(imm[1]) << 8) | (static_cast<uint32_t>(imm[2]) << 16) | (static_cast<uint32_t>(imm[3]) << 24)); break;
	}
}

}

bool Decode(const uint8_t* code, size_t available, Instruction& out) noexcept {
	out = Instruction{};
	if (code == nullptr || available == 0) return false;
	if (available > MaxLength) available = MaxLength;

	size_t  pos       = 0;
	bool    rex       = false;
	uint8_t repPrefix = 0;  // the last of F2/F3 selects the SSE form
	for (;;) {
		if (pos >= available) return false;
		const uint8_t b = code[pos];
		if (b == 0x66) {
			out.operand16 = true;
		}
		else if (b == 0x67) {
			out.address32 = true;
		}
		else if (b == 0xF2 || b == 0xF3) {
			repPrefix = b;
		}
		else if (b == 0xF0 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65) {
		}
		else if ((b & 0xF0) == 0x40) {
			// REX applies only when it directly precedes the opcode; a later
			// legacy prefix cancels it.
			rex       = true;
			out.rexW  = (b & 0x08) != 0;
			++pos;
			continue;
		}
		else {
			break;
		}
		if (rex) {
			rex      = false;
			out.rexW = false;
		}
		++pos;
	}

	const uint8_t first = code[pos++];

	// VEX (C4/C5) and EVEX (62) are always escapes in 64-bit mode.
	if (first == 0xC4 || first == 0xC5 || first == 0x62) {
		uint8_t map = 1;
		if (first == 0xC5) {
			if (pos + 1 > available) return false;
			pos += 1;
		}
		else if (first == 0xC4) {
			if (pos + 2 > available) return false;
			map      = code[pos] & 0x1F;
			out.rexW = (code[pos + 1] & 0x80) != 0;
			pos += 2;
		}
		else {
			if (pos + 3 > available) return false;
			map      = code[pos] & 0x07;
			out.rexW = (code[pos + 1] & 0x80) != 0;
			pos += 3;
		}
		if (map != 1 && map != 2 && map != 3 && !(first == 0x62 && (map == 5 || map == 6))) return false;
		if (pos >= available) return false;
		out.vex    = true;
		out.opcode = code[pos++];
		// VEX 0F 84/85 are Knights Corner mask branches (jkzd/jknzd), #UD on
		// every other x86-64 processor.
		if (first != 0x62 && map == 1 && (out.opcode == 0x84 || out.opcode == 0x85)) return false;
		out.map    = map == 1 ? OpcodeMap::Map0F : map == 2 ? OpcodeMap::Map0F38 : map == 3 ? OpcodeMap::Map0F3A : OpcodeMap::Map0F38;
		const bool noModRM = map == 1 && out.opcode == 0x77 && first != 0x62;  // vzeroupper / vzeroall
		if (!noModRM && !ParseModRM(code, available, pos, out)) return false;
		const bool imm8 = map == 3 || (map == 1 && VexMap1HasImm8(out.opcode));
		return FinishImmediate(available, pos, imm8 ? 1 : 0, out);
	}

	OpInfo  info{};
	uint8_t opcode = first;
	if (first == 0x0F) {
		if (pos >= available) return false;
		opcode = code[pos++];
		if (opcode == 0x38 || opcode == 0x3A) {
			if (pos >= available) return false;
			out.map    = opcode == 0x38 ? OpcodeMap::Map0F38 : OpcodeMap::Map0F3A;
			out.opcode = code[pos++];
			if (!ParseModRM(code, available, pos, out)) return false;
			return FinishImmediate(available, pos, out.map == OpcodeMap::Map0F3A ? 1 : 0, out);
		}
		out.map = OpcodeMap::Map0F;
		info    = Map0FInfo(opcode);
	}
	else {
		info = PrimaryInfo(opcode);
	}
	out.opcode = opcode;
	if (!info.valid) return false;
	// AMD XOP uses 8F with ModRM.reg != 0; not supported.
	if (out.map == OpcodeMap::Primary && opcode == 0x8F && pos < available && ((code[pos] >> 3) & 7) != 0) return false;
	if (out.map == OpcodeMap::Map0F && opcode >= 0x20 && opcode <= 0x23) {
		// MOV to/from CR and DR ignore ModRM.mod: the operand is always a
		// register, with no SIB byte or displacement.
		if (pos >= available) return false;
		out.hasModRM = true;
		out.modrm    = code[pos++];
	}
	else if (info.modrm && !ParseModRM(code, available, pos, out)) {
		return false;
	}

	// REX.W overrides 0x66 for the operand size.
	const bool operand16 = out.operand16 && !out.rexW;
	uint8_t    immSize   = 0;
	switch (info.imm) {
	case ImmNone: break;
	case Imm8: immSize = 1; break;
	case Imm16: immSize = 2; break;
	case ImmZ: immSize = operand16 ? 2 : 4; break;
	case ImmRel32: immSize = 4; break;
	case ImmMov: immSize = out.rexW ? 8 : (operand16 ? 2 : 4); break;
	case ImmMoffs: immSize = out.address32 ? 4 : 8; break;
	case ImmEnter: immSize = 3; break;
	case ImmGroup3:
		if (out.ModRMReg() <= 1) immSize = opcode == 0xF6 ? 1 : (operand16 ? 2 : 4);
		break;
	case ImmSse4a:
		// SSE4a EXTRQ (66) and INSERTQ (F2) take two imm8; plain 0F 78 is VMREAD.
		immSize = repPrefix == 0xF2 || (repPrefix == 0 && out.operand16) ? 2 : 0;
		break;
	default: return false;
	}
	if (!FinishImmediate(available, pos, immSize, out)) return false;
	ClassifyBranch(code, out);
	return true;
}

}
