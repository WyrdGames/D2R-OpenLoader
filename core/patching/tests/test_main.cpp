#include "test_support.h"

#include "hook_engine.h"
#include "memory.h"
#include "x64_decode.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

using namespace test;
namespace dp = openloader::patching;
using D2RL::Diagnostics::ModificationKind;
using D2RL::Diagnostics::ModificationState;
using D2RL::Diagnostics::CallThroughState;
using MResult = D2RL::Mutations::Result;
using MReason = D2RL::Mutations::FailureReason;

namespace {

using IntFn = int(__cdecl*)(int);

// Synthetic functions placed in the fake image (RVA, bytes).
constexpr uint64_t FnAbove     = 0x1010;  // lea eax,[rcx+1]; ret (CC padding above)
constexpr uint64_t FnPrologue  = 0x1100;  // mov [rsp+8],rbx; lea eax,[rcx+2]; ret
constexpr uint64_t FnRip       = 0x1200;  // mov eax,[rip+x]; add eax,ecx; ret
constexpr uint64_t RipConstant = 0x1280;
constexpr uint64_t FnJcc       = 0x1300;  // test ecx,ecx; je +4; lea eax,[rcx+1]; ret; mov eax,100; ret
constexpr uint64_t FnCall      = 0x1400;  // sub rsp,28h; call helper; add rsp,28h; ret
constexpr uint64_t FnHelper    = 0x1480;  // lea eax,[rcx+10]; ret
constexpr uint64_t FnShortJmp  = 0x1500;  // jmp +3; int3 x3; lea eax,[rcx+5]; ret
constexpr uint64_t FnLoop      = 0x1600;  // loop $; nop x3; ret
constexpr uint64_t FnVex       = 0x1700;  // vzeroupper; lea eax,[rcx+7]; ret
constexpr uint64_t DataArea    = 0x2000;  // plain bytes for byte patches

const Bytes PrologueBytes = {0x48, 0x89, 0x5C, 0x24, 0x08};

void PlaceFunctions(FakeImage& image) {
	image.Poke(FnAbove, {0x8D, 0x41, 0x01, 0xC3, 0x55});
	image.Poke(FnPrologue, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x8D, 0x41, 0x02, 0xC3});
	image.Poke(FnRip, {0x8B, 0x05, 0x7A, 0x00, 0x00, 0x00, 0x01, 0xC8, 0xC3});
	image.Poke(RipConstant, {40, 0, 0, 0});
	image.Poke(FnJcc, {0x85, 0xC9, 0x74, 0x04, 0x8D, 0x41, 0x01, 0xC3, 0xB8, 0x64, 0x00, 0x00, 0x00, 0xC3});
	image.Poke(FnCall, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x77, 0x00, 0x00, 0x00, 0x48, 0x83, 0xC4, 0x28, 0xC3});
	image.Poke(FnHelper, {0x8D, 0x41, 0x0A, 0xC3});
	image.Poke(FnShortJmp, {0xEB, 0x03, 0xCC, 0xCC, 0xCC, 0x8D, 0x41, 0x05, 0xC3});
	image.Poke(FnLoop, {0xE2, 0xFE, 0x90, 0x90, 0x90, 0xC3});
	image.Poke(FnVex, {0xC5, 0xF8, 0x77, 0x8D, 0x41, 0x07, 0xC3});
	Bytes data(0x100);
	for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>(0x10 + i);
	image.Poke(DataArea, data);
}

int Call(const FakeImage& image, uint64_t rva, int x) {
	return image.Function<IntFn>(rva)(x);
}

// Detours with call-through pointers.
std::atomic<IntFn> g_origA{nullptr};
std::atomic<IntFn> g_origB{nullptr};
std::atomic<IntFn> g_origC{nullptr};
int __cdecl DetourAdd100(int x) { return g_origA.load()(x) + 100; }
int __cdecl DetourTimes2(int x) { return g_origB.load()(x) * 2; }
int __cdecl DetourPlus1(int x) { return g_origC.load()(x) + 1; }
int __cdecl DetourConstant(int) { return -1; }

// VirtualProtect replacement that fails on selected call numbers.
std::atomic<int> g_protectCalls{0};
int              g_failFrom = 0;
int              g_failTo   = 0;
int __stdcall FlakyProtect(void* address, size_t size, unsigned long protect, unsigned long* old) {
	const int call = ++g_protectCalls;
	if (call >= g_failFrom && call <= g_failTo) return 0;
	DWORD previous = 0;
	const BOOL ok  = VirtualProtect(address, size, protect, &previous);
	*old           = previous;
	return ok;
}
void FailProtectCalls(int from, int to) {
	g_protectCalls = 0;
	g_failFrom     = from;
	g_failTo       = to;
	dp::memory::SetProtectOverrideForTesting(&FlakyProtect);
}

DWORD ProtectionOf(const void* address) {
	MEMORY_BASIC_INFORMATION info{};
	VirtualQuery(address, &info, sizeof(info));
	return info.Protect;
}

// ---------------------------------------------------------------------------

void TestDecoder() {
	struct Vector {
		Bytes   code;
		uint8_t length;
		bool    rip;
	};
	const Vector vectors[] = {
	    {{0x48, 0x89, 0x5C, 0x24, 0x08}, 5, false},
	    {{0x8B, 0x05, 0, 0, 0, 0}, 6, true},
	    {{0xE8, 0, 0, 0, 0}, 5, false},
	    {{0xC5, 0xF8, 0x77}, 3, false},
	    {{0xC4, 0xE2, 0x79, 0x18, 0x05, 0, 0, 0, 0}, 9, true},
	    {{0x0F, 0x1F, 0x44, 0x00, 0x00}, 5, false},
	    {{0x66, 0x0F, 0x1F, 0x84, 0x00, 0, 0, 0, 0}, 9, false},
	    {{0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8}, 10, false},
	    {{0xF6, 0xC1, 0x01}, 3, false},
	    {{0xF7, 0xC1, 1, 2, 3, 4}, 6, false},
	    {{0xF7, 0xD1}, 2, false},
	    {{0xC2, 0x08, 0x00}, 3, false},
	    {{0x0F, 0x84, 0, 0, 0, 0}, 6, false},
	    {{0x62, 0xF1, 0x7C, 0x48, 0x10, 0x05, 0, 0, 0, 0}, 10, true},
	    {{0xA1, 1, 2, 3, 4, 5, 6, 7, 8}, 9, false},
	    {{0x67, 0xA1, 1, 2, 3, 4}, 6, false},
	    {{0x66, 0x0F, 0x3A, 0x0F, 0xC1, 0x08}, 6, false},
	    {{0x48, 0x8D, 0x0D, 0, 0, 0, 0}, 7, true},
	    {{0xF3, 0x48, 0x0F, 0xB8, 0xC1}, 5, false},
	    {{0x66, 0x41, 0xC7, 0x40, 0x10, 0x34, 0x12}, 7, false},
	    {{0xC8, 0x10, 0x00, 0x01}, 4, false},
	    {{0xFF, 0x25, 0, 0, 0, 0}, 6, true},
	    {{0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00}, 7, false},
	};
	for (const Vector& vector : vectors) {
		dp::x64::Instruction insn;
		CHECK(dp::x64::Decode(vector.code.data(), vector.code.size(), insn));
		CHECK_EQ(insn.length, vector.length);
		CHECK_EQ(insn.ripRelative, vector.rip);
	}
	dp::x64::Instruction insn;
	const uint8_t invalid[] = {0x06};
	CHECK(!dp::x64::Decode(invalid, sizeof(invalid), insn));
	const uint8_t truncated[] = {0xE8, 0x00, 0x00};
	CHECK(!dp::x64::Decode(truncated, sizeof(truncated), insn));
	const uint8_t moveImm[] = {0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8};
	CHECK(dp::x64::Decode(moveImm, sizeof(moveImm), insn));
	CHECK_EQ(insn.immOffset, 2);
	CHECK_EQ(insn.immSize, 8);
}

// Each case is a disagreement with Zydis that the differential test found.
void TestDecoderRegressions() {
	struct Vector {
		Bytes   code;
		uint8_t length;
	};
	const Vector lengths[] = {
	    // REX.W overrides 0x66: the immediate stays 32-bit.
	    {{0x66, 0x48, 0x05, 1, 2, 3, 4}, 7},                    // add rax, imm32
	    {{0x66, 0x48, 0x81, 0xC1, 1, 2, 3, 4}, 8},              // add rcx, imm32
	    {{0x66, 0x48, 0x69, 0xC1, 1, 2, 3, 4}, 8},              // imul rax, rcx, imm32
	    {{0x66, 0x48, 0x68, 1, 2, 3, 4}, 7},                    // push imm32
	    {{0x66, 0x48, 0xA9, 1, 2, 3, 4}, 7},                    // test rax, imm32
	    {{0x66, 0x48, 0xC7, 0x00, 1, 2, 3, 4}, 8},              // mov qword [rax], imm32
	    {{0x66, 0x48, 0xF7, 0x00, 1, 2, 3, 4}, 8},              // test qword [rax], imm32
	    {{0x66, 0x48, 0xC7, 0xF8, 1, 2, 3, 4}, 8},              // xbegin rel32
	    {{0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00}, 6},              // 0x66 alone still narrows: nop word [rax+rax]
	    {{0x66, 0x05, 1, 2}, 4},                                // add ax, imm16
	    // MOV CR/DR ignore ModRM.mod: no SIB byte or displacement.
	    {{0x0F, 0x20, 0x05, 0xAA, 0xBB, 0xCC, 0xDD}, 3},        // mov rbp, cr0
	    {{0x0F, 0x22, 0x04, 0x24}, 3},                          // mov cr0, rsp
	    {{0x0F, 0x21, 0x45, 0x10}, 3},                          // mov rbp, dr0
	    {{0x0F, 0x23, 0xC0}, 3},                                // mov dr0, rax
	    // SSE4a EXTRQ / INSERTQ carry two imm8; plain 0F 78 is VMREAD.
	    {{0x66, 0x0F, 0x78, 0xC0, 0x04, 0x08}, 6},              // extrq xmm0, 4, 8
	    {{0xF2, 0x0F, 0x78, 0xC1, 0x04, 0x08}, 6},              // insertq xmm0, xmm1, 4, 8
	    {{0x66, 0xF2, 0x0F, 0x78, 0xC1, 0x04, 0x08}, 7},        // F2 selects insertq over 66
	    {{0x0F, 0x78, 0xC1}, 3},                                // vmread rcx, rax
	};
	for (const Vector& vector : lengths) {
		dp::x64::Instruction insn;
		CHECK(dp::x64::Decode(vector.code.data(), vector.code.size(), insn));
		CHECK_EQ(insn.length, vector.length);
		CHECK(!insn.ripRelative);
	}
	// Knights Corner jkzd/jknzd (VEX 0F 84/85) are rejected, not mis-sized.
	dp::x64::Instruction insn;
	const uint8_t        knc[] = {0xC5, 0xF8, 0x84, 0x00, 0x11, 0x22, 0x33};
	CHECK(!dp::x64::Decode(knc, sizeof(knc), insn));

	// Branch classification feeds the trampoline builder.
	struct BranchVector {
		Bytes              code;
		dp::x64::Branch    branch;
		int32_t            relative;
	};
	const BranchVector branches[] = {
	    {{0xE8, 0x10, 0x00, 0x00, 0x00}, dp::x64::Branch::CallRel32, 0x10},
	    {{0xEB, 0xFE}, dp::x64::Branch::JmpRel8, -2},
	    {{0xE9, 0xFB, 0xFF, 0xFF, 0xFF}, dp::x64::Branch::JmpRel32, -5},
	    {{0x7C, 0x05}, dp::x64::Branch::JccRel8, 5},
	    {{0x0F, 0x8E, 0x00, 0x01, 0x00, 0x00}, dp::x64::Branch::JccRel32, 0x100},
	    {{0xE3, 0x02}, dp::x64::Branch::LoopRel8, 2},
	    {{0xC7, 0xF8, 0x20, 0x00, 0x00, 0x00}, dp::x64::Branch::XBeginRel, 0x20},
	    {{0x66, 0xC7, 0xF8, 0x20, 0x00}, dp::x64::Branch::XBeginRel, 0x20},
	    {{0xC7, 0xC0, 0x20, 0x00, 0x00, 0x00}, dp::x64::Branch::None, 0},
	};
	for (const BranchVector& vector : branches) {
		CHECK(dp::x64::Decode(vector.code.data(), vector.code.size(), insn));
		CHECK_EQ(insn.length, vector.code.size());
		CHECK(insn.branch == vector.branch);
		CHECK_EQ(insn.relative, vector.relative);
	}
	const uint8_t jle[] = {0x0F, 0x8E, 0, 0, 0, 0};
	CHECK(dp::x64::Decode(jle, sizeof(jle), insn));
	CHECK_EQ(insn.condition, 0xE);
}

