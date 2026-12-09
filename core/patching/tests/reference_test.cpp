// Differential tests of the x64 length decoder and the trampoline builder
// against Zydis.
// Decoder corpora:
// structured every opcode of the legacy maps with every ModRM byte under
// common prefix sets, plus VEX and EVEX opcode sweeps
// random seeded uniformly random byte strings
// mutated seeded mutations (prefix insertion, byte and bit changes)
// of real instructions
// For every input both decoders run on the same bytes. When both accept, the
// length, the presence and offset of a RIP-relative displacement, and the kind
// and target of a relative branch must agree. When Zydis accepts and ours
// rejects, the encoding must be one of the documented refusals. When Zydis
// rejects and ours accepts, the encoding is #UD on hardware; it is counted but
// not a failure.
// Trampoline tests hook real prologues (or a synthetic set) in an executable
// copy of the image with the detour placed more than 2 GiB away, then compare
// the relocated code to the original instruction by instruction with Zydis and,
// where the prologue only touches registers, the stack and readable image data,
// execute both and compare register, flag, stack and scratch memory state.
// Exit codes: 0 pass, 1 failure, 77 skipped (the DLL is not available).

#include "hook_engine.h"
#include "x64_decode.h"

#include <Zydis/Zydis.h>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace x64   = openloader::patching::x64;
namespace hooks = openloader::patching::hooks;
using Bytes     = std::vector<uint8_t>;

namespace {

constexpr int ExitSkip = 77;

struct Options {
	uint64_t    seed  = 0x0D2C0DE5EEDull;
	uint64_t    count = 4'000'000;
};
Options g_options;

std::string Hex(const uint8_t* bytes, size_t size) {
	std::string text;
	char        buffer[4];
	for (size_t i = 0; i < size; ++i) {
		std::snprintf(buffer, sizeof(buffer), i == 0 ? "%02X" : " %02X", bytes[i]);
		text += buffer;
	}
	return text;
}

// ---------------------------------------------------------------------------
// Reference decoding.
// ---------------------------------------------------------------------------

struct Reference {
	bool                    valid = false;
	ZydisDecodedInstruction insn{};
	ZydisDecodedOperand     ops[ZYDIS_MAX_OPERAND_COUNT]{};
};

ZydisDecoder& Decoder() {
	static ZydisDecoder decoder = [] {
		ZydisDecoder d{};
		ZydisDecoderInit(&d, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
		return d;
	}();
	return decoder;
}

bool DecodeReference(const uint8_t* code, size_t size, Reference& out) {
	out.valid = ZYAN_SUCCESS(ZydisDecoderDecodeFull(&Decoder(), code, size, &out.insn, out.ops));
	return out.valid;
}

int JccCondition(ZydisMnemonic mnemonic) {
	switch (mnemonic) {
	case ZYDIS_MNEMONIC_JO: return 0x0;
	case ZYDIS_MNEMONIC_JNO: return 0x1;
	case ZYDIS_MNEMONIC_JB: return 0x2;
	case ZYDIS_MNEMONIC_JNB: return 0x3;
	case ZYDIS_MNEMONIC_JZ: return 0x4;
	case ZYDIS_MNEMONIC_JNZ: return 0x5;
	case ZYDIS_MNEMONIC_JBE: return 0x6;
	case ZYDIS_MNEMONIC_JNBE: return 0x7;
	case ZYDIS_MNEMONIC_JS: return 0x8;
	case ZYDIS_MNEMONIC_JNS: return 0x9;
	case ZYDIS_MNEMONIC_JP: return 0xA;
	case ZYDIS_MNEMONIC_JNP: return 0xB;
	case ZYDIS_MNEMONIC_JL: return 0xC;
	case ZYDIS_MNEMONIC_JNL: return 0xD;
	case ZYDIS_MNEMONIC_JLE: return 0xE;
	case ZYDIS_MNEMONIC_JNLE: return 0xF;
	default: return -1;
	}
}

// The comparable facts of one instruction, from either decoder.
struct Facts {
	bool       valid      = false;
	int        length     = 0;
	bool       rip        = false;
	int        dispOffset = 0;
	x64::Branch branch    = x64::Branch::None;
	int        condition  = -1;
	uint64_t   target     = 0;
	bool       otherRelative = false;  // a relative operand ours has no kind for
};

Facts FromReference(const Reference& ref, uint64_t address) {
	Facts facts;
	if (!ref.valid) return facts;
	const ZydisDecodedInstruction& insn = ref.insn;
	facts.valid  = true;
	facts.length = insn.length;
	for (uint8_t i = 0; i < insn.operand_count; ++i) {
		const ZydisDecodedOperand& op = ref.ops[i];
		if (op.type == ZYDIS_OPERAND_TYPE_MEMORY && (op.mem.base == ZYDIS_REGISTER_RIP || op.mem.base == ZYDIS_REGISTER_EIP)) {
			facts.rip        = true;
			facts.dispOffset = insn.raw.disp.offset;
		}
		if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op.imm.is_relative) {
			ZyanU64 target = 0;
			ZydisCalcAbsoluteAddress(&insn, &op, address, &target);
			facts.target          = target;
			const bool short8     = op.size == 8 || insn.raw.imm[0].size == 8;
			switch (insn.mnemonic) {
			case ZYDIS_MNEMONIC_CALL: facts.branch = x64::Branch::CallRel32; break;
			case ZYDIS_MNEMONIC_JMP: facts.branch = short8 ? x64::Branch::JmpRel8 : x64::Branch::JmpRel32; break;
			case ZYDIS_MNEMONIC_LOOP:
			case ZYDIS_MNEMONIC_LOOPE:
			case ZYDIS_MNEMONIC_LOOPNE:
			case ZYDIS_MNEMONIC_JRCXZ:
			case ZYDIS_MNEMONIC_JECXZ:
			case ZYDIS_MNEMONIC_JCXZ: facts.branch = x64::Branch::LoopRel8; break;
			case ZYDIS_MNEMONIC_XBEGIN: facts.branch = x64::Branch::XBeginRel; break;
			default:
				facts.condition = JccCondition(insn.mnemonic);
				if (facts.condition >= 0) facts.branch = short8 ? x64::Branch::JccRel8 : x64::Branch::JccRel32;
				else facts.otherRelative = true;
				break;
			}
		}
	}
	return facts;
}

Facts FromOurs(const uint8_t* code, size_t size, uint64_t address, x64::Instruction& insn) {
	Facts facts;
	if (!x64::Decode(code, size, insn)) return facts;
	facts.valid      = true;
	facts.length     = insn.length;
	facts.rip        = insn.ripRelative;
	facts.dispOffset = insn.ripRelative ? insn.dispOffset : 0;
	facts.branch     = insn.branch;
	if (insn.branch == x64::Branch::JccRel8 || insn.branch == x64::Branch::JccRel32) facts.condition = insn.condition;
	if (insn.branch != x64::Branch::None) facts.target = address + insn.length + static_cast<int64_t>(insn.relative);
	return facts;
}

const char* EncodingName(ZydisInstructionEncoding encoding) {
	switch (encoding) {
	case ZYDIS_INSTRUCTION_ENCODING_LEGACY: return "legacy";
	case ZYDIS_INSTRUCTION_ENCODING_3DNOW: return "3dnow";
	case ZYDIS_INSTRUCTION_ENCODING_XOP: return "xop";
	case ZYDIS_INSTRUCTION_ENCODING_VEX: return "vex";
	case ZYDIS_INSTRUCTION_ENCODING_EVEX: return "evex";
	case ZYDIS_INSTRUCTION_ENCODING_MVEX: return "mvex";
	default: return "?";
	}
}

std::string LegacyPrefixes(const uint8_t* code, size_t size) {
	std::string text;
	for (size_t i = 0; i < size && i < 15; ++i) {
		const uint8_t b = code[i];
		if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65) {
			char buffer[4];
			std::snprintf(buffer, sizeof(buffer), "%02X", b);
			if (text.find(buffer) == std::string::npos) text += std::string(text.empty() ? "" : "+") + buffer;
		}
		else if ((b & 0xF0) == 0x40) {
			if (b & 8) text += text.empty() ? "W" : "+W";
		}
		else {
			break;
		}
	}
	return text.empty() ? "-" : text;
}

