// PRIVATE. Build-time pinned SHA-256 of owner manifests and binding tables, checked before use.
#pragma once

#include "ol_mapper/image_guard.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace olp::integrity {

struct PinnedFile {
    const char* name;    // file name inside the manifest directory
    const char* sha256;  // lowercase hex
};

struct PinSet {
    const char* imageKey;
    const char* bindingsSha256;
    const PinnedFile* manifestFiles;  // sorted by name
    size_t manifestFileCount;
};

// Generated at configure time from bindings/<key>.toml and owner-manifests/<key>/*.toml.
const PinSet& builtinPins() noexcept;
const PinSet* findBuiltinPins(std::string_view imageKey) noexcept;

enum class Failure { None, ManifestSet, ManifestBytes, BindingsBytes };

struct Result {
    Failure failure = Failure::None;
    std::string diagnostic;
    bool ok() const noexcept { return failure == Failure::None; }
};

struct VerifiedFile {
    std::string name;
    std::string bytes;
};

bool isPinned(const PinSet& pins, std::string_view imageKey) noexcept;
bool readFileBytes(const std::filesystem::path& file, std::string& out);

// Reads every *.toml of dir once; the exact file set and every byte must match. out is sorted by name.
Result readVerifiedManifestDir(const PinSet& pins, const std::filesystem::path& dir, std::vector<VerifiedFile>& out);
Result readVerifiedBindings(const PinSet& pins, const std::filesystem::path& file, std::string& out);
Result verifyBindingsBytes(const PinSet& pins, std::string_view bytes);

// The launcher's [image]/[build] view of verified manifest bytes; files that disagree are an error.
ol::mapper::ManifestData manifestData(const std::vector<VerifiedFile>& files, std::string& err);

}  // namespace olp::integrity