// Prologues the trampoline builder must refuse rather than relocate.
void TestTrampolineRefusals() {
	FakeImage image;
	const Bytes cases[] = {
	    {0xC7, 0xF8, 0x10, 0x00, 0x00, 0x00, 0xC3},       // xbegin: abort target cannot be redirected
	    {0x67, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00, 0xC3}, // mov eax,[eip+x]: wraps at 4 GiB
	    {0x66, 0xE9, 0x10, 0x00, 0x00, 0x00, 0xC3},       // 0x66 jmp: rel16 on AMD, rel32 on Intel
	    {0x66, 0x74, 0x10, 0x90, 0x90, 0x90, 0xC3},       // 0x66 je
	};
	uint64_t rva = 0x1800;
	for (const Bytes& code : cases) {
		image.Poke(rva, code);
		CHECK(dp::hooks::Create(image.At(rva), reinterpret_cast<void*>(&DetourConstant), nullptr, nullptr) == dp::hooks::Status::UnsupportedFunction);
		rva += 0x40;
	}
	// REX.W restores 64-bit operand size on both vendors, so this one is relocated.
	image.Poke(rva, {0x66, 0x48, 0xE9, 0x10, 0x00, 0x00, 0x00, 0xC3});
	dp::hooks::LinkId link = 0;
	CHECK(dp::hooks::Create(image.At(rva), reinterpret_cast<void*>(&DetourConstant), nullptr, &link) == dp::hooks::Status::Ok);
	dp::hooks::RemoveAll();
}

void TestWriteProtectedBytes() {
	auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x3000, MEM_RESERVE, PAGE_NOACCESS));
	VirtualAlloc(pages, 0x2000, MEM_COMMIT, PAGE_READWRITE);
	std::memset(pages, 0xAB, 0x2000);
	DWORD previous = 0;
	VirtualProtect(pages, 0x1000, PAGE_EXECUTE_READ, &previous);

	// Span across an RX page and an RW page: both protections come back.
	const Bytes bytes = {1, 2, 3, 4, 5, 6, 7, 8};
	CHECK(dp::memory::WriteProtectedBytes(pages + 0x1000 - 4, bytes.data(), bytes.size()));
	CHECK(std::memcmp(pages + 0x1000 - 4, bytes.data(), bytes.size()) == 0);
	CHECK_EQ(ProtectionOf(pages), PAGE_EXECUTE_READ);
	CHECK_EQ(ProtectionOf(pages + 0x1000), PAGE_READWRITE);

	// A span reaching into reserved memory fails before anything is written.
	const Bytes ones(8, 0x11);
	CHECK(!dp::memory::WriteProtectedBytes(pages + 0x2000 - 4, ones.data(), ones.size()));
	CHECK_EQ(pages[0x2000 - 4], 0xAB);
	CHECK_EQ(ProtectionOf(pages + 0x1000), PAGE_READWRITE);

	// Protection change refused: nothing written.
	FailProtectCalls(1, 1);
	CHECK(!dp::memory::WriteProtectedBytes(pages + 0x10, ones.data(), ones.size()));
	CHECK_EQ(pages[0x10], 0xAB);
	// Restore refused after the copy: reported as failure, bytes written.
	FailProtectCalls(2, 2);
	CHECK(!dp::memory::WriteProtectedBytes(pages + 0x10, ones.data(), ones.size()));
	CHECK_EQ(pages[0x10], 0x11);
	dp::memory::SetProtectOverrideForTesting(nullptr);

	CHECK(!dp::memory::WriteProtectedBytes(nullptr, ones.data(), 1));
	CHECK(!dp::memory::WriteProtectedBytes(pages, ones.data(), 0));
	Bytes readBack(4);
	CHECK(!dp::memory::ReadBytes(pages + 0x2000, readBack.data(), readBack.size()));
	VirtualFree(pages, 0, MEM_RELEASE);
}

void TestTrampolineShapes() {
	FakeImage image;
	PlaceFunctions(image);
	struct Case {
		uint64_t rva;
		int      input;
		int      expected;
		bool     patchAbove;
	};
	const Case cases[] = {
	    {FnAbove, 1, 2, true},       {FnPrologue, 1, 3, false},  {FnRip, 2, 42, false},    {FnJcc, 0, 100, false},
	    {FnJcc, 5, 6, false},        {FnCall, 1, 11, false},     {FnShortJmp, 1, 6, false},
	};
	// MinHook's HDE64 has no VEX support; the reference core refuses such prologues.
	{
		void*             original = nullptr;
		dp::hooks::LinkId link     = 0;
		CHECK(dp::hooks::Create(image.At(FnVex), reinterpret_cast<void*>(&DetourAdd100), &original, &link) == dp::hooks::Status::UnsupportedFunction);
	}
	for (const Case& c : cases) {
		void* const target = image.At(c.rva);
		const Bytes before = image.Read(c.rva - 5, 16);
		CHECK_EQ(Call(image, c.rva, c.input), c.expected);

		void*                 original = nullptr;
		dp::hooks::LinkId     link     = 0;
		const dp::hooks::Status status = dp::hooks::Create(target, reinterpret_cast<void*>(&DetourAdd100), &original, &link);
		CHECK(status == dp::hooks::Status::Ok);
		if (status != dp::hooks::Status::Ok) continue;
		g_origA = reinterpret_cast<IntFn>(original);
		CHECK(image.Read(c.rva - 5, 16) == before);  // created disabled
		CHECK(dp::hooks::Enable(target) == dp::hooks::Status::Ok);

		const dp::hooks::HookInfo info = dp::hooks::Query(target);
		CHECK(info.exists && info.enabled);
		CHECK_EQ(info.patchAbove, c.patchAbove);
		if (c.patchAbove) {
			CHECK_EQ(image.At(c.rva - 5)[0], 0xE9);
			CHECK_EQ(image.At(c.rva)[0], 0xEB);
			CHECK_EQ(image.At(c.rva)[1], 0xF9);
		}
		else {
			CHECK_EQ(image.At(c.rva)[0], 0xE9);
		}
		CHECK_EQ(Call(image, c.rva, c.input), c.expected + 100);
		CHECK_EQ(reinterpret_cast<IntFn>(original)(c.input), c.expected);

		CHECK(dp::hooks::Create(target, reinterpret_cast<void*>(&DetourConstant), nullptr, nullptr) == dp::hooks::Status::AlreadyCreated);
		CHECK(dp::hooks::Disable(target) == dp::hooks::Status::Ok);
		CHECK(image.Read(c.rva - 5, 16) == before);
		CHECK(dp::hooks::Enable(target) == dp::hooks::Status::Ok);
		CHECK(dp::hooks::Remove(target, link) == dp::hooks::Status::Ok);
		CHECK(image.Read(c.rva - 5, 16) == before);
		CHECK_EQ(Call(image, c.rva, c.input), c.expected);
		CHECK(!dp::hooks::Query(target).exists);
	}
	CHECK(dp::hooks::Create(image.At(FnLoop), reinterpret_cast<void*>(&DetourConstant), nullptr, nullptr) == dp::hooks::Status::UnsupportedFunction);
	CHECK(dp::hooks::Create(image.At(FakeImage::DataStart), reinterpret_cast<void*>(&DetourConstant), nullptr, nullptr)
	      == dp::hooks::Status::NotExecutable);
	CHECK(dp::hooks::Remove(image.At(FnPrologue), 1) == dp::hooks::Status::NotCreated);
	dp::hooks::RemoveAll();
}