std::string RefKey(const char* field, const Reference& ref, const uint8_t* code, size_t size) {
	char buffer[160];
	std::snprintf(buffer, sizeof(buffer), "%s %s map=%d op=%02X pfx=%s (%s)", field, EncodingName(ref.insn.encoding), static_cast<int>(ref.insn.opcode_map),
	              ref.insn.opcode, LegacyPrefixes(code, size).c_str(), ZydisMnemonicGetString(ref.insn.mnemonic));
	return buffer;
}

std::string OurKey(const char* field, const x64::Instruction& insn, const uint8_t* code, size_t size) {
	char buffer[160];
	std::snprintf(buffer, sizeof(buffer), "%s %s map=%d op=%02X pfx=%s", field, insn.vex ? "vex/evex" : "legacy", static_cast<int>(insn.map), insn.opcode,
	              LegacyPrefixes(code, size).c_str());
	return buffer;
}

struct Bucket {
	uint64_t                 count = 0;
	std::vector<std::string> examples;
};

struct Stats {
	uint64_t                      inputs      = 0;
	uint64_t                      bothValid   = 0;
	uint64_t                      bothInvalid = 0;
	uint64_t                      ripChecked  = 0;
	uint64_t                      branchChecked = 0;
	std::map<std::string, Bucket> mismatches;
	std::map<std::string, Bucket> refused;     // documented: Zydis accepts, ours rejects on purpose
	std::map<std::string, Bucket> permissive;  // Zydis rejects (#UD), ours accepts

	static void Add(std::map<std::string, Bucket>& map, const std::string& key, const std::string& example) {
		Bucket& bucket = map[key];
		++bucket.count;
		if (bucket.examples.size() < 3) bucket.examples.push_back(example);
	}

	uint64_t Total(const std::map<std::string, Bucket>& map) const {
		uint64_t total = 0;
		for (const auto& [key, bucket] : map) total += bucket.count;
		return total;
	}

	void Print(const char* name) const {
		std::printf("[%s] inputs=%" PRIu64 " agree-valid=%" PRIu64 " agree-invalid=%" PRIu64 " rip-checked=%" PRIu64 " branch-checked=%" PRIu64
		            " mismatches=%" PRIu64 " documented-refusals=%" PRIu64 " permissive=%" PRIu64 "\n",
		            name, inputs, bothValid, bothInvalid, ripChecked, branchChecked, Total(mismatches), Total(refused), Total(permissive));
		const auto dump = [](const char* title, const std::map<std::string, Bucket>& map, size_t limit) {
			std::vector<std::pair<std::string, const Bucket*>> sorted;
			for (const auto& [key, bucket] : map) sorted.push_back({key, &bucket});
			std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second->count > b.second->count; });
			for (size_t i = 0; i < sorted.size() && i < limit; ++i) {
				std::printf("  %s %8" PRIu64 "  %s\n", title, sorted[i].second->count, sorted[i].first.c_str());
				for (const std::string& example : sorted[i].second->examples) std::printf("             e.g. %s\n", example.c_str());
			}
			if (sorted.size() > limit) std::printf("  %s ... %zu more classes\n", title, sorted.size() - limit);
		};
		dump("MISMATCH", mismatches, 200);
		dump("refused ", refused, 20);
		dump("permissv", permissive, 12);
	}
};

// Encodings the decoder rejects on purpose. The hook engine then refuses the
// function with MH_ERROR_UNSUPPORTED_FUNCTION.
bool DocumentedRefusal(const Reference& ref) {
	if (ref.insn.encoding == ZYDIS_INSTRUCTION_ENCODING_XOP || ref.insn.encoding == ZYDIS_INSTRUCTION_ENCODING_MVEX) return true;
	// Knights Corner mask branches; #UD on every other x86-64 processor.
	return ref.insn.mnemonic == ZYDIS_MNEMONIC_JKZD || ref.insn.mnemonic == ZYDIS_MNEMONIC_JKNZD;
}

