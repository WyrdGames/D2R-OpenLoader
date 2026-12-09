#include "hook.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstring>

namespace openloader::runtime {

namespace {

constexpr size_t kAbsJumpSize = 14;

size_t decodeModRmTail(const uint8_t* code, size_t pos, size_t maxLen) {
    if (pos >= maxLen) {
        return 0;
    }
    const uint8_t modrm = code[pos++];
    const uint8_t mod = (modrm >> 6) & 0x03u;
    const uint8_t rm = modrm & 0x07u;

    if (mod == 0x03u) {
        return pos;
    }
    // Reject RIP-relative addressing so stolen bytes stay position-independent.
    if (mod == 0x00u && rm == 0x05u) {
        return 0;
    }
    bool hasDisp32 = (mod == 0x02u);
    bool hasDisp8 = (mod == 0x01u);

    if (rm == 0x04u) {
        if (pos >= maxLen) {
            return 0;
        }
        const uint8_t sib = code[pos++];
        if (mod == 0x00u && (sib & 0x07u) == 0x05u) {
            hasDisp32 = true;
        }
    }

    if (hasDisp8) {
        pos += 1;
    } else if (hasDisp32) {
        pos += 4;
    }
    return (pos <= maxLen) ? pos : 0;
}

size_t decodeSingleX64Instruction(const uint8_t* code, size_t maxLen) {
    if (maxLen == 0) {
        return 0;
    }
    size_t pos = 0;
    bool hasOperandOverride = false;
    uint8_t rex = 0;

    while (pos < maxLen) {
        const uint8_t b = code[pos];
        if (b == 0x66u) {
            hasOperandOverride = true;
            ++pos;
        } else if (b == 0x67u || b == 0xF2u || b == 0xF3u ||
                   b == 0x2Eu || b == 0x3Eu || b == 0x26u ||
                   b == 0x36u || b == 0x64u || b == 0x65u) {
            ++pos;
        } else {
            break;
        }
    }

    if (pos < maxLen && (code[pos] & 0xF0u) == 0x40u) {
        rex = code[pos++];
    }

    if (pos >= maxLen) {
        return 0;
    }

    const uint8_t op = code[pos++];

    if (op == 0x90u || (op >= 0x50u && op <= 0x5Fu)) {
        return pos;
    }
    if (op == 0x6Au) {
        return (pos + 1 <= maxLen) ? (pos + 1) : 0;
    }
    if (op == 0x68u) {
        return (pos + 4 <= maxLen) ? (pos + 4) : 0;
    }
    if (op >= 0xB8u && op <= 0xBFu) {
        const size_t immLen = (rex & 0x08u) ? 8 : (hasOperandOverride ? 2 : 4);
        return (pos + immLen <= maxLen) ? (pos + immLen) : 0;
    }
    if (op == 0x89u || op == 0x8Bu || op == 0x8Du || op == 0x85u ||
        op == 0x31u || op == 0x33u || op == 0x29u || op == 0x2Bu ||
        op == 0x01u || op == 0x03u || op == 0x39u || op == 0x3Bu) {
        return decodeModRmTail(code, pos, maxLen);
    }
    if (op == 0x83u || op == 0xC6u) {
        const size_t afterMod = decodeModRmTail(code, pos, maxLen);
        return (afterMod != 0 && afterMod + 1 <= maxLen) ? (afterMod + 1) : 0;
    }
    if (op == 0x81u || op == 0xC7u) {
        const size_t afterMod = decodeModRmTail(code, pos, maxLen);
        const size_t immLen = hasOperandOverride ? 2 : 4;
        return (afterMod != 0 && afterMod + immLen <= maxLen) ? (afterMod + immLen) : 0;
    }
    if (op == 0x0Fu && pos < maxLen) {
        const uint8_t op2 = code[pos++];
        if (op2 == 0x1Fu || op2 == 0x28u || op2 == 0x29u ||
            op2 == 0x10u || op2 == 0x11u || op2 == 0xB6u || op2 == 0xB7u) {
            return decodeModRmTail(code, pos, maxLen);
        }
    }

    return 0;
}

size_t computeStolenLength(const uint8_t* target, size_t maxInspect) {
    size_t total = 0;
    while (total < kAbsJumpSize && total < maxInspect) {
        const size_t instLen = decodeSingleX64Instruction(target + total, maxInspect - total);
        if (instLen == 0) {
            return 0;
        }
        total += instLen;
    }
    return (total >= kAbsJumpSize && total <= maxInspect) ? total : 0;
}

void writeAbsJump(uint8_t* dst, uint64_t targetAddress) {
    dst[0] = 0xFFu;
    dst[1] = 0x25u;
    dst[2] = 0x00u;
    dst[3] = 0x00u;
    dst[4] = 0x00u;
    dst[5] = 0x00u;
    std::memcpy(dst + 6, &targetAddress, sizeof(targetAddress));
}

}

bool installCounterHook(
    const std::string& siteName,
    uint8_t* target,
    size_t maxInspectLength,
    volatile uint64_t* counterAddress,
    CounterHook& outHook,
    std::string& outError) {
    outHook = CounterHook{};
    outError.clear();

    if (target == nullptr || counterAddress == nullptr || maxInspectLength < kAbsJumpSize) {
        outError = "invalid hook installation arguments";
        return false;
    }

    const size_t stolenLen = computeStolenLength(target, maxInspectLength);
    if (stolenLen < kAbsJumpSize) {
        outError = "unable to decode position-independent prologue >= 14 bytes at " + siteName;
        return false;
    }

    void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (page == nullptr) {
        outError = "VirtualAlloc failed for hook trampoline";
        return false;
    }

    uint8_t* stub = static_cast<uint8_t*>(page);
    uint8_t* trampoline = stub + 64;

    // Preserve all registers and flags around atomic 64-bit counter increment.
    size_t off = 0;
    stub[off++] = 0x50u;
    stub[off++] = 0x9Cu;
    stub[off++] = 0x48u;
    stub[off++] = 0xB8u;
    const uint64_t counterAddrVal = reinterpret_cast<uint64_t>(counterAddress);
    std::memcpy(stub + off, &counterAddrVal, sizeof(counterAddrVal));
    off += sizeof(counterAddrVal);
    stub[off++] = 0xF0u;
    stub[off++] = 0x48u;
    stub[off++] = 0xFFu;
    stub[off++] = 0x00u;
    stub[off++] = 0x9Du;
    stub[off++] = 0x58u;
    writeAbsJump(stub + off, reinterpret_cast<uint64_t>(trampoline));

    std::memcpy(trampoline, target, stolenLen);
    writeAbsJump(trampoline + stolenLen, reinterpret_cast<uint64_t>(target + stolenLen));
    FlushInstructionCache(GetCurrentProcess(), page, 256);

    outHook.originalBytes.assign(target, target + stolenLen);

    DWORD oldProt = 0;
    if (!VirtualProtect(target, stolenLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(page, 0, MEM_RELEASE);
        outError = "VirtualProtect(RWX) failed at " + siteName;
        return false;
    }

    writeAbsJump(target, reinterpret_cast<uint64_t>(stub));
    for (size_t i = kAbsJumpSize; i < stolenLen; ++i) {
        target[i] = 0x90u;
    }

    DWORD dummyProt = 0;
    VirtualProtect(target, stolenLen, oldProt, &dummyProt);
    FlushInstructionCache(GetCurrentProcess(), target, stolenLen);

    outHook.siteName = siteName;
    outHook.target = target;
    outHook.stubPage = page;
    outHook.stolenLength = stolenLen;
    outHook.active = true;
    return true;
}

bool removeCounterHook(CounterHook& hook, std::string& outError) {
    outError.clear();
    if (!hook.active) {
        return true;
    }
    if (hook.target == nullptr || hook.originalBytes.size() != hook.stolenLength) {
        outError = "corrupted hook record during detach";
        return false;
    }

    DWORD oldProt = 0;
    if (!VirtualProtect(hook.target, hook.stolenLength, PAGE_EXECUTE_READWRITE, &oldProt)) {
        outError = "VirtualProtect(RWX) failed while restoring " + hook.siteName;
        return false;
    }

    std::memcpy(hook.target, hook.originalBytes.data(), hook.stolenLength);

    DWORD dummyProt = 0;
    VirtualProtect(hook.target, hook.stolenLength, oldProt, &dummyProt);
    FlushInstructionCache(GetCurrentProcess(), hook.target, hook.stolenLength);

    if (hook.stubPage != nullptr) {
        VirtualFree(hook.stubPage, 0, MEM_RELEASE);
        hook.stubPage = nullptr;
    }

    hook.active = false;
    return true;
}

}