void TestDirectPatches() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost    host(image);
	EngineScope scope(host);
	const auto& api = scope.Api();
	const auto* ctx = host.AddOwner(1, "alpha");

	const Bytes original = image.Read(DataArea, 4);
	const Bytes patch    = {0xAA, 0xBB, 0xCC, 0xDD};
	CHECK(api.patchBytes(ctx, DataArea, original.data(), 4, patch.data(), 4));
	CHECK(image.Read(DataArea, 4) == patch);
	CHECK_EQ(ProtectionOf(image.At(DataArea)), PAGE_EXECUTE_READ);

	// Safety checks.
	CHECK(!api.patchBytes(ctx, DataArea, original.data(), 4, patch.data(), 4));
	CHECK(host.LoggedContaining("Plugin bytes patch failed at RVA 0x2000: game bytes did not match what the plugin expected"));
	CHECK(!api.patchBytes(ctx, DataArea + 0x10, nullptr, 0, patch.data(), 4));
	CHECK(host.LoggedContaining("patch is missing its safety check bytes"));
	CHECK(!api.patchBytes(ctx, DataArea + 0x10, original.data(), 4, patch.data(), 0));
	CHECK(host.LoggedContaining("patch size must be greater than zero"));
	CHECK(!api.patchBytes(ctx, FakeImage::Size - 2, original.data(), 4, patch.data(), 4));
	CHECK(host.LoggedContaining("patch range is outside D2R.exe"));
	CHECK(!api.patchBytes(ctx, DataArea + 0x10, original.data(), 4, nullptr, 4));
	CHECK(host.LoggedContaining("patch data is missing"));
	const Bytes live10 = image.Read(DataArea + 0x10, 4);
	CHECK(!api.patchBytes(ctx, DataArea + 0x10, live10.data(), 3, patch.data(), 4));
	CHECK(api.checkExpectedBytes(ctx, DataArea + 0x10, live10.data(), 4));
	CHECK(!api.checkExpectedBytes(ctx, DataArea + 0x10, original.data(), 4));
	CHECK(host.LoggedContaining("Plugin safety-check patch failed"));

	// Fill, write and rel32 forms.
	const Bytes live20 = image.Read(DataArea + 0x20, 3);
	CHECK(api.patchFill(ctx, DataArea + 0x20, live20.data(), 3, 0x90, 3));
	CHECK(image.Read(DataArea + 0x20, 3) == Bytes({0x90, 0x90, 0x90}));
	const Bytes live30 = image.Read(DataArea + 0x30, 8);
	CHECK(api.patchWrite(ctx, DataArea + 0x30, live30.data(), 4, 0x11223344, 4));
	CHECK(image.Read(DataArea + 0x30, 4) == Bytes({0x44, 0x33, 0x22, 0x11}));
	CHECK(!api.patchWrite(ctx, DataArea + 0x34, live30.data() + 4, 3, 1, 3));
	CHECK(host.LoggedContaining("Plugin write patch failed"));
	const Bytes live40 = image.Read(DataArea + 0x40, 6);
	CHECK(api.patchRel32(ctx, DataArea + 0x40, live40.data(), 6, FnPrologue, 6, D2RL::Rel32PatchKind::Jump));
	CHECK(image.Read(DataArea + 0x40, 6) == Bytes({0xE9, 0xBB, 0xF0, 0xFF, 0xFF, 0x90}));
	const Bytes live50 = image.Read(DataArea + 0x50, 5);
	CHECK(api.patchRel32(ctx, DataArea + 0x50, live50.data(), 5, DataArea + 0x50, 5, D2RL::Rel32PatchKind::Call));
	CHECK(image.Read(DataArea + 0x50, 5) == Bytes({0xE8, 0xFB, 0xFF, 0xFF, 0xFF}));
	const Bytes live60 = image.Read(DataArea + 0x60, 5);
	CHECK(!api.patchRel32(ctx, DataArea + 0x60, live60.data(), 5, FnPrologue, 5, static_cast<D2RL::Rel32PatchKind>(3)));
	CHECK(host.LoggedContaining("patch type is invalid"));
	CHECK(!api.patchRel32(ctx, DataArea + 0x60, live60.data(), 4, FnPrologue, 4, D2RL::Rel32PatchKind::Jump));
	CHECK(host.LoggedContaining("jump and call patches must be at least 5 bytes"));
	CHECK(!api.patchRel32(ctx, DataArea + 0x60, live60.data(), 5, FakeImage::Size, 5, D2RL::Rel32PatchKind::Jump));
	CHECK(image.Read(DataArea + 0x60, 5) == live60);

	// Protection failure: the write is refused and nothing changes.
	host.logs.clear();
	FailProtectCalls(1, 1000);
	const Bytes live70 = image.Read(DataArea + 0x70, 4);
	CHECK(!api.patchBytes(ctx, DataArea + 0x70, live70.data(), 4, patch.data(), 4));
	CHECK(host.LoggedContaining("could not write the patch"));
	CHECK(image.Read(DataArea + 0x70, 4) == live70);
	dp::memory::SetProtectOverrideForTesting(nullptr);

	// Registration failure (no usable plugin ID): original bytes are put back.
	const auto* anonymous = host.AddOwner(2, "");
	host.Owner(anonymous).known = false;
	CHECK(!api.patchBytes(anonymous, DataArea + 0x70, live70.data(), 4, patch.data(), 4));
	CHECK(host.LoggedContaining("OpenLoader could not save the patch owner"));
	CHECK(image.Read(DataArea + 0x70, 4) == live70);
}

void TestDirectHooks() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost    host(image);
	EngineScope scope(host);
	const auto& api = scope.Api();
	const auto* ctx = host.AddOwner(1, "alpha");

	void* slot = reinterpret_cast<void*>(1);
	auto  reg  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourAdd100), &slot);
	CHECK(api.installInlineHook(ctx, &reg));
	CHECK(slot != nullptr);
	g_origA = reinterpret_cast<IntFn>(slot);
	CHECK_EQ(Call(image, FnPrologue, 1), 103);

	// A second hook at the address fails (bytes changed): one hook per address.
	void* slot2 = reinterpret_cast<void*>(1);
	auto  reg2  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourConstant), &slot2);
	CHECK(!api.installInlineHook(ctx, &reg2));
	CHECK(slot2 == reinterpret_cast<void*>(1));  // the slot is cleared only once the checks pass

	const auto* noHooks = host.AddOwner(2, "beta", false);
	auto        reg3    = D2RL::MakeInlineHook(FnRip, image.At(FnRip), 6, reinterpret_cast<void*>(&DetourConstant));
	CHECK(!api.installInlineHook(noHooks, &reg3));
	CHECK(host.LoggedContaining("plugin must opt in to Native Hooks before installing hooks"));

	auto shortReg             = reg3;
	shortReg.registrationSize = 0x20;
	CHECK(!api.installInlineHook(ctx, &shortReg));
	CHECK(!api.installInlineHook(ctx, nullptr));

	auto noTarget   = reg3;
	noTarget.target = nullptr;
	CHECK(!api.installInlineHook(ctx, &noTarget));
	CHECK(host.LoggedContaining("hook target function is missing"));

	const auto* unknown       = host.AddOwner(3, "gamma");
	host.Owner(unknown).known = false;
	CHECK(!api.installInlineHook(unknown, &reg3));
	CHECK(host.LoggedContaining("could not find the plugin's runtime information"));

	// Registration size 0x28 has no original field; the hook still installs.
	const Bytes ripBytes      = image.Read(FnRip, 6);
	auto        noOriginal    = D2RL::MakeInlineHook(FnRip, ripBytes.data(), 6, reinterpret_cast<void*>(&DetourConstant));
	noOriginal.registrationSize = D2RL::InlineHookRegistrationRequiredSize;
	CHECK(api.installInlineHook(ctx, &noOriginal));
	CHECK_EQ(Call(image, FnRip, 1), -1);

	// Tracking failure removes the hook and clears the slot.
	const auto* untracked = host.AddOwner(4, "");
	const Bytes jccBytes  = image.Read(FnJcc, 5);
	void*       slot4     = nullptr;
	auto        reg4      = D2RL::MakeInlineHook(FnJcc, jccBytes.data(), 5, reinterpret_cast<void*>(&DetourConstant), &slot4);
	CHECK(!api.installInlineHook(untracked, &reg4));
	CHECK(host.LoggedContaining("hook was installed, but OpenLoader could not track it safely"));
	CHECK(slot4 == nullptr);
	CHECK(image.Read(FnJcc, 5) == jccBytes);
	CHECK_EQ(Call(image, FnJcc, 0), 100);
}

void TestHookTeardown() {
	{
		FakeImage image;
		PlaceFunctions(image);
		FakeHost    host(image);
		EngineScope scope(host);
		const auto& api = scope.Api();
		const auto* ctx = host.AddOwner(7, "alpha");
		const Bytes before = image.Read(FnPrologue, 9);
		const Bytes data   = image.Read(DataArea, 2);
		const Bytes patch  = {0x01, 0x02};
		void*       slot   = nullptr;
		auto        reg    = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourAdd100), &slot);
		CHECK(api.installInlineHook(ctx, &reg));
		g_origA = reinterpret_cast<IntFn>(slot);
		CHECK(api.patchBytes(ctx, DataArea, data.data(), 2, patch.data(), 2));

		dp::OnOwnerQuiesce(7);
		CHECK(image.Read(DataArea, 2) == patch);  // reference: direct patches stay
		CHECK_EQ(Call(image, FnPrologue, 1), 103);
		dp::OnOwnerRemoveInlineHooks(7);
		CHECK(image.Read(FnPrologue, 9) == before);
		CHECK_EQ(Call(image, FnPrologue, 1), 3);

		D2RL::Diagnostics::HookQuery query{D2RL::Diagnostics::HookQuerySize, 0, FnPrologue, PrologueBytes.data(), 5, 0};
		D2RL::Diagnostics::HookStatus status{};
		status.structSize = D2RL::Diagnostics::HookStatusSize;
		CHECK(dp::DiagnosticsServiceTable().queryHookStatus(ctx, &query, &status) == D2RL::Diagnostics::Result::Success);
		CHECK(status.state == ModificationState::Unchanged);
		dp::OnOwnerFinalize(7);
		// The direct patch record outlives the owner.
		D2RL::Diagnostics::HookQuery dataQuery{D2RL::Diagnostics::HookQuerySize, 0, DataArea, data.data(), 2, 0};
		const auto*                  observer = host.AddOwner(8, "observer");
		CHECK(dp::DiagnosticsServiceTable().queryHookStatus(observer, &dataQuery, &status) == D2RL::Diagnostics::Result::Success);
		CHECK(status.state == ModificationState::Tracked);
		CHECK(std::strcmp(status.ownerPluginId, "alpha") == 0);
	}
	{
		// Extension: direct patches restored on quiesce when enabled.
		FakeImage image;
		PlaceFunctions(image);
		FakeHost           host(image);
		dp::EngineOptions  options;
		options.restoreDirectPatchesOnQuiesce = true;
		EngineScope scope(host, options);
		const auto& api   = scope.Api();
		const auto* ctx   = host.AddOwner(9, "alpha");
		const Bytes data  = image.Read(DataArea, 4);
		const Bytes patch = {1, 2, 3, 4};
		CHECK(api.patchBytes(ctx, DataArea, data.data(), 2, patch.data(), 2));
		CHECK(api.patchBytes(ctx, DataArea + 2, data.data() + 2, 2, patch.data() + 2, 2));
		image.Poke(DataArea + 3, {0x77});  // someone else changed the second span
		dp::OnOwnerQuiesce(9);
		CHECK(image.Read(DataArea, 2) == Bytes(data.begin(), data.begin() + 2));
		CHECK(image.Read(DataArea + 2, 2) == Bytes({3, 0x77}));
	}
}