// Compares both decoders on one instruction. Returns the reference result.
const Reference& Compare(const uint8_t* code, size_t size, uint64_t address, Stats& stats) {
	static thread_local Reference ref;
	DecodeReference(code, size, ref);
	x64::Instruction insn;
	const Facts      theirs = FromReference(ref, address);
	const Facts      ours   = FromOurs(code, size, address, insn);
	++stats.inputs;
	const auto example = [&](int length) {
		char suffix[96];
		std::snprintf(suffix, sizeof(suffix), "  (zydis len=%d, ours len=%d)", theirs.length, ours.length);
		return Hex(code, std::min<size_t>(size, static_cast<size_t>(std::max(length, 1)))) + suffix;
	};
	if (!theirs.valid && !ours.valid) {
		++stats.bothInvalid;
		return ref;
	}
	if (theirs.valid && !ours.valid) {
		if (DocumentedRefusal(ref)) Stats::Add(stats.refused, RefKey("refused", ref, code, size), example(theirs.length));
		else Stats::Add(stats.mismatches, RefKey("ours-rejects", ref, code, size), example(theirs.length));
		return ref;
	}
	if (!theirs.valid) {
		Stats::Add(stats.permissive, OurKey("zydis-rejects", insn, code, size), example(ours.length));
		return ref;
	}
	++stats.bothValid;
	if (theirs.length != ours.length) {
		Stats::Add(stats.mismatches, RefKey("length", ref, code, size), example(std::max(theirs.length, ours.length)));
		return ref;
	}
	if (theirs.rip || ours.rip) ++stats.ripChecked;
	if (theirs.rip != ours.rip || theirs.dispOffset != ours.dispOffset) {
		Stats::Add(stats.mismatches, RefKey("rip-relative", ref, code, size), example(theirs.length));
	}
	if (theirs.branch != x64::Branch::None || ours.branch != x64::Branch::None || theirs.otherRelative) ++stats.branchChecked;
	if (theirs.otherRelative || theirs.branch != ours.branch || theirs.condition != ours.condition || theirs.target != ours.target) {
		Stats::Add(stats.mismatches, RefKey("branch", ref, code, size), example(theirs.length));
	}
	return ref;
}

// ---------------------------------------------------------------------------
// Synthetic corpora.
// ---------------------------------------------------------------------------

void Fill(std::mt19937_64& rng, uint8_t* out, size_t size) {
	for (size_t i = 0; i < size; ++i) out[i] = static_cast<uint8_t>(rng());
}

int RunStructured() {
	Stats              stats;
	std::mt19937_64    rng(g_options.seed);
	uint8_t            buffer[32];
	const Bytes        prefixSets[] = {{}, {0x66}, {0xF2}, {0xF3}, {0x48}, {0x66, 0x48}, {0x67}, {0x41}, {0xF0}, {0x66, 0xF2}, {0x2E}, {0x48, 0x66}};
	const Bytes        escapes[]    = {{}, {0x0F}, {0x0F, 0x38}, {0x0F, 0x3A}, {0x0F, 0x0F}};
	for (const Bytes& prefixes : prefixSets) {
		for (const Bytes& escape : escapes) {
			for (int op = 0; op < 256; ++op) {
				for (int modrm = 0; modrm < 256; ++modrm) {
					size_t n = 0;
					for (uint8_t b : prefixes) buffer[n++] = b;
					for (uint8_t b : escape) buffer[n++] = b;
					// 3DNow! puts its opcode after the operands; fill the tail
					// with it so it follows any SIB and displacement.
					if (escape.size() == 2 && escape[1] == 0x0F) {
						buffer[n++] = static_cast<uint8_t>(modrm);
						std::memset(buffer + n, op, sizeof(buffer) - n);
					}
					else {
						buffer[n++] = static_cast<uint8_t>(op);
						buffer[n++] = static_cast<uint8_t>(modrm);
						Fill(rng, buffer + n, sizeof(buffer) - n);
					}
					Compare(buffer, sizeof(buffer), 0x7FF600001000ull, stats);
				}
			}
		}
	}
	// VEX and EVEX: opcode sweeps over the payload variants with ModRM covering
	// every reg value and every mod/rm length class.
	std::vector<uint8_t> modrms;
	for (int reg = 0; reg < 8; ++reg) {
		for (const uint8_t modRm : std::initializer_list<uint8_t>{0x00, 0x04, 0x05, 0x40, 0x44, 0x80, 0x84, 0xC0}) modrms.push_back(static_cast<uint8_t>(modRm | (reg << 3)));
	}
	std::vector<Bytes> escapesVex;
	for (const uint8_t b1 : std::initializer_list<uint8_t>{0xF8, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0x78, 0xC1}) escapesVex.push_back({0xC5, b1});
	for (const uint8_t map : std::initializer_list<uint8_t>{0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x07, 0x08}) {
		for (const uint8_t b2 : std::initializer_list<uint8_t>{0x78, 0x79, 0x7A, 0x7B, 0x7D, 0xF8, 0xF9, 0xFD}) escapesVex.push_back({0xC4, static_cast<uint8_t>(0xE0 | map), b2});
	}
	for (const uint8_t map : std::initializer_list<uint8_t>{0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07}) {
		for (const uint8_t p1 : std::initializer_list<uint8_t>{0x7C, 0x7D, 0xFD, 0x7E, 0x7F, 0x78}) {
			for (const uint8_t p2 : std::initializer_list<uint8_t>{0x08, 0x28, 0x48, 0x18}) escapesVex.push_back({0x62, static_cast<uint8_t>(0xF0 | map), p1, p2});
		}
	}
	for (const Bytes& prefixes : {Bytes{}, Bytes{0x66}, Bytes{0x67}}) {
		for (const Bytes& escape : escapesVex) {
			for (int op = 0; op < 256; ++op) {
				for (const uint8_t modrm : modrms) {
					size_t n = 0;
					for (uint8_t b : prefixes) buffer[n++] = b;
					for (uint8_t b : escape) buffer[n++] = b;
					buffer[n++] = static_cast<uint8_t>(op);
					buffer[n++] = modrm;
					Fill(rng, buffer + n, sizeof(buffer) - n);
					Compare(buffer, sizeof(buffer), 0x7FF600001000ull, stats);
				}
			}
		}
	}
	stats.Print("structured");
	return stats.mismatches.empty() ? 0 : 1;
}

int RunRandom() {
	Stats           stats;
	std::mt19937_64 rng(g_options.seed);
	uint8_t         buffer[16];
	for (uint64_t i = 0; i < g_options.count; ++i) {
		Fill(rng, buffer, sizeof(buffer));
		Compare(buffer, sizeof(buffer), 0x7FF600000000ull + (rng() & 0xFFFFFFF), stats);
	}
	std::printf("[random] seed=0x%" PRIX64 "\n", g_options.seed);
	stats.Print("random");
	return stats.mismatches.empty() ? 0 : 1;
}

// Seeds the mutation pool with the encodings the structured corpus found valid.
std::vector<Bytes> MutationPool() {
	std::set<Bytes> pool;
	std::mt19937_64 rng(g_options.seed ^ 0x5EED);
	Reference       ref;
	uint8_t         buffer[16];
	while (pool.size() < 200000) {
		Fill(rng, buffer, sizeof(buffer));
		if (DecodeReference(buffer, sizeof(buffer), ref)) pool.insert(Bytes(buffer, buffer + ref.insn.length));
	}
	return {pool.begin(), pool.end()};
}

int RunMutated() {
		const std::vector<Bytes> pool      = MutationPool();
	Stats                    stats;
	std::mt19937_64          rng(g_options.seed ^ 0xA5A5);
	const uint8_t            prefixes[] = {0x66, 0x67, 0xF0, 0xF2, 0xF3, 0x2E, 0x3E, 0x26, 0x64, 0x65, 0x36, 0x40, 0x41, 0x48, 0x4C, 0x4F};
	for (uint64_t i = 0; i < g_options.count; ++i) {
		Bytes bytes = pool[rng() % pool.size()];
		const int edits = 1 + static_cast<int>(rng() % 3);
		for (int e = 0; e < edits; ++e) {
			const size_t pos = rng() % bytes.size();
			switch (rng() % 6) {
			case 0: bytes.insert(bytes.begin(), prefixes[rng() % sizeof(prefixes)]); break;
			case 1: bytes[pos] = static_cast<uint8_t>(rng()); break;
			case 2: bytes[pos] ^= static_cast<uint8_t>(1u << (rng() % 8)); break;
			case 3: if (bytes.size() > 1) bytes.erase(bytes.begin() + static_cast<ptrdiff_t>(pos)); break;
			case 4: bytes.insert(bytes.begin() + static_cast<ptrdiff_t>(pos), static_cast<uint8_t>(rng())); break;
			default: {
				// Swap in a different ModRM-ish byte after the opcode area.
				if (bytes.size() > 1) bytes[1 + rng() % (bytes.size() - 1)] = static_cast<uint8_t>(rng());
				break;
			}
			}
		}
		const size_t used = bytes.size();
		bytes.resize(std::max<size_t>(used + 15, 32));
		Fill(rng, bytes.data() + used, bytes.size() - used);
		Compare(bytes.data(), bytes.size(), 0x7FF600000000ull + (rng() & 0xFFFFFFF), stats);
	}
	std::printf("[mutated] seed=0x%" PRIX64 " pool=%zu\n", g_options.seed, pool.size());
	stats.Print("mutated");
	return stats.mismatches.empty() ? 0 : 1;
}

// ---------------------------------------------------------------------------
// Trampoline equivalence.
// ---------------------------------------------------------------------------

struct GuestState {
	uint64_t gpr[16];
	uint64_t rflags;
	uint64_t pad;
	uint8_t  xmm[16][16];
};
static_assert(sizeof(GuestState) == 400);

}

extern "C" uint64_t GuestRun(const GuestState* in, GuestState* out, const void* entry);
extern "C" void     GuestCaptureReturn();
extern "C" void     GuestCaptureDetour();
extern "C" void     GuestFault();