void TestHookConcurrency() {
	FakeImage image;
	PlaceFunctions(image);
	void*             original = nullptr;
	dp::hooks::LinkId link     = 0;
	void* const       target   = image.At(FnPrologue);
	CHECK(dp::hooks::Create(target, reinterpret_cast<void*>(&DetourAdd100), &original, &link) == dp::hooks::Status::Ok);
	g_origA = reinterpret_cast<IntFn>(original);

	std::atomic<bool> stop{false};
	std::atomic<int>  bad{0};
	std::atomic<uint64_t> calls{0};
	std::thread       worker([&] {
        const IntFn fn = image.Function<IntFn>(FnPrologue);
        while (!stop.load(std::memory_order_relaxed)) {
            const int result = fn(5);
            if (result != 7 && result != 107) ++bad;
            ++calls;
        }
	});
	const ULONGLONG deadline = GetTickCount64() + 10000;
	while (calls.load() == 0 && GetTickCount64() < deadline) std::this_thread::yield();
	const uint64_t started = calls.load();
	CHECK(started > 0);
	// Each change takes a thread snapshot (tens of milliseconds), so the loop
	// stays short.
	for (int i = 0; i < 25; ++i) {
		CHECK(dp::hooks::Enable(target) == dp::hooks::Status::Ok);
		CHECK(dp::hooks::Disable(target) == dp::hooks::Status::Ok);
		CHECK(dp::hooks::QueueEnable(target) == dp::hooks::Status::Ok);
		CHECK(dp::hooks::ApplyQueued() == dp::hooks::Status::Ok);
		CHECK(dp::hooks::Disable(target) == dp::hooks::Status::Ok);
	}
	stop = true;
	worker.join();
	CHECK_EQ(bad.load(), 0);
	CHECK(calls.load() > started);
	CHECK(dp::hooks::Remove(target, link) == dp::hooks::Status::Ok);
}

void TestChainedHooks() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost    host(image);
	EngineScope scope(host);
	const auto& api   = scope.Api();
	const auto& chain = dp::ChainedHookExtensionTable();
	CHECK_EQ(chain.extensionVersion, dp::ChainedHookExtensionVersion);
	CHECK_EQ(chain.extensionSize, sizeof(dp::ChainedHookExtension));
	const auto* a      = host.AddOwner(1, "alpha");
	const auto* b      = host.AddOwner(2, "beta");
	const auto* c      = host.AddOwner(3, "gamma");
	const Bytes before = image.Read(FnPrologue, 9);

	void* slotA = nullptr;
	auto  regA  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourAdd100), &slotA);
	CHECK(api.installInlineHook(a, &regA));
	g_origA = reinterpret_cast<IntFn>(slotA);

	void* slotB = nullptr;
	auto  regB  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourTimes2), &slotB);
	CHECK(!api.installInlineHook(b, &regB));  // default API keeps the reference single-hook result
	CHECK(chain.installChainedInlineHook(b, &regB));
	g_origB = reinterpret_cast<IntFn>(slotB);
	CHECK_EQ(Call(image, FnPrologue, 1), 206);

	void* slotC = nullptr;
	auto  regC  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourPlus1), &slotC);
	CHECK(chain.installChainedInlineHook(c, &regC));
	g_origC = reinterpret_cast<IntFn>(slotC);
	CHECK_EQ(Call(image, FnPrologue, 1), 207);

	// Wrong expected bytes are still rejected.
	const Bytes wrong = {0x90, 0x90, 0x90, 0x90, 0x90};
	auto        regX  = D2RL::MakeInlineHook(FnPrologue, wrong.data(), 5, reinterpret_cast<void*>(&DetourConstant));
	CHECK(!chain.installChainedInlineHook(c, &regX));

	// Diagnostics see three hook records from three owners.
	D2RL::Diagnostics::HookQuery  query{D2RL::Diagnostics::HookQuerySize, 0, FnPrologue, PrologueBytes.data(), 5, 0};
	D2RL::Diagnostics::HookStatus status{};
	status.structSize = D2RL::Diagnostics::HookStatusSize;
	CHECK(dp::DiagnosticsServiceTable().queryHookStatus(a, &query, &status) == D2RL::Diagnostics::Result::Success);
	CHECK_EQ(status.ownerCount, 3u);
	CHECK(status.kind == ModificationKind::InlineHook);

	// Middle link removed: C now calls A directly.
	CHECK(chain.removeChainedInlineHook(b, FnPrologue, reinterpret_cast<void*>(&DetourTimes2)));
	CHECK(!chain.removeChainedInlineHook(b, FnPrologue, reinterpret_cast<void*>(&DetourTimes2)));
	CHECK_EQ(Call(image, FnPrologue, 1), 104);
	// Base link removed through owner teardown: C calls the original code.
	dp::OnOwnerRemoveInlineHooks(1);
	CHECK_EQ(Call(image, FnPrologue, 1), 4);
	CHECK(image.At(FnPrologue)[0] == 0xE9);
	// Last link removed: bytes restored.
	CHECK(chain.removeChainedInlineHook(c, FnPrologue, reinterpret_cast<void*>(&DetourPlus1)));
	CHECK(image.Read(FnPrologue, 9) == before);
	CHECK_EQ(Call(image, FnPrologue, 1), 3);

	// Chained install on an unhooked address creates and enables the hook.
	void* slotD = nullptr;
	auto  regD  = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourAdd100), &slotD);
	CHECK(chain.installChainedInlineHook(a, &regD));
	g_origA = reinterpret_cast<IntFn>(slotD);
	CHECK_EQ(Call(image, FnPrologue, 1), 103);
	dp::OnOwnerRemoveInlineHooks(1);
	CHECK(image.Read(FnPrologue, 9) == before);
}

struct Mutations {
	const D2RL::MutationService& service = dp::MutationServiceTable();

	D2RL::Mutations::TransactionHandle Begin(const D2RL::PluginContext* ctx) const {
		D2RL::Mutations::TransactionHandle handle = 0;
		CHECK(service.beginTransaction(ctx, &handle) == MResult::Success);
		return handle;
	}
	MResult Bytes_(const D2RL::PluginContext* ctx, D2RL::Mutations::TransactionHandle tx, uint64_t rva, const Bytes& expected, const Bytes& bytes,
	               D2RL::Mutations::OperationHandle* op = nullptr) const {
		D2RL::Mutations::BytePatchRequest request{D2RL::Mutations::BytePatchRequestSize, 0, rva, expected.data(), static_cast<uint32_t>(expected.size()),
		                                          0, bytes.data(), static_cast<uint32_t>(bytes.size()), 0};
		D2RL::Mutations::OperationHandle handle = 0;
		const MResult result = service.stageBytePatch(ctx, tx, &request, &handle);
		if (op != nullptr) *op = handle;
		return result;
	}
	MResult Rel32(const D2RL::PluginContext* ctx, D2RL::Mutations::TransactionHandle tx, uint64_t rva, const Bytes& expected, uint64_t target,
	              D2RL::Rel32PatchKind kind) const {
		D2RL::Mutations::Rel32PatchRequest request{D2RL::Mutations::Rel32PatchRequestSize, 0, rva, expected.data(), static_cast<uint32_t>(expected.size()),
		                                           kind, target, static_cast<uint32_t>(expected.size()), 0};
		D2RL::Mutations::OperationHandle handle = 0;
		return service.stageRel32Patch(ctx, tx, &request, &handle);
	}
	MResult Hook(const D2RL::PluginContext* ctx, D2RL::Mutations::TransactionHandle tx, uint64_t rva, const Bytes& expected, void* detour,
	             D2RL::Mutations::OperationHandle* op = nullptr) const {
		D2RL::Mutations::InlineHookRequest request{D2RL::Mutations::InlineHookRequestSize, 0, rva, expected.data(), static_cast<uint32_t>(expected.size()),
		                                           0, detour, 0};
		D2RL::Mutations::OperationHandle handle = 0;
		const MResult result = service.stageInlineHook(ctx, tx, &request, &handle);
		if (op != nullptr) *op = handle;
		return result;
	}
	D2RL::Mutations::CommitResult Commit(const D2RL::PluginContext* ctx, D2RL::Mutations::TransactionHandle tx) const {
		D2RL::Mutations::CommitResult result{};
		result.structSize = D2RL::Mutations::CommitResultSize;
		const MResult returned = service.commit(ctx, tx, &result);
		CHECK(returned == result.result);
		return result;
	}
};

bool Restored(const D2RL::Mutations::CommitResult& result) {
	return D2RL::Mutations::HasFlag(result.flags, D2RL::Mutations::CommitFlags::OriginalStateRestored);
}