namespace {

constexpr int RegRsp = 4;
volatile LONG g_guestActive = 0;
DWORD         g_guestException = 0;

LONG CALLBACK GuestExceptionHandler(EXCEPTION_POINTERS* info) {
	if (InterlockedCompareExchange(&g_guestActive, 0, 1) != 1) return EXCEPTION_CONTINUE_SEARCH;
	g_guestException         = info->ExceptionRecord->ExceptionCode;
	info->ContextRecord->Rip = reinterpret_cast<DWORD64>(&GuestFault);
	return EXCEPTION_CONTINUE_EXECUTION;
}

// Stack and scratch memory the guest may touch.
struct Arena {
	static constexpr size_t Size = 0x10000;
	uint8_t*                stack   = nullptr;
	uint8_t*                scratch = nullptr;
	Arena() {
		stack   = static_cast<uint8_t*>(VirtualAlloc(nullptr, Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		scratch = static_cast<uint8_t*>(VirtualAlloc(nullptr, Size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	}
	~Arena() {
		VirtualFree(stack, 0, MEM_RELEASE);
		VirtualFree(scratch, 0, MEM_RELEASE);
	}
	void Reset(uint64_t seed) {
		std::mt19937_64 rng(seed);
		Fill(rng, stack, Size);
		Fill(rng, scratch, Size);
	}
	GuestState Input(uint64_t seed) const {
		std::mt19937_64 rng(seed);
		GuestState      state{};
		for (int i = 0; i < 16; ++i) state.gpr[i] = reinterpret_cast<uint64_t>(scratch + Size / 2) + 0x40 * i;
		state.gpr[RegRsp] = reinterpret_cast<uint64_t>(stack + Size / 2) + 8;  // as just after a call
		state.rflags      = 0x202 | (rng() & 0x8D5);
		for (auto& reg : state.xmm) Fill(rng, reg, 16);
		return state;
	}
};

struct RunResult {
	uint64_t   landing = 0;
	DWORD      exception = 0;
	GuestState state{};
	Bytes      stack, scratch;
};

RunResult RunGuest(Arena& arena, const void* entry, uint64_t seed) {
	RunResult        result;
	arena.Reset(seed);
	const GuestState input = arena.Input(seed);
	g_guestException       = 0;
	InterlockedExchange(&g_guestActive, 1);
	result.landing = GuestRun(&input, &result.state, entry);
	InterlockedExchange(&g_guestActive, 0);
	result.exception = g_guestException;
	result.stack.assign(arena.stack, arena.stack + Arena::Size);
	result.scratch.assign(arena.scratch, arena.scratch + Arena::Size);
	return result;
}

std::string StateDifference(const RunResult& a, const RunResult& b) {
	std::string text;
	if (a.landing != b.landing) text += "landing ";
	if (a.landing == 0xFF || b.landing == 0xFF) return text;
	for (int i = 0; i < 16; ++i) {
		if (a.state.gpr[i] != b.state.gpr[i]) text += "gpr" + std::to_string(i) + " ";
	}
	constexpr uint64_t ArithmeticFlags = 0xCD5;  // CF PF AF ZF SF DF OF
	if ((a.state.rflags & ArithmeticFlags) != (b.state.rflags & ArithmeticFlags)) text += "rflags ";
	if (std::memcmp(a.state.xmm, b.state.xmm, sizeof(a.state.xmm)) != 0) text += "xmm ";
	if (a.stack != b.stack) text += "stack ";
	if (a.scratch != b.scratch) text += "scratch ";
	return text;
}

void WriteAbsJump(uint8_t* at, const void* destination) {
	at[0] = 0xFF;
	at[1] = 0x25;
	std::memset(at + 2, 0, 4);
	const auto value = reinterpret_cast<uint64_t>(destination);
	std::memcpy(at + 6, &value, 8);
}

// One relocated step, lifted back from either the original or the trampoline.
enum class Effect { Plain, Call, Jmp, Jcc, Terminal };

struct Lifted {
	Effect    effect = Effect::Plain;
	int       size   = 0;
	int       cc     = -1;
	uint64_t  target = 0;  // branch destination
	bool      internal = false;
	Reference ref;
};

bool IsUnconditionalExit(const Reference& ref) {
	const ZydisMnemonic m = ref.insn.mnemonic;
	return m == ZYDIS_MNEMONIC_RET || (m == ZYDIS_MNEMONIC_JMP && ref.ops[0].type != ZYDIS_OPERAND_TYPE_IMMEDIATE);
}

uint64_t ReadQword(uint64_t address) {
	uint64_t value = 0;
	std::memcpy(&value, reinterpret_cast<const void*>(address), 8);
	return value;
}

uint64_t RipOperandAddress(const Reference& ref, uint64_t address) {
	for (uint8_t i = 0; i < ref.insn.operand_count; ++i) {
		const ZydisDecodedOperand& op = ref.ops[i];
		if (op.type == ZYDIS_OPERAND_TYPE_MEMORY && op.mem.base == ZYDIS_REGISTER_RIP) {
			ZyanU64 absolute = 0;
			ZydisCalcAbsoluteAddress(&ref.insn, &op, address, &absolute);
			return absolute;
		}
	}
	return 0;
}

// Decodes the trampoline at `p` and folds the absolute forms the engine emits
// (call [rip+2]; jmp +8; dq / jmp [rip]; dq / jncc +14; jmp [rip]; dq) back
// into a call, jmp or jcc with its destination.
bool LiftTrampoline(const uint8_t* p, Lifted& out) {
	const auto at = reinterpret_cast<uint64_t>(p);
	if (!DecodeReference(p, 15, out.ref)) return false;
	const ZydisDecodedInstruction& insn = out.ref.insn;
	out.size   = insn.length;
	out.effect = Effect::Plain;
	if (insn.mnemonic == ZYDIS_MNEMONIC_CALL && std::memcmp(p, "\xFF\x15\x02\x00\x00\x00\xEB\x08", 8) == 0) {
		out.effect = Effect::Call;
		out.target = ReadQword(at + 8);
		out.size   = 16;
		return true;
	}
	if (insn.mnemonic == ZYDIS_MNEMONIC_JMP && std::memcmp(p, "\xFF\x25\x00\x00\x00\x00", 6) == 0) {
		out.effect = Effect::Jmp;
		out.target = ReadQword(at + 6);
		out.size   = 14;
		return true;
	}
	const int cc = JccCondition(insn.mnemonic);
	if (cc >= 0 && insn.length == 2 && p[1] == 0x0E && std::memcmp(p + 2, "\xFF\x25\x00\x00\x00\x00", 6) == 0) {
		out.effect = Effect::Jcc;
		out.cc     = cc ^ 1;
		out.target = ReadQword(at + 8);
		out.size   = 16;
		return true;
	}
	return true;
}

struct Verdict {
	bool        ok = true;
	std::string reason;
	int         consumed = 0;                // original bytes relocated
	bool        exits    = false;            // the span ends in ret/jmp, no jump back
	std::vector<std::pair<uint64_t, Reference>> original;  // relocated original instructions
};

// Walks the original instructions and the trampoline in step and checks each
// trampoline step does what the original instruction did at its own address.
Verdict CompareRelocation(const uint8_t* target, const uint8_t* tramp) {
	Verdict                 v;
	const auto              origin = reinterpret_cast<uint64_t>(target);
	const auto              base   = reinterpret_cast<uint64_t>(tramp);
	std::map<uint64_t, uint64_t> moved;  // original offset -> trampoline address
	std::vector<std::pair<uint64_t, uint64_t>> internal;  // trampoline branch target, original target
	uint64_t                jmpDest = 0;
	int                     origPos = 0;
	int                     tramPos = 0;
	const auto fail = [&](const std::string& why) {
		v.ok     = false;
		v.reason = why;
		return v;
	};
	for (int step = 0; step < 32; ++step) {
		Lifted t;
		if (!LiftTrampoline(tramp + tramPos, t)) return fail("trampoline does not decode at +" + std::to_string(tramPos));
		if (t.effect == Effect::Jmp && t.target == origin + origPos && origPos > 0) {
			v.consumed = origPos;
			break;
		}
		Reference o;
		const uint64_t oAddr = origin + origPos;
		if (!DecodeReference(target + origPos, 15, o)) return fail("original does not decode at +" + std::to_string(origPos));
		moved[origPos] = base + tramPos;
		v.original.push_back({oAddr, o});
		const Facts of = FromReference(o, oAddr);
		const bool  internalBranch = of.branch != x64::Branch::None && of.branch != x64::Branch::CallRel32 && of.target >= origin && of.target < origin + 5;
		if (of.branch == x64::Branch::LoopRel8 || of.branch == x64::Branch::XBeginRel || of.otherRelative) return fail("relocated a loop/xbegin");
		if (of.branch != x64::Branch::None && !internalBranch) {
			const Effect expected = of.branch == x64::Branch::CallRel32 ? Effect::Call
			                        : (of.branch == x64::Branch::JmpRel8 || of.branch == x64::Branch::JmpRel32) ? Effect::Jmp : Effect::Jcc;
			if (t.effect != expected) return fail("branch at +" + std::to_string(origPos) + " not converted");
			if (t.target != of.target) return fail("branch target differs at +" + std::to_string(origPos));
			if (expected == Effect::Jcc && t.cc != of.condition) return fail("jcc condition differs at +" + std::to_string(origPos));
		}
		else {
			if (t.effect != Effect::Plain || t.ref.insn.length != o.insn.length) return fail("instruction at +" + std::to_string(origPos) + " changed shape");
			const uint8_t* ob = target + origPos;
			const uint8_t* tb = tramp + tramPos;
			if (of.rip) {
				const int d = of.dispOffset;
				if (std::memcmp(ob, tb, d) != 0 || std::memcmp(ob + d + 4, tb + d + 4, o.insn.length - d - 4) != 0) return fail("rip-relative bytes differ at +" + std::to_string(origPos));
				if (RipOperandAddress(o, oAddr) != RipOperandAddress(t.ref, base + tramPos)) return fail("rip-relative address differs at +" + std::to_string(origPos));
			}
			else if (internalBranch) {
				if (std::memcmp(ob, tb, o.insn.length) != 0) return fail("internal branch bytes differ");
				internal.push_back({FromReference(t.ref, base + tramPos).target, of.target - origin});
				jmpDest = std::max(jmpDest, of.target);
			}
			else if (std::memcmp(ob, tb, o.insn.length) != 0) {
				return fail("bytes differ at +" + std::to_string(origPos));
			}
		}
		origPos += o.insn.length;
		tramPos += t.size;
		const bool exits = (IsUnconditionalExit(o) || (of.branch == x64::Branch::JmpRel8 || of.branch == x64::Branch::JmpRel32)) && !internalBranch;
		if (exits && oAddr >= jmpDest) {
			v.consumed = origPos;
			v.exits    = true;
			break;
		}
		if (step == 31) return fail("trampoline never jumps back");
	}
	for (const auto& [trampTarget, origOffset] : internal) {
		const auto found = moved.find(origOffset);
		if (found == moved.end() || found->second != trampTarget) return fail("internal branch lands elsewhere");
	}
	return v;
}

// Whether running the relocated span with arena-backed registers is safe and
// deterministic.
bool Runnable(const Verdict& v, uint64_t imageLo, uint64_t imageHi, std::string& why) {
	if (v.exits) {
		why = "ends in ret/jmp";
		return false;
	}
	for (const auto& [address, ref] : v.original) {
		const ZydisDecodedInstruction& insn = ref.insn;
		switch (insn.meta.category) {
		case ZYDIS_CATEGORY_CALL: case ZYDIS_CATEGORY_COND_BR: case ZYDIS_CATEGORY_UNCOND_BR: case ZYDIS_CATEGORY_RET:
		case ZYDIS_CATEGORY_SYSTEM: case ZYDIS_CATEGORY_INTERRUPT: case ZYDIS_CATEGORY_IO: case ZYDIS_CATEGORY_IOSTRINGOP:
		case ZYDIS_CATEGORY_SYSCALL: case ZYDIS_CATEGORY_X87_ALU: case ZYDIS_CATEGORY_FCMOV: case ZYDIS_CATEGORY_XSAVE:
		case ZYDIS_CATEGORY_RDRAND: case ZYDIS_CATEGORY_RDSEED: case ZYDIS_CATEGORY_RDWRFSGS: case ZYDIS_CATEGORY_SEGOP:
			why = std::string("category ") + ZydisCategoryGetString(insn.meta.category);
			return false;
		default: break;
		}
		switch (insn.mnemonic) {
		case ZYDIS_MNEMONIC_RDTSC: case ZYDIS_MNEMONIC_RDTSCP: case ZYDIS_MNEMONIC_CPUID: case ZYDIS_MNEMONIC_XGETBV: case ZYDIS_MNEMONIC_RDPID:
		case ZYDIS_MNEMONIC_LDMXCSR: case ZYDIS_MNEMONIC_VLDMXCSR: case ZYDIS_MNEMONIC_FLDCW: case ZYDIS_MNEMONIC_FNSTCW:
			why = std::string("mnemonic ") + ZydisMnemonicGetString(insn.mnemonic);
			return false;
		default: break;
		}
		if (insn.attributes & (ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE)) {
			if (insn.meta.category == ZYDIS_CATEGORY_STRINGOP) {
				why = "rep string op";
				return false;
			}
		}
		for (uint8_t i = 0; i < insn.operand_count; ++i) {
			const ZydisDecodedOperand& op = ref.ops[i];
			if (op.type != ZYDIS_OPERAND_TYPE_MEMORY || op.mem.type == ZYDIS_MEMOP_TYPE_AGEN) continue;
			if (op.mem.segment == ZYDIS_REGISTER_FS || op.mem.segment == ZYDIS_REGISTER_GS) { why = "fs/gs memory"; return false; }
			if (op.mem.index != ZYDIS_REGISTER_NONE) { why = "indexed memory"; return false; }
			const int64_t disp = op.mem.disp.value;
			if (op.mem.base == ZYDIS_REGISTER_RIP) {
				if (op.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) { why = "writes image data"; return false; }
				const uint64_t at = RipOperandAddress(ref, address);
				if (at < imageLo || at + 64 > imageHi) { why = "reads outside the image"; return false; }
				continue;
			}
			if (op.mem.base == ZYDIS_REGISTER_NONE) { why = "absolute memory"; return false; }
			const int64_t limit = op.mem.base == ZYDIS_REGISTER_RSP || op.mem.base == ZYDIS_REGISTER_ESP ? 0x6000 : 0x3000;
			if (disp > limit || disp < -limit) { why = "displacement leaves the arena"; return false; }
		}
	}
	return true;
}

struct TrampolineStats {
	uint64_t                   functions  = 0;
	uint64_t                   hooked     = 0;
	uint64_t                   verified   = 0;
	uint64_t                   executed   = 0;
	uint64_t                   faultedBoth = 0;
	uint64_t                   detourRuns = 0;
	std::map<std::string, uint64_t> unsupported;
	std::map<std::string, std::string> unsupportedExample;
	std::map<std::string, uint64_t> notRunnable;
	std::vector<std::string>   failures;

	void Fail(const std::string& text) {
		if (failures.size() < 50) failures.push_back(text);
		else if (failures.size() == 50) failures.push_back("...");
	}
};

// Why our engine refused `target`, judged from our decoder.
std::string UnsupportedReason(const uint8_t* target) {
	size_t pos = 0;
	while (pos < 5) {
		x64::Instruction insn;
		if (!x64::Decode(target + pos, 15, insn)) {
			Reference ref;
			return DecodeReference(target + pos, 15, ref) ? std::string("decoder refuses ") + EncodingName(ref.insn.encoding) : "invalid encoding";
		}
		if (insn.branch == x64::Branch::LoopRel8) return "loop/jrcxz";
		if (insn.branch == x64::Branch::XBeginRel) return "xbegin";
		if (insn.branch != x64::Branch::None && insn.operand16 && !insn.rexW) return "0x66-prefixed branch";
		if (insn.ripRelative && insn.address32) return "eip-relative";
		if (insn.ripRelative) {
			int32_t disp = 0;
			std::memcpy(&disp, target + pos + insn.dispOffset, 4);
			if (disp > 0x3FFF0000 || disp < -0x3FFF0000) return "rip-relative operand out of trampoline reach";
		}
		const bool exits = (insn.map == x64::OpcodeMap::Primary && !insn.vex && (insn.opcode == 0xC3 || insn.opcode == 0xC2 || (insn.opcode == 0xFF && insn.ModRMReg() == 4)))
		                   || insn.branch == x64::Branch::JmpRel8 || insn.branch == x64::Branch::JmpRel32;
		pos += insn.length;
		if (exits && pos < 5) return "function shorter than the 5-byte jump, no padding after it or above it";
	}
	return "other (span too long or internal branch)";
}

void* AllocateFar(const void* anchor, int64_t minDistance) {
	SYSTEM_INFO info{};
	GetSystemInfo(&info);
	const auto origin = reinterpret_cast<uint64_t>(anchor);
	for (uint64_t step = 0; step < 4096; ++step) {
		const uint64_t candidate = (origin + minDistance + step * 0x1000000) & ~static_cast<uint64_t>(info.dwAllocationGranularity - 1);
		if (void* p = VirtualAlloc(reinterpret_cast<void*>(candidate), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) return p;
	}
	return nullptr;
}

// Hooks every entry of `entries`, verifies the relocation, executes both
// versions when safe, and runs a sample through the enabled hook.
void CheckPrologues(uint8_t* imageLo, size_t imageSize, const std::vector<uint8_t*>& entries, TrampolineStats& stats, size_t detourSample) {
	Arena  arena;
	uint8_t* detour = static_cast<uint8_t*>(AllocateFar(imageLo + imageSize, 0x90000000ll));
	if (detour == nullptr) {
		stats.Fail("could not allocate a detour page beyond 2 GiB");
		return;
	}
	WriteAbsJump(detour, reinterpret_cast<const void*>(&GuestCaptureDetour));
	FlushInstructionCache(GetCurrentProcess(), detour, 16);
	const auto lo = reinterpret_cast<uint64_t>(imageLo);
	const auto hi = lo + imageSize;
	size_t      detourStride = std::max<size_t>(1, entries.size() / std::max<size_t>(1, detourSample));

	for (size_t index = 0; index < entries.size(); ++index) {
		uint8_t* const target = entries[index];
		++stats.functions;
		char label[64];
		std::snprintf(label, sizeof(label), "+0x%llX", static_cast<unsigned long long>(target - imageLo));
		void*          original = nullptr;
		hooks::LinkId  link     = 0;
		const hooks::Status status = hooks::Create(target, detour, &original, &link);
		if (status == hooks::Status::UnsupportedFunction) {
			const std::string reason = UnsupportedReason(target);
			if (stats.unsupported[reason]++ == 0) stats.unsupportedExample[reason] = Hex(target - 2, 18);
			continue;
		}
		if (status != hooks::Status::Ok) {
			stats.Fail(std::string(label) + ": Create returned " + hooks::StatusToString(status));
			continue;
		}
		++stats.hooked;
		const auto* tramp = static_cast<const uint8_t*>(original);
		const Verdict v   = CompareRelocation(target, tramp);
		if (!v.ok) {
			stats.Fail(std::string(label) + ": " + v.reason + "  bytes " + Hex(target, 16));
		}
		else {
			++stats.verified;
			std::string why;
			if (Runnable(v, lo, hi, why)) {
				// Stop the original at the first byte the trampoline jumps back to.
				uint8_t* const resume = target + v.consumed;
				uint8_t        saved[14];
				std::memcpy(saved, resume, sizeof(saved));
				WriteAbsJump(resume, reinterpret_cast<const void*>(&GuestCaptureReturn));
				FlushInstructionCache(GetCurrentProcess(), resume, sizeof(saved));
				const uint64_t seed = g_options.seed + index;
				const RunResult a   = RunGuest(arena, target, seed);
				const RunResult b   = RunGuest(arena, tramp, seed);
				std::memcpy(resume, saved, sizeof(saved));
				FlushInstructionCache(GetCurrentProcess(), resume, sizeof(saved));
				const std::string diff = StateDifference(a, b);
				if (!diff.empty()) stats.Fail(std::string(label) + ": executed state differs: " + diff + " bytes " + Hex(target, 16));
				else if (a.landing == 0xFF) ++stats.faultedBoth;
				else if (a.landing != 1) stats.Fail(std::string(label) + ": did not reach the resume point");
				else ++stats.executed;
			}
			else {
				++stats.notRunnable[why];
			}
		}
		if (detourSample != 0 && index % detourStride == 0) {
			uint8_t before[16];
			std::memcpy(before, target - 8, sizeof(before));
			if (hooks::Enable(target) != hooks::Status::Ok) {
				stats.Fail(std::string(label) + ": Enable failed");
			}
			else {
				const uint64_t   seed  = g_options.seed ^ index;
				const RunResult  run   = RunGuest(arena, target, seed);
				const GuestState input = arena.Input(seed);
				bool             same  = run.landing == 2;
				for (int i = 0; i < 16 && same; ++i) same = run.state.gpr[i] == input.gpr[i];
				same = same && (run.state.rflags & 0xCD5) == (input.rflags & 0xCD5);
				if (!same) stats.Fail(std::string(label) + ": hooked entry did not reach the far detour with the entry state");
				else ++stats.detourRuns;
				if (hooks::Disable(target) != hooks::Status::Ok || std::memcmp(before, target - 8, sizeof(before)) != 0) {
					stats.Fail(std::string(label) + ": Disable did not restore the original bytes");
				}
			}
		}
		if (hooks::Remove(target, link) != hooks::Status::Ok) stats.Fail(std::string(label) + ": Remove failed");
	}
	VirtualFree(detour, 0, MEM_RELEASE);
}

int Report(const char* name, const TrampolineStats& stats) {
	std::printf("[%s] functions=%" PRIu64 " hooked=%" PRIu64 " relocation-verified=%" PRIu64 " executed-equal=%" PRIu64 " faulted-in-both=%" PRIu64
	            " far-detour-runs=%" PRIu64 " failures=%zu\n",
	            name, stats.functions, stats.hooked, stats.verified, stats.executed, stats.faultedBoth, stats.detourRuns, stats.failures.size());
	for (const auto& [reason, count] : stats.unsupported) {
		std::printf("  refused  %6" PRIu64 "  %s\n", count, reason.c_str());
		std::printf("           e.g. (from 2 bytes above the entry) %s\n", stats.unsupportedExample.at(reason).c_str());
	}
	for (const auto& [reason, count] : stats.notRunnable) std::printf("  compared-only %6" PRIu64 "  %s\n", count, reason.c_str());
	for (const std::string& failure : stats.failures) std::printf("  FAIL %s\n", failure.c_str());
	return stats.failures.empty() ? 0 : 1;
}

struct ExceptionHandlerScope {
	PVOID handle = AddVectoredExceptionHandler(1, &GuestExceptionHandler);
	~ExceptionHandlerScope() { RemoveVectoredExceptionHandler(handle); }
};

// Hand-written prologues covering each relocation path.
int RunTrampolineSynthetic() {
	ExceptionHandlerScope handler;
	constexpr size_t Size = 0x4000;
	auto* region = static_cast<uint8_t*>(VirtualAlloc(nullptr, Size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (region == nullptr) return 1;
	std::memset(region, 0xCC, Size);
	uint8_t* const data = region + 0x3000;  // rip-relative operands point here
	for (int i = 0; i < 0x1000; ++i) data[i] = static_cast<uint8_t>(i * 7 + 3);
	const std::vector<Bytes> prologues = {
	    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20},  // mov [rsp+8],rbx; push rdi; sub rsp,20h
	    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20},                          // push rbx; sub rsp,20h
	    {0x48, 0x8B, 0x05, 0xD0, 0xD0, 0xD0, 0xD0},                    // mov rax,[rip+data]
	    {0x48, 0x8D, 0x0D, 0xD0, 0xD0, 0xD0, 0xD0},                    // lea rcx,[rip+data]
	    {0x48, 0x83, 0x3D, 0xD0, 0xD0, 0xD0, 0xD0, 0x00},              // cmp qword [rip+data],0 (imm after disp)
	    {0x81, 0x3D, 0xD0, 0xD0, 0xD0, 0xD0, 0x44, 0x33, 0x22, 0x11},  // cmp dword [rip+data],11223344h
	    {0x66, 0x0F, 0x6F, 0x05, 0xD0, 0xD0, 0xD0, 0xD0},              // movdqa xmm0,[rip+data]
	    {0xC5, 0xFA, 0x10, 0x0D, 0xD0, 0xD0, 0xD0, 0xD0},              // vmovss xmm1,[rip+data]
	    {0x0F, 0xB6, 0x05, 0xD0, 0xD0, 0xD0, 0xD0, 0x90},              // movzx eax,byte [rip+data]
	    {0x85, 0xC9, 0x74, 0x40, 0x90, 0x90},                          // test ecx,ecx; je out
	    {0x85, 0xC9, 0x0F, 0x85, 0x00, 0x01, 0x00, 0x00},              // test ecx,ecx; jne rel32 out
	    {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x00, 0x02, 0x00, 0x00},        // sub rsp,28h; call rel32
	    {0xEB, 0x03, 0xCC, 0xCC, 0xCC, 0x48, 0x8B, 0xC1, 0xC3},        // jmp +3 (internal); mov rax,rcx; ret
	    {0xE9, 0x00, 0x01, 0x00, 0x00},                                // jmp rel32 out
	    {0xC5, 0xF8, 0x77, 0x48, 0x89, 0xC8},                          // vzeroupper; mov rax,rcx
	    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x55},              // mov rax,rsp; mov [rax+8],rbx; push rbp
	};
	std::vector<uint8_t*> entries;
	for (size_t i = 0; i < prologues.size(); ++i) {
		uint8_t* at = region + 0x100 + 0x80 * i;
		std::memcpy(at, prologues[i].data(), prologues[i].size());
		// Point rip-relative placeholders at the data area.
		x64::Instruction insn;
		for (size_t pos = 0; pos < prologues[i].size() && x64::Decode(at + pos, 15, insn); pos += insn.length) {
			if (!insn.ripRelative) continue;
			const auto disp = static_cast<int32_t>(data + 0x40 * i - (at + pos + insn.length));
			std::memcpy(at + pos + insn.dispOffset, &disp, 4);
		}
		entries.push_back(at);
	}
	TrampolineStats stats;
	CheckPrologues(region, Size, entries, stats, entries.size());
	// Every synthetic prologue but the two VEX ones is supported (MinHook's
	// HDE64 has no VEX support, so the reference core refuses those too), and
	// the straight-line ones run.
	if (stats.hooked != entries.size() - 2) stats.Fail("a synthetic prologue was refused, or a VEX one accepted");
	if (stats.executed < 9) stats.Fail("fewer synthetic prologues executed than expected");

	// A rip-relative operand whose target is out of rel32 reach from any slot
	// near the function must make Create fail rather than truncate.
	if (uint8_t* farData = static_cast<uint8_t*>(AllocateFar(region, 0x7FFF0000ll - 0x10000))) {
		uint8_t* fn = region + 0x100 + 0x80 * prologues.size();
		const int64_t distance = farData - (fn + 7);
		if (distance > 0x40000000ll && distance <= INT32_MAX) {
			const uint8_t load[] = {0x48, 0x8B, 0x05, 0, 0, 0, 0, 0xC3};
			std::memcpy(fn, load, sizeof(load));
			const auto disp = static_cast<int32_t>(distance);
			std::memcpy(fn + 3, &disp, 4);
			void*         original = nullptr;
			hooks::LinkId link     = 0;
			const hooks::Status status = hooks::Create(fn, entries[0], &original, &link);
			// The slot lands within 1 GiB of fn; Create succeeds only if the
			// slot is still in reach of the data, and then the relocation must
			// resolve to the same address.
			if (status == hooks::Status::Ok) {
				const Verdict v = CompareRelocation(fn, static_cast<const uint8_t*>(original));
				if (!v.ok) stats.Fail("far rip-relative relocation: " + v.reason);
				hooks::Remove(fn, link);
			}
			else if (status != hooks::Status::UnsupportedFunction) {
				stats.Fail(std::string("far rip-relative: unexpected ") + hooks::StatusToString(status));
			}
			std::printf("[trampoline_synthetic] rip-relative operand %.2f GiB away: %s\n", static_cast<double>(distance) / (1ll << 30), hooks::StatusToString(status));
		}
		VirtualFree(farData, 0, MEM_RELEASE);
	}
	hooks::RemoveAll();
	VirtualFree(region, 0, MEM_RELEASE);
	return Report("trampoline_synthetic", stats);
}

struct NamedTest {
	const char* name;
	int (*run)();
};

const NamedTest g_tests[] = {
    {"structured", &RunStructured},
    {"random", &RunRandom},
    {"mutated", &RunMutated},
    {"trampoline_synthetic", &RunTrampolineSynthetic},
};

}

int main(int argc, char** argv) {
	std::vector<std::string> selected;
	for (int i = 1; i < argc; ++i) {
		const std::string arg = argv[i];
		if (arg == "--seed" && i + 1 < argc) g_options.seed = std::strtoull(argv[++i], nullptr, 0);
		else if (arg == "--count" && i + 1 < argc) g_options.count = std::strtoull(argv[++i], nullptr, 0);
		else selected.push_back(arg);
	}
	int  result = 0;
	bool ran    = false;
	bool allSkipped = true;
	for (const NamedTest& t : g_tests) {
		if (!selected.empty() && std::find(selected.begin(), selected.end(), t.name) == selected.end()) continue;
		ran = true;
		const int r = t.run();
		std::printf("%s: %s\n", t.name, r == 0 ? "ok" : r == ExitSkip ? "skipped" : "FAILED");
		std::fflush(stdout);
		if (r != ExitSkip) allSkipped = false;
		if (r != 0 && r != ExitSkip) result = 1;
	}
	if (!ran) {
		std::fprintf(stderr, "no test matched\n");
		return 2;
	}
	return result == 0 && allSkipped ? ExitSkip : result;
}