void TestMutationCommit() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost        host(image);
	EngineScope     scope(host);
	const Mutations m;
	const auto*     ctx      = host.AddOwner(5, "alpha");
	const Bytes     before   = image.Read(0x1000, 0x1100);

	const auto  tx     = m.Begin(ctx);
	const Bytes data   = image.Read(DataArea, 4);
	const Bytes rel    = image.Read(DataArea + 0x10, 6);
	D2RL::Mutations::OperationHandle byteOp = 0;
	D2RL::Mutations::OperationHandle hookOp = 0;
	CHECK(m.Bytes_(ctx, tx, DataArea, data, {9, 8, 7, 6}, &byteOp) == MResult::Success);
	CHECK(m.Rel32(ctx, tx, DataArea + 0x10, rel, FnPrologue, D2RL::Rel32PatchKind::Call) == MResult::Success);
	CHECK(m.Hook(ctx, tx, FnPrologue, PrologueBytes, reinterpret_cast<void*>(&DetourAdd100), &hookOp) == MResult::Success);
	CHECK(byteOp != 0 && hookOp > byteOp);

	void* original = reinterpret_cast<void*>(1);
	CHECK(m.service.getInlineHookOriginal(ctx, tx, hookOp, &original) == MResult::InvalidState);
	CHECK(original == nullptr);

	const auto result = m.Commit(ctx, tx);
	CHECK(result.result == MResult::Success);
	CHECK(result.failureReason == MReason::None);
	CHECK(!Restored(result));
	CHECK(image.Read(DataArea, 4) == Bytes({9, 8, 7, 6}));
	CHECK(image.Read(DataArea + 0x10, 6) == Bytes({0xE8, 0xEB, 0xF0, 0xFF, 0xFF, 0x90}));

	CHECK(m.service.getInlineHookOriginal(ctx, tx, hookOp, &original) == MResult::Success);
	CHECK(original != nullptr);
	g_origA = reinterpret_cast<IntFn>(original);
	CHECK_EQ(Call(image, FnPrologue, 1), 103);
	CHECK(m.service.getInlineHookOriginal(ctx, tx, byteOp, &original) == MResult::NotFound);
	CHECK(m.service.getInlineHookOriginal(ctx, tx, 9999, &original) == MResult::NotFound);

	// Committed transactions cannot be committed again or cancelled.
	const auto again = m.Commit(ctx, tx);
	CHECK(again.result == MResult::InvalidState);
	CHECK(!Restored(again));
	CHECK(m.service.cancelTransaction(ctx, tx) == MResult::InvalidState);

	// Another transaction touching committed bytes conflicts.
	const auto other = m.Begin(ctx);
	CHECK(m.Bytes_(ctx, other, DataArea + 2, {7, 6}, {0, 0}) == MResult::Success);
	const auto conflict = m.Commit(ctx, other);
	CHECK(conflict.result == MResult::Conflict);
	CHECK(conflict.failureReason == MReason::Overlap);
	CHECK(Restored(conflict));

	dp::OnOwnerQuiesce(5);
	CHECK(image.Read(0x1000, 0x1100) == before);
	CHECK_EQ(Call(image, FnPrologue, 1), 3);
	CHECK(m.service.getInlineHookOriginal(ctx, tx, hookOp, &original) == MResult::InvalidState);
	dp::OnOwnerFinalize(5);
	CHECK(m.service.getInlineHookOriginal(ctx, tx, hookOp, &original) == MResult::NotFound);
	CHECK_EQ(host.outstandingUses, 0);
}

void TestMutationRollback() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost        host(image);
	EngineScope     scope(host);
	const Mutations m;
	const auto*     ctx    = host.AddOwner(5, "alpha");
	const Bytes     before = image.Read(0x1000, 0x1100);
	const Bytes     a      = image.Read(DataArea, 4);
	const Bytes     b      = image.Read(DataArea + 0x10, 4);

	{
		// Overlap inside one transaction: the later operation is reported.
		const auto                       tx     = m.Begin(ctx);
		D2RL::Mutations::OperationHandle second = 0;
		CHECK(m.Bytes_(ctx, tx, DataArea, a, {1, 1, 1, 1}) == MResult::Success);
		CHECK(m.Bytes_(ctx, tx, DataArea + 3, {a[3]}, {2}, &second) == MResult::Success);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::Conflict && result.failureReason == MReason::Overlap);
		CHECK_EQ(result.operation, second);
		CHECK(Restored(result));
		const auto retry = m.Commit(ctx, tx);
		CHECK(retry.result == MResult::InvalidState && Restored(retry));
		CHECK(m.service.cancelTransaction(ctx, tx) == MResult::Success);
	}
	{
		// Expected bytes mismatch: nothing is written.
		const auto tx = m.Begin(ctx);
		CHECK(m.Bytes_(ctx, tx, DataArea, a, {1, 1, 1, 1}) == MResult::Success);
		CHECK(m.Bytes_(ctx, tx, DataArea + 0x10, {0, 0, 0, 0}, {2, 2, 2, 2}) == MResult::Success);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::ExpectedBytesMismatch && result.failureReason == MReason::ExpectedBytesMismatch);
		CHECK(image.Read(0x1000, 0x1100) == before);
	}
	{
		// Out of image.
		const auto tx = m.Begin(ctx);
		CHECK(m.Bytes_(ctx, tx, FakeImage::Size - 2, a, a) == MResult::Success);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::InvalidArgument && result.failureReason == MReason::InvalidRange);
	}
	{
		// Second write refused: first write and the prepared hook are undone.
		const auto tx = m.Begin(ctx);
		CHECK(m.Bytes_(ctx, tx, DataArea, a, {1, 1, 1, 1}) == MResult::Success);
		D2RL::Mutations::OperationHandle failing = 0;
		CHECK(m.Bytes_(ctx, tx, DataArea + 0x10, b, {2, 2, 2, 2}, &failing) == MResult::Success);
		CHECK(m.Hook(ctx, tx, FnPrologue, PrologueBytes, reinterpret_cast<void*>(&DetourConstant)) == MResult::Success);
		FailProtectCalls(3, 3);
		const auto result = m.Commit(ctx, tx);
		dp::memory::SetProtectOverrideForTesting(nullptr);
		CHECK(result.result == MResult::CommitFailed && result.failureReason == MReason::MemoryWriteFailed);
		CHECK(Restored(result));
		CHECK_EQ(result.operation, failing);
		CHECK(image.Read(0x1000, 0x1100) == before);
		CHECK(!dp::hooks::Query(image.At(FnPrologue)).exists);
	}
	{
		// Restore refused as well: RollbackFailed until memory can be written.
		const auto tx = m.Begin(ctx);
		CHECK(m.Bytes_(ctx, tx, DataArea, a, {1, 1, 1, 1}) == MResult::Success);
		CHECK(m.Bytes_(ctx, tx, DataArea + 0x10, b, {2, 2, 2, 2}) == MResult::Success);
		FailProtectCalls(3, 100000);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::RollbackFailed && result.failureReason == MReason::RollbackFailed);
		CHECK(!Restored(result));
		CHECK(image.Read(DataArea, 4) == Bytes({1, 1, 1, 1}));
		CHECK(m.service.cancelTransaction(ctx, tx) == MResult::RollbackFailed);
		dp::memory::SetProtectOverrideForTesting(nullptr);
		CHECK(m.service.cancelTransaction(ctx, tx) == MResult::Success);
		CHECK(image.Read(0x1000, 0x1100) == before);
		CHECK(m.service.cancelTransaction(ctx, tx) == MResult::NotFound);
	}
	{
		// Hook preparation failure.
		const auto                       tx = m.Begin(ctx);
		D2RL::Mutations::OperationHandle op = 0;
		CHECK(m.Hook(ctx, tx, FnLoop, image.Read(FnLoop, 5), reinterpret_cast<void*>(&DetourConstant), &op) == MResult::Success);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::CommitFailed && result.failureReason == MReason::HookPreparationFailed);
		CHECK_EQ(result.operation, op);
		CHECK(Restored(result));
	}
	{
		// Tracking failure (owner without a usable plugin ID).
		const auto* anonymous = host.AddOwner(6, "");
		const auto  tx        = m.Begin(anonymous);
		CHECK(m.Bytes_(anonymous, tx, DataArea, a, {1, 1, 1, 1}) == MResult::Success);
		CHECK(m.Hook(anonymous, tx, FnPrologue, PrologueBytes, reinterpret_cast<void*>(&DetourConstant)) == MResult::Success);
		const auto result = m.Commit(anonymous, tx);
		CHECK(result.result == MResult::CommitFailed && result.failureReason == MReason::TrackingFailed);
		CHECK(Restored(result));
		CHECK(image.Read(0x1000, 0x1100) == before);
	}
	{
		// A direct patch range blocks a transaction over the same bytes.
		CHECK(scope.Api().patchBytes(ctx, DataArea + 0x20, image.Read(DataArea + 0x20, 2).data(), 2, a.data(), 2));
		const auto tx = m.Begin(ctx);
		CHECK(m.Bytes_(ctx, tx, DataArea + 0x21, image.Read(DataArea + 0x21, 1), {0}) == MResult::Success);
		const auto result = m.Commit(ctx, tx);
		CHECK(result.result == MResult::Conflict && result.failureReason == MReason::Overlap);
	}
	CHECK_EQ(host.outstandingUses, 0);
}

void TestMutationLifecycle() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost        host(image);
	EngineScope     scope(host);
	const Mutations m;
	const auto*     ctx     = host.AddOwner(5, "alpha");
	const auto*     other   = host.AddOwner(6, "beta", false);
	const Bytes     a       = image.Read(DataArea, 4);
	const auto&     service = m.service;
	CHECK_EQ(service.serviceSize, 64u);
	CHECK_EQ(service.serviceVersion, 1u);

	D2RL::Mutations::TransactionHandle tx = 77;
	CHECK(service.beginTransaction(nullptr, &tx) == MResult::InvalidArgument);
	CHECK(service.beginTransaction(ctx, nullptr) == MResult::InvalidArgument);
	host.Owner(ctx).active = false;
	CHECK(service.beginTransaction(ctx, &tx) == MResult::OwnerInactive);
	CHECK_EQ(tx, 0u);
	host.Owner(ctx).active = true;

	tx = m.Begin(ctx);
	const auto tx2 = m.Begin(ctx);
	CHECK(tx2 == tx + 1);

	// Staging validation.
	D2RL::Mutations::BytePatchRequest request{D2RL::Mutations::BytePatchRequestSize, 0, DataArea, a.data(), 4, 0, a.data(), 4, 0};
	D2RL::Mutations::OperationHandle  op = 5;
	CHECK(service.stageBytePatch(ctx, tx, &request, nullptr) == MResult::InvalidArgument);
	auto flagged  = request;
	flagged.flags = 1;
	CHECK(service.stageBytePatch(ctx, tx, &flagged, &op) == MResult::Unsupported);
	CHECK_EQ(op, 0u);
	auto reserved      = request;
	reserved.reserved2 = 1;
	CHECK(service.stageBytePatch(ctx, tx, &reserved, &op) == MResult::Unsupported);
	auto small       = request;
	small.structSize = 40;
	CHECK(service.stageBytePatch(ctx, tx, &small, &op) == MResult::InvalidArgument);
	auto mismatched = request;
	mismatched.size = 3;
	CHECK(service.stageBytePatch(ctx, tx, &mismatched, &op) == MResult::InvalidArgument);
	CHECK(service.stageBytePatch(ctx, 9999, &request, &op) == MResult::NotFound);
	CHECK(service.stageBytePatch(other, tx, &request, &op) == MResult::NotFound);
	CHECK(m.Rel32(ctx, tx, DataArea, a, FnPrologue, D2RL::Rel32PatchKind::Jump) == MResult::InvalidArgument);  // size 4
	CHECK(m.Rel32(ctx, tx, DataArea, image.Read(DataArea, 5), FnPrologue, static_cast<D2RL::Rel32PatchKind>(0)) == MResult::InvalidArgument);
	CHECK(m.Hook(ctx, tx, FnPrologue, {0x48, 0x89, 0x5C, 0x24}, reinterpret_cast<void*>(&DetourConstant)) == MResult::InvalidArgument);
	CHECK(m.Hook(ctx, tx, FnPrologue, PrologueBytes, nullptr) == MResult::InvalidArgument);
	CHECK(m.Hook(other, m.Begin(other), FnPrologue, PrologueBytes, reinterpret_cast<void*>(&DetourConstant)) == MResult::Unsupported);
	{
		// The opt-in is checked before the expected pointer.
		D2RL::Mutations::InlineHookRequest nullExpected{D2RL::Mutations::InlineHookRequestSize, 0, FnPrologue, nullptr, 5, 0,
		                                                reinterpret_cast<void*>(&DetourConstant), 0};
		D2RL::Mutations::OperationHandle   hookOp = 0;
		CHECK(service.stageInlineHook(other, m.Begin(other), &nullExpected, &hookOp) == MResult::Unsupported);
		CHECK(service.stageInlineHook(ctx, tx, &nullExpected, &hookOp) == MResult::InvalidArgument);
	}

	// Empty transaction.
	const auto empty = m.Commit(ctx, tx2);
	CHECK(empty.result == MResult::InvalidState && empty.failureReason == MReason::EmptyTransaction);

	// Commit argument handling.
	CHECK(service.commit(ctx, tx, nullptr) == MResult::InvalidArgument);
	D2RL::Mutations::CommitResult tiny{};
	tiny.structSize = 8;
	CHECK(service.commit(ctx, tx, &tiny) == MResult::InvalidArgument);
	CHECK(tiny.result == MResult::Success);  // untouched
	CHECK(m.Commit(ctx, 9999).result == MResult::NotFound);
	host.Owner(ctx).active = false;
	CHECK(m.Commit(ctx, tx).result == MResult::OwnerInactive);
	CHECK(service.cancelTransaction(ctx, tx) == MResult::OwnerInactive);
	host.Owner(ctx).active = true;

	// Cancel an open transaction; staging afterwards fails.
	CHECK(service.stageBytePatch(ctx, tx, &request, &op) == MResult::Success);
	CHECK(service.cancelTransaction(ctx, tx) == MResult::Success);
	CHECK(service.stageBytePatch(ctx, tx, &request, &op) == MResult::NotFound);

	// Quiesce closes open transactions.
	const auto open = m.Begin(ctx);
	dp::OnOwnerQuiesce(5);
	CHECK(service.stageBytePatch(ctx, open, &request, &op) == MResult::InvalidState);
	const auto closed = m.Commit(ctx, open);
	CHECK(closed.result == MResult::InvalidState && Restored(closed));
	CHECK(service.cancelTransaction(ctx, open) == MResult::Success);
	CHECK_EQ(host.outstandingUses, 0);
}

void TestDiagnostics() {
	FakeImage image;
	PlaceFunctions(image);
	FakeHost    host(image);
	EngineScope scope(host);
	const auto& api     = scope.Api();
	const auto& service = dp::DiagnosticsServiceTable();
	CHECK_EQ(service.serviceSize, 24u);
	const auto* alpha = host.AddOwner(1, "alpha");
	const auto* beta  = host.AddOwner(2, "beta");

	const Bytes span = image.Read(FnPrologue, DataArea + 0x10 - FnPrologue);
	using D2RL::Diagnostics::Result;
	D2RL::Diagnostics::HookQuery  query{D2RL::Diagnostics::HookQuerySize, 0, DataArea, span.data() + (DataArea - FnPrologue), 8, 0};
	D2RL::Diagnostics::HookStatus status{};
	status.structSize = D2RL::Diagnostics::HookStatusSize;
	CHECK(service.queryHookStatus(alpha, &query, &status) == Result::Success);
	CHECK(status.state == ModificationState::Unchanged);
	CHECK_EQ(status.size, 8u);

	CHECK(api.patchBytes(alpha, DataArea, span.data() + (DataArea - FnPrologue), 4, Bytes({0, 0, 0, 0}).data(), 4));
	image.Poke(DataArea + 6, {0xEE});
	CHECK(service.queryHookStatus(beta, &query, &status) == Result::Success);
	CHECK(status.state == ModificationState::Tracked);
	CHECK(status.kind == ModificationKind::BytePatch);
	CHECK_EQ(status.ownerCount, 1u);
	CHECK(std::strcmp(status.ownerPluginId, "alpha") == 0);

	uint32_t count = 99;
	CHECK(service.enumerateModificationRanges(beta, &query, nullptr, 0, &count) == Result::BufferTooSmall);
	CHECK_EQ(count, 2u);
	CHECK(service.enumerateModificationRanges(beta, &query, nullptr, 4, &count) == Result::InvalidArgument);
	D2RL::Diagnostics::ModificationRange ranges[4]{};
	CHECK(service.enumerateModificationRanges(beta, &query, ranges, 1, &count) == Result::BufferTooSmall);
	CHECK(service.enumerateModificationRanges(beta, &query, ranges, 4, &count) == Result::Success);
	CHECK_EQ(count, 2u);
	CHECK_EQ(ranges[0].rva, DataArea);
	CHECK_EQ(ranges[0].size, 4u);
	CHECK(ranges[0].state == ModificationState::Tracked && ranges[0].kind == ModificationKind::BytePatch);
	CHECK(ranges[0].callThrough == CallThroughState::Unknown);
	CHECK(std::strcmp(ranges[0].ownerPluginId, "alpha") == 0);
	CHECK_EQ(ranges[0].structSize, D2RL::Diagnostics::ModificationRangeSize);
	CHECK_EQ(ranges[1].rva, DataArea + 6);
	CHECK_EQ(ranges[1].size, 1u);
	CHECK(ranges[1].state == ModificationState::Untracked && ranges[1].kind == ModificationKind::Unknown);
	CHECK(ranges[1].ownerPluginId[0] == '\0');

	// A hook by another owner: kind combines across the span.
	auto reg = D2RL::MakeInlineHook(FnPrologue, PrologueBytes.data(), 5, reinterpret_cast<void*>(&DetourConstant));
	CHECK(api.installInlineHook(beta, &reg));
	D2RL::Diagnostics::HookQuery hookQuery{D2RL::Diagnostics::HookQuerySize, 0, FnPrologue, PrologueBytes.data(), 5, 0};
	CHECK(service.queryHookStatus(alpha, &hookQuery, &status) == Result::Success);
	CHECK(status.state == ModificationState::Tracked && status.kind == ModificationKind::InlineHook);
	CHECK(service.enumerateModificationRanges(alpha, &hookQuery, ranges, 4, &count) == Result::Success);
	CHECK(count >= 1u);  // a rel32 byte equal to the original splits the run
	CHECK(ranges[0].kind == ModificationKind::InlineHook && ranges[0].callThrough == CallThroughState::Yes);
	CHECK(std::strcmp(ranges[0].ownerPluginId, "beta") == 0);

	D2RL::Diagnostics::HookQuery wide{D2RL::Diagnostics::HookQuerySize, 0, FnPrologue, span.data(), static_cast<uint32_t>(span.size()), 0};
	CHECK(service.queryHookStatus(alpha, &wide, &status) == Result::Success);
	CHECK(status.kind == ModificationKind::Multiple);
	CHECK_EQ(status.ownerCount, 2u);
	CHECK(status.ownerPluginId[0] == '\0');
	CHECK(service.enumerateModificationRanges(alpha, &wide, ranges, 4, &count) == Result::Success);
	CHECK(count >= 3u);

	// Live bytes equal to the query: Unchanged even though records exist.
	const Bytes live = image.Read(DataArea, 8);
	D2RL::Diagnostics::HookQuery same{D2RL::Diagnostics::HookQuerySize, 0, DataArea, live.data(), 8, 0};
	CHECK(service.queryHookStatus(alpha, &same, &status) == Result::Success);
	CHECK(status.state == ModificationState::Unchanged && status.ownerCount == 0);
	CHECK(service.enumerateModificationRanges(alpha, &same, nullptr, 0, &count) == Result::Success);
	CHECK_EQ(count, 0u);

	// Argument checks.
	CHECK(service.queryHookStatus(nullptr, &query, &status) == Result::InvalidArgument);
	auto flagged  = query;
	flagged.flags = 1;
	CHECK(service.queryHookStatus(alpha, &flagged, &status) == Result::InvalidArgument);
	auto huge         = query;
	huge.expectedSize = 65537;
	CHECK(service.queryHookStatus(alpha, &huge, &status) == Result::InvalidArgument);
	D2RL::Diagnostics::HookStatus shortStatus{};
	shortStatus.structSize = 64;
	CHECK(service.queryHookStatus(alpha, &query, &shortStatus) == Result::InvalidArgument);
	auto distant = query;
	distant.rva = 0x7FF000000000ULL;
	CHECK(service.queryHookStatus(alpha, &distant, &status) == Result::Unavailable);
	host.Owner(alpha).active = false;
	CHECK(service.queryHookStatus(alpha, &query, &status) == Result::OwnerInactive);
	CHECK(service.enumerateModificationRanges(alpha, &query, ranges, 4, &count) == Result::OwnerInactive);
	CHECK_EQ(host.outstandingUses, 0);
}

void TestMemoryPatchRecipes() {
	FakeImage image;
	PlaceFunctions(image);
	image.Poke(DataArea, {0x11, 0x12});
	const dp::GameImage game = dp::ResolveGameImage(reinterpret_cast<uintptr_t>(image.Base()));
	CHECK(game.base == image.Base());
	CHECK_EQ(game.size, FakeImage::Size);
	CHECK(dp::ResolveGameImage(reinterpret_cast<uintptr_t>(image.At(0x1000))).base == nullptr);

	const char* recipe = R"({
		"version": 1, "name": "Test", "description": "All forms",
		"d2rl": {"multiplayer": {"id": "m1", "role": "host"}},
		"patches": [
			{"rva": "0x2000", "op": "bytes", "bytes": "AA BB", "expected": [17, 18]},
			{"rva": 8208, "type": "nop", "size": 2},
			{"rva": "0x2020", "op": "fill", "value": "0x7F", "size": 3},
			{"rva": "0x2030", "op": "write_u32", "value": "0x11223344"},
			{"rva": "0x2040", "op": "jmp-rel32", "targetRva": "0x1100", "size": 6},
			{"rva": "0x2050", "op": "bytes", "bytes": "0x8B,0x05 c3 9090"}
		]})";
	dp::MemoryPatchFileResult result;
	CHECK(dp::ApplyMemoryPatchRecipe(recipe, game, &result));
	CHECK(result.status == dp::MemoryPatchFileStatus::Applied);
	CHECK(result.name == "Test" && result.description == "All forms");
	CHECK(result.hasMultiplayer && !result.multiplayerFallback && result.multiplayerId == "m1");
	CHECK(result.role == dp::MultiplayerRole::Host);
	CHECK_EQ(result.operationCount, 6u);
	CHECK_EQ(result.operationsApplied, 6u);
	CHECK(result.fingerprintValid);
	CHECK(image.Read(0x2000, 2) == Bytes({0xAA, 0xBB}));
	CHECK(image.Read(0x2010, 2) == Bytes({0x90, 0x90}));
	CHECK(image.Read(0x2020, 3) == Bytes({0x7F, 0x7F, 0x7F}));
	CHECK(image.Read(0x2030, 4) == Bytes({0x44, 0x33, 0x22, 0x11}));
	CHECK(image.Read(0x2040, 6) == Bytes({0xE9, 0xBB, 0xF0, 0xFF, 0xFF, 0x90}));
	CHECK(image.Read(0x2050, 5) == Bytes({0x8B, 0x05, 0xC3, 0x90, 0x90}));
	CHECK_EQ(ProtectionOf(image.At(0x2000)), PAGE_EXECUTE_READ);

	// Mismatch stops the file; earlier writes stay.
	const char* partial = R"({"version": 1, "patches": [
			{"rva": "0x2060", "op": "write-u8", "value": 1},
			{"rva": "0x2061", "op": "write-u8", "value": 2, "expected": "00"},
			{"rva": "0x2062", "op": "write-u8", "value": 3}]})";
	const Bytes before62 = image.Read(0x2062, 1);
	CHECK(!dp::ApplyMemoryPatchRecipe(partial, game, &result));
	CHECK(result.status == dp::MemoryPatchFileStatus::Failed);
	CHECK(result.error == "Patch 1 failed: Expected bytes did not match the loaded image.");
	CHECK_EQ(result.operationsApplied, 1u);
	CHECK(result.fingerprintValid);
	CHECK_EQ(image.Read(0x2060, 1)[0], 1);
	CHECK(image.Read(0x2062, 1) == before62);

	// Parse errors leave memory untouched.
	struct Bad {
		const char* json;
		const char* error;
	};
	const Bad bad[] = {
	    {R"({"version": 2, "patches": []})", "Unsupported patch recipe version."},
	    {R"({"version": 1})", "Patch recipe requires a `patches` array."},
	    {R"([1])", "Patch recipe root must be an object."},
	    {R"({"version": 1, "patches": [{"rva": 1}]})", "Patch 0 failed: Patch entry requires 'op'."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "frob"}]})", "Patch 0 failed: Unknown patch operation 'frob'."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "write-u8", "value": 256}]})", "Patch 0 failed: Patch value is out of range for 'write-u8'."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "bytes", "bytes": "8B0"}]})", "Patch 0 failed: Field 'bytes' is not valid hex bytes."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "bytes", "bytes": [1, 300]}]})", "Patch 0 failed: Field 'bytes' contains a byte larger than 0xFF."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "bytes", "bytes": "AA", "expected": "AA BB"}]})", "Patch 0 failed: Patch byte size mismatch."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "jmp-rel32", "targetRva": 2, "size": 4}]})", "Patch 0 failed: rel32 patch size must be at least 5 bytes."},
	    {R"({"version": 1, "patches": [{"rva": 0, "op": "call-rel32", "targetRva": "0x100000000"}]})", "Patch 0 failed: rel32 target is out of range."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "fill", "value": 1, "size": 0}]})", "Patch 0 failed: Fill patch value or size is out of range."},
	    {R"({"version": 1, "patches": [{"rva": 1, "op": "nop"}]})", "Patch 0 failed: Missing numeric field 'size'."},
	    {R"({"version": 1, "patches": [{"rva": true, "op": "nop", "size": 1}]})", "Patch 0 failed: Field 'rva' must be a number or integer string."},
	    {R"({"version": 1, "patches": [{"rva": "0x1FFFF", "op": "nop", "size": 1}]})", "Patch 0 failed: Patch RVA is outside the addressable image."},
	};
	const Bytes snapshot = image.Read(0, FakeImage::DataStart);
	for (const Bad& entry : bad) {
		dp::MemoryPatchFileResult failed;
		CHECK(!dp::ApplyMemoryPatchRecipe(entry.json, game, &failed));
		CHECK(failed.status == dp::MemoryPatchFileStatus::Failed);
		if (failed.error != entry.error) std::fprintf(stderr, "  got '%s'\n  want '%s'\n", failed.error.c_str(), entry.error);
		CHECK(failed.error == entry.error);
	}
	CHECK(image.Read(0, FakeImage::DataStart) == snapshot);

	// Malformed multiplayer metadata falls back to shared.
	dp::MemoryPatchFileResult fallback;
	CHECK(dp::ApplyMemoryPatchRecipe(R"({"version": 1, "patches": [], "d2rl": {"multiplayer": {"id": "x", "role": "boss"}}})", game, &fallback));
	CHECK(fallback.hasMultiplayer && fallback.multiplayerFallback && fallback.role == dp::MultiplayerRole::Shared);

	// Directory scan: sorted *.json files, disabled scopes recorded.
	const auto root = std::filesystem::temp_directory_path() / ("ol_patching_test_" + std::to_string(GetCurrentProcessId()));
	std::filesystem::remove_all(root);
	const auto modDir    = root / "mods" / "mymod" / "d2rloader" / "patches";
	const auto globalDir = root / "d2rloader" / "patches";
	std::filesystem::create_directories(modDir);
	std::filesystem::create_directories(globalDir);
	const auto write = [](const std::filesystem::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; };
	write(modDir / "b.json", R"({"version": 1, "patches": [{"rva": "0x2070", "op": "write-u8", "value": 2}]})");
	write(modDir / "a.json", R"({"version": 1, "patches": [{"rva": "0x2070", "op": "write-u8", "value": 1}]})");
	write(modDir / "c.txt", "ignored");
	write(modDir / "d.json", R"({"version": 1, "patches": [{"rva": "0x2071", "op": "write-u8", "value": 1, "expected": "00"}]})");
	write(globalDir / "g.json", R"({"version": 1, "patches": [], "d2rl": {"multiplayer": {"id": "g", "role": "client"}}})");
	std::vector<dp::MemoryPatchFileResult> results;
	dp::ApplyStartupMemoryPatches(root, "mymod", true, false, game, results);
	CHECK_EQ(results.size(), 4u);
	if (results.size() == 4) {
		CHECK(results[0].path.filename() == "a.json" && results[0].status == dp::MemoryPatchFileStatus::Applied);
		CHECK(results[1].path.filename() == "b.json" && results[1].status == dp::MemoryPatchFileStatus::Applied);
		CHECK(results[2].path.filename() == "d.json" && results[2].status == dp::MemoryPatchFileStatus::Failed);
		CHECK(results[3].path.filename() == "g.json" && results[3].status == dp::MemoryPatchFileStatus::Disabled);
		CHECK(results[3].error == "allow_global_extensions is disabled");
	}
	CHECK_EQ(image.Read(0x2070, 1)[0], 2);  // b.json ran after a.json
	const dp::SharedPatchFingerprints shared = dp::CollectSharedPatchFingerprints(results);
	CHECK_EQ(shared.digests.size(), 2u);
	CHECK(!shared.complete);  // d.json is a failed shared file
	std::filesystem::remove_all(root);
}

void TestFingerprint() {
	std::array<uint8_t, 32> digest{};
	std::string             error;
	CHECK(dp::FingerprintEffectiveWrites({{0x10, {0xAA, 0xBB}}, {0x11, {0xCC}}}, digest, &error));
	const uint8_t expected[32] = {0xb0, 0x52, 0x69, 0x01, 0x20, 0xb6, 0x2a, 0x54, 0x32, 0x04, 0xd0, 0x13, 0x02, 0x17, 0x91, 0x69, /* second half */
	                              0x65, 0x4e, 0x84, 0x8d, 0x5d, 0x4d, 0x0c, 0x2c, 0x7d, 0x4a, 0x43, 0x03, 0x88, 0xa1, 0x7b, 0x40};
	CHECK(std::memcmp(digest.data(), expected, 32) == 0);
	// Order of operations decides overlapping bytes; order of RVAs does not.
	std::array<uint8_t, 32> reordered{};
	CHECK(dp::FingerprintEffectiveWrites({{0x11, {0x00}}, {0x10, {0xAA, 0xCC}}}, reordered, nullptr));
	CHECK(reordered == digest);
	CHECK(!dp::FingerprintEffectiveWrites({{UINT64_MAX, {1, 2}}}, digest, &error));
	CHECK(error == "The effective memory writes could not be fingerprinted safely.");
	CHECK(!dp::FingerprintEffectiveWrites({{0, Bytes(1024 * 1024 + 1)}}, digest, &error));
}

// Shutdown returns the engine to its initial state: handle numbering starts
// at 1 again, as in a freshly loaded core.
void TestEngineReset() {
	FakeImage image;
	PlaceFunctions(image);
	for (int round = 0; round < 2; ++round) {
		FakeHost        host(image);
		EngineScope     scope(host);
		const Mutations m;
		const auto*     ctx = host.AddOwner(5, "alpha");
		CHECK_EQ(m.Begin(ctx), 1u);
		CHECK_EQ(m.Begin(ctx), 2u);
	}
}

int StraddleDetour() {
	return 7;
}

// A prologue whose first instruction runs past a protection boundary into a
// readable page is decoded across it, as MinHook does.
void TestHookAcrossProtectionBoundary() {
	FakeImage image;
	FakeHost  host(image);
	EngineScope scope(host);
	const uint64_t rva = FakeImage::DataStart - 2;
	image.Poke(rva, {0xB8, 0x11});
	image.Poke(FakeImage::DataStart, {0x22, 0x33, 0x44, 0xC3});
	const Bytes before   = image.Read(rva, 6);
	void*       original = nullptr;
	CHECK_EQ(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original), 0);
	CHECK(original != nullptr);
	CHECK(image.Read(rva, 1)[0] == 0xE9);
	CHECK_EQ(openloader::patching::RemoveHostInlineHook(image.At(rva)), 0);
	CHECK(image.Read(rva, 6) == before);
}

// The instruction after the copied prologue must decode too (MinHook decodes
// it before noticing the prologue is long enough); 0xD5 is invalid in x64.
void TestHookInvalidFollowingInstruction() {
	FakeImage   image;
	FakeHost    host(image);
	EngineScope scope(host);
	const uint64_t rva = FakeImage::DataStart - 0x100;
	image.Poke(rva, {0x48, 0x83, 0xEC, 0x28, 0xB8, 0x01, 0x02, 0x03, 0x04, 0xD5, 0xC3});
	const Bytes before   = image.Read(rva, 11);
	void*       original = nullptr;
	CHECK(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original) != 0);
	CHECK(original == nullptr);
	CHECK(image.Read(rva, 11) == before);
	image.Poke(rva + 9, {0x90});
	CHECK_EQ(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original), 0);
	CHECK_EQ(openloader::patching::RemoveHostInlineHook(image.At(rva)), 0);

	// HDE64 has no VEX support: C5 after the prologue is an invalid LDS.
	image.Poke(rva, {0x48, 0x89, 0x5C, 0x4F, 0x8A, 0xC5, 0x00, 0x3B, 0x76, 0xB1, 0xEC, 0x27, 0x62, 0x9D, 0xD8, 0x13});
	CHECK(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original) != 0);

	// HDE64 refuses a REX prefix followed by another REX (the CPU uses the last).
	image.Poke(rva, {0x40, 0x48, 0x89, 0xC8, 0x90, 0x90, 0xC3});
	original = nullptr;
	CHECK(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original) != 0);
	image.Poke(rva, {0x90});
	CHECK_EQ(openloader::patching::InstallHostInlineHook(image.At(rva), reinterpret_cast<void*>(&StraddleDetour), &original), 0);
	CHECK_EQ(openloader::patching::RemoveHostInlineHook(image.At(rva)), 0);
}

// Two-phase host hook teardown: Disable restores the bytes but keeps the trampoline callable; Remove frees it.
void TestHostHookDisableThenRemove() {
	FakeImage   image;
	PlaceFunctions(image);
	FakeHost    host(image);
	EngineScope scope(host);
	void* const target   = image.At(FnPrologue);
	const Bytes before   = image.Read(FnPrologue, 16);
	void*       original = nullptr;
	CHECK_EQ(dp::DisableHostInlineHook(target), static_cast<int>(dp::hooks::Status::NotCreated));
	CHECK_EQ(dp::InstallHostInlineHook(target, reinterpret_cast<void*>(&DetourConstant), &original), 0);
	CHECK(original != nullptr);
	CHECK_EQ(Call(image, FnPrologue, 5), -1);

	CHECK_EQ(dp::DisableHostInlineHook(target), 0);
	CHECK(image.Read(FnPrologue, 16) == before);
	CHECK_EQ(Call(image, FnPrologue, 5), 7);
	CHECK_EQ(reinterpret_cast<IntFn>(original)(5), 7);
	const dp::hooks::HookInfo info = dp::hooks::Query(target);
	CHECK(info.exists && !info.enabled);
	// Still registered, so a second install at the address is refused, while Enable re-arms the kept trampoline.
	CHECK(dp::InstallHostInlineHook(target, reinterpret_cast<void*>(&DetourConstant), &original) != 0);
	CHECK_EQ(dp::EnableHostInlineHook(target), 0);
	CHECK_EQ(Call(image, FnPrologue, 5), -1);
	CHECK_EQ(dp::DisableHostInlineHook(target), 0);
	CHECK_EQ(Call(image, FnPrologue, 5), 7);

	CHECK_EQ(dp::RemoveHostInlineHook(target), 0);
	CHECK(!dp::hooks::Query(target).exists);
	CHECK(image.Read(FnPrologue, 16) == before);
	CHECK_EQ(dp::DisableHostInlineHook(target), static_cast<int>(dp::hooks::Status::NotCreated));
	CHECK_EQ(dp::EnableHostInlineHook(target), static_cast<int>(dp::hooks::Status::NotCreated));
	CHECK_EQ(dp::RemoveHostInlineHook(target), static_cast<int>(dp::hooks::Status::NotCreated));
}

// A commit overlapping several applied transactions reports the first staged
// operation that overlaps any of them.
void TestMutationConflictOrder() {
	FakeImage       image;
	FakeHost        host(image);
	EngineScope     scope(host);
	const Mutations m;
	const auto*     ctx = host.AddOwner(1, "alpha");
	const Bytes     a   = image.Read(DataArea, 4);
	const Bytes     b   = image.Read(DataArea + 0x10, 4);
	const auto      tx1 = m.Begin(ctx);
	CHECK(m.Bytes_(ctx, tx1, DataArea, a, Bytes({1, 2, 3, 4})) == MResult::Success);
	CHECK(m.Commit(ctx, tx1).result == MResult::Success);
	const auto tx2 = m.Begin(ctx);
	CHECK(m.Bytes_(ctx, tx2, DataArea + 0x10, b, Bytes({5, 6, 7, 8})) == MResult::Success);
	CHECK(m.Commit(ctx, tx2).result == MResult::Success);

	const auto                       tx3 = m.Begin(ctx);
	D2RL::Mutations::OperationHandle first = 0, second = 0;
	CHECK(m.Bytes_(ctx, tx3, DataArea + 0x12, Bytes({7}), Bytes({9}), &first) == MResult::Success);
	CHECK(m.Bytes_(ctx, tx3, DataArea + 1, Bytes({2}), Bytes({9}), &second) == MResult::Success);
	const auto result = m.Commit(ctx, tx3);
	CHECK(result.result == MResult::Conflict);
	CHECK_EQ(result.operation, first);
}

// Enumerated ranges come out in address order: an untracked gap in front of a
// tracked piece of the same differing run is listed first.
void TestDiagnosticsRangeOrder() {
	FakeImage   image;
	FakeHost    host(image);
	EngineScope scope(host);
	const auto& api     = scope.Api();
	const auto& service = dp::DiagnosticsServiceTable();
	const auto* alpha   = host.AddOwner(1, "alpha");
	const uint64_t rva  = DataArea + 0x40;
	image.Poke(rva, {1, 2, 3, 4, 5, 6, 7, 8});
	const Bytes original = image.Read(rva, 8);
	CHECK(api.patchBytes(alpha, rva + 4, original.data() + 4, 4, Bytes({0xA0, 0xA1, 0xA2, 0xA3}).data(), 4));
	image.Poke(rva, {0xB0, 0xB1, 0xB2, 0xB3});
	using D2RL::Diagnostics::Result;
	D2RL::Diagnostics::HookQuery         query{D2RL::Diagnostics::HookQuerySize, 0, rva, original.data(), 8, 0};
	D2RL::Diagnostics::ModificationRange ranges[4]{};
	uint32_t                             count = 0;
	CHECK(service.enumerateModificationRanges(alpha, &query, ranges, 4, &count) == Result::Success);
	CHECK_EQ(count, 2u);
	CHECK_EQ(ranges[0].rva, rva);
	CHECK_EQ(ranges[0].size, 4u);
	CHECK(ranges[0].state == ModificationState::Untracked);
	CHECK_EQ(ranges[1].rva, rva + 4);
	CHECK(ranges[1].state == ModificationState::Tracked);
	CHECK(std::strcmp(ranges[1].ownerPluginId, "alpha") == 0);

	// The service reads at the raw image base; broken headers do not matter.
	image.Poke(0, {0x00, 0x00});
	CHECK(service.enumerateModificationRanges(alpha, &query, ranges, 4, &count) == Result::Success);
	CHECK_EQ(count, 2u);
}

struct NamedTest {
	const char* name;
	void (*run)();
};

const NamedTest g_tests[] = {
    {"decoder", &TestDecoder},
    {"decoder_regressions", &TestDecoderRegressions},
    {"trampoline_refusals", &TestTrampolineRefusals},
    {"write_protected_bytes", &TestWriteProtectedBytes},
    {"trampoline_shapes", &TestTrampolineShapes},
    {"direct_patches", &TestDirectPatches},
    {"direct_hooks", &TestDirectHooks},
    {"hook_teardown", &TestHookTeardown},
    {"hook_concurrency", &TestHookConcurrency},
    {"chained_hooks", &TestChainedHooks},
    {"mutation_commit", &TestMutationCommit},
    {"mutation_rollback", &TestMutationRollback},
    {"mutation_lifecycle", &TestMutationLifecycle},
    {"diagnostics", &TestDiagnostics},
    {"memory_patch_recipes", &TestMemoryPatchRecipes},
    {"fingerprint", &TestFingerprint},
    {"engine_reset", &TestEngineReset},
    {"hook_protection_boundary", &TestHookAcrossProtectionBoundary},
    {"diagnostics_range_order", &TestDiagnosticsRangeOrder},
    {"hook_invalid_following_instruction", &TestHookInvalidFollowingInstruction},
    {"host_hook_disable_then_remove", &TestHostHookDisableThenRemove},
    {"mutation_conflict_order", &TestMutationConflictOrder},
};

}

int main(int argc, char** argv) {
	int ran = 0;
	for (const NamedTest& t : g_tests) {
		bool selected = argc < 2;
		for (int i = 1; i < argc; ++i) selected = selected || std::strcmp(argv[i], t.name) == 0;
		if (!selected) continue;
		const int before = g_failures;
		try {
			t.run();
		}
		catch (const std::exception& e) {
			std::fprintf(stderr, "%s: exception: %s\n", t.name, e.what());
			++g_failures;
		}
		std::printf("%s: %s\n", t.name, g_failures == before ? "ok" : "FAILED");
		++ran;
	}
	if (ran == 0) {
		std::fprintf(stderr, "no test matched\n");
		return 2;
	}
	return g_failures == 0 ? 0 : 1;
}
