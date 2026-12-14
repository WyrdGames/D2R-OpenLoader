#include "internal.h"
#include "json.h"
#include "memory.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

// Startup JSON memory patches: recipe files under the patches directories of
// the active mod and of the game folder, applied once at startup. These
// writes have no plugin owner and no range record.

namespace openloader::patching {
namespace {

constexpr uint64_t MaxOperationBytes   = 1U * 1024U * 1024U;
constexpr uint64_t MaxFingerprintBytes = 1U * 1024U * 1024U;
constexpr char     FingerprintPrefix[] = "D2RL-MEMORY-PATCH-EFFECTIVE-WRITES-V1";  // hashed with its terminating zero

struct PatchOperation {
	std::string          op;
	uint64_t             rva = 0;
	std::vector<uint8_t> expected;  // empty: no safety check
	std::vector<uint8_t> bytes;
};

struct Recipe {
	std::string                 name;
	std::string                 description;
	bool                        hasMultiplayer      = false;
	bool                        multiplayerFallback = false;
	std::string                 multiplayerId;
	MultiplayerRole             role = MultiplayerRole::Shared;
	std::vector<PatchOperation> operations;
};

// Thrown by the field readers; caught per recipe.
struct RecipeError {
	std::string message;
};

[[noreturn]] void Throw(std::string message) {
	throw RecipeError{std::move(message)};
}

int HexDigit(char c) noexcept {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

bool ParseUnsigned(std::string_view text, uint64_t& value) {
	if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
		text.remove_prefix(2);
		value = 0;
		for (const char c : text) {
			const int d = HexDigit(c);
			if (d < 0 || value > (UINT64_MAX >> 4)) return false;
			value = (value << 4) | static_cast<uint64_t>(d);
		}
		return true;
	}
	return json::NumberToU64(text, value);
}

// A JSON number, or a decimal or 0x-prefixed hexadecimal string.
bool ReadNumber(const json::Value& object, const char* field, uint64_t& value, bool required) {
	const json::Value* item = object.Find(field);
	if (item == nullptr || item->type == json::Type::Null) {
		if (required) Throw(std::string("Missing numeric field '") + field + "'.");
		return false;
	}
	if (!item->IsNumber() && !item->IsString()) Throw(std::string("Field '") + field + "' must be a number or integer string.");
	if (!ParseUnsigned(item->text, value)) Throw(std::string("Field '") + field + "' is not a valid integer string.");
	return true;
}

bool IsByteSeparator(char c) noexcept {
	return c == ' ' || c == ',' || (c >= '\t' && c <= '\r');
}

// Hex string ("8B 05", "8b05", "0x8B,0x05") or an array of byte numbers.
bool ReadByteField(const json::Value& object, const char* field, std::vector<uint8_t>& out, bool required) {
	out.clear();
	const json::Value* item = object.Find(field);
	if (item == nullptr || item->type == json::Type::Null) {
		if (required) Throw(std::string("Missing byte field '") + field + "'.");
		return false;
	}
	if (item->IsArray()) {
		for (const json::Value& element : item->items) {
			uint64_t value = 0;
			if (!element.IsNumber() || !json::NumberToU64(element.text, value)) Throw(std::string("Field '") + field + "' must contain only bytes.");
			if (value > 0xFF) Throw(std::string("Field '") + field + "' contains a byte larger than 0xFF.");
			out.push_back(static_cast<uint8_t>(value));
		}
	}
	else if (item->IsString()) {
		const std::string_view text   = item->text;
		const auto             invalid = [field] { Throw(std::string("Field '") + field + "' is not valid hex bytes."); };
		for (size_t pos = 0; pos < text.size();) {
			if (IsByteSeparator(text[pos])) {
				++pos;
				continue;
			}
			size_t end = pos;
			while (end < text.size() && !IsByteSeparator(text[end])) ++end;
			std::string_view token = text.substr(pos, end - pos);
			pos                    = end;
			const bool prefixed    = token.size() > 2 && token[0] == '0' && (token[1] == 'x' || token[1] == 'X');
			if (token.size() <= 2 || prefixed) {
				if (prefixed) token.remove_prefix(2);
				if (token.empty() || token.size() > 2) invalid();
				int value = 0;
				for (const char c : token) {
					const int d = HexDigit(c);
					if (d < 0) invalid();
					value = value * 16 + d;
				}
				out.push_back(static_cast<uint8_t>(value));
				continue;
			}
			if (token.size() % 2 != 0) invalid();
			for (size_t i = 0; i < token.size(); i += 2) {
				const int hi = HexDigit(token[i]);
				const int lo = HexDigit(token[i + 1]);
				if (hi < 0 || lo < 0) invalid();
				out.push_back(static_cast<uint8_t>(hi * 16 + lo));
			}
		}
	}
	else {
		Throw(std::string("Field '") + field + "' must be a hex string or byte array.");
	}
	if (out.empty()) Throw(std::string("Field '") + field + "' must not be empty.");
	return true;
}

std::string ReadOptionalString(const json::Value& object, const char* field) {
	const json::Value* item = object.Find(field);
	if (item == nullptr || item->type == json::Type::Null) return {};
	if (!item->IsString()) Throw(std::string("Field '") + field + "' must be a string.");
	return item->text;
}

std::string NormalizeOp(std::string op) {
	std::replace(op.begin(), op.end(), '_', '-');
	return op;
}

PatchOperation ParseOperation(const json::Value& entry) {
	if (!entry.IsObject()) Throw("Patch entry must be an object.");
	const json::Value* opField = entry.Find("op");
	if (opField == nullptr) opField = entry.Find("type");
	if (opField == nullptr || !opField->IsString() || opField->text.empty()) Throw("Patch entry requires 'op'.");

	PatchOperation op;
	op.op = NormalizeOp(opField->text);
	ReadNumber(entry, "rva", op.rva, true);
	ReadByteField(entry, "expected", op.expected, false);

	if (op.op == "bytes") {
		ReadByteField(entry, "bytes", op.bytes, true);
		if (op.bytes.size() > MaxOperationBytes) Throw("Byte patch is too large.");
	}
	else if (op.op == "nop") {
		uint64_t size = 0;
		ReadNumber(entry, "size", size, true);
		if (size > MaxOperationBytes) Throw("NOP patch is too large.");
		if (size == 0) Throw("Patch byte size mismatch.");
		op.bytes.assign(static_cast<size_t>(size), 0x90);
	}
	else if (op.op == "fill") {
		uint64_t value = 0;
		uint64_t size  = 0;
		ReadNumber(entry, "value", value, true);
		ReadNumber(entry, "size", size, true);
		if (value > 0xFF || size == 0 || size > MaxOperationBytes) Throw("Fill patch value or size is out of range.");
		op.bytes.assign(static_cast<size_t>(size), static_cast<uint8_t>(value));
	}
	else if (op.op == "write-u8" || op.op == "write-u16" || op.op == "write-u32" || op.op == "write-u64") {
		const uint32_t width = op.op == "write-u8" ? 1 : op.op == "write-u16" ? 2 : op.op == "write-u32" ? 4 : 8;
		uint64_t       value = 0;
		ReadNumber(entry, "value", value, true);
		if (width < 8 && value >> (8 * width) != 0) Throw("Patch value is out of range for '" + op.op + "'.");
		for (uint32_t i = 0; i < width; ++i) op.bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
	}
	else if (op.op == "jmp-rel32" || op.op == "call-rel32") {
		uint64_t target = 0;
		uint64_t size   = 5;
		ReadNumber(entry, "targetRva", target, true);
		ReadNumber(entry, "size", size, false);
		if (size < 5) Throw("rel32 patch size must be at least 5 bytes.");
		if (size > MaxOperationBytes) Throw("rel32 patch is too large.");
		const int64_t rel = static_cast<int64_t>(target) - static_cast<int64_t>(op.rva + 5);
		if (op.rva > UINT64_MAX - 5 || rel < INT32_MIN || rel > INT32_MAX) Throw("rel32 target is out of range.");
		op.bytes.assign(static_cast<size_t>(size), 0x90);
		op.bytes[0]      = op.op == "jmp-rel32" ? 0xE9 : 0xE8;
		const auto rel32 = static_cast<int32_t>(rel);
		std::memcpy(op.bytes.data() + 1, &rel32, 4);
	}
	else {
		Throw("Unknown patch operation '" + opField->text + "'.");
	}
	if (!op.expected.empty() && op.expected.size() != op.bytes.size()) Throw("Patch byte size mismatch.");
	return op;
}

void ReadMultiplayer(const json::Value& root, Recipe& recipe) {
	const json::Value* d2rl = root.Find("d2rl");
	if (d2rl == nullptr || !d2rl->IsObject()) return;
	const json::Value* multiplayer = d2rl->Find("multiplayer");
	if (multiplayer == nullptr) return;
	recipe.hasMultiplayer = true;
	auto fallback         = [&recipe] {
        recipe.multiplayerFallback = true;
        recipe.multiplayerId.clear();
        recipe.role = MultiplayerRole::Shared;
	};
	if (!multiplayer->IsObject()) return fallback();
	const json::Value* id   = multiplayer->Find("id");
	const json::Value* role = multiplayer->Find("role");
	if (id == nullptr || !id->IsString() || id->text.empty()) return fallback();
	recipe.multiplayerId = id->text;
	if (role == nullptr) return;
	if (!role->IsString()) return fallback();
	if (role->text == "shared") recipe.role = MultiplayerRole::Shared;
	else if (role->text == "host") recipe.role = MultiplayerRole::Host;
	else if (role->text == "client") recipe.role = MultiplayerRole::Client;
	else fallback();
}

Recipe ParseRecipe(std::string_view text) {
	json::Value root;
	std::string error;
	if (!json::Parse(text, root, error)) Throw("Invalid JSON: " + error);
	if (!root.IsObject()) Throw("Patch recipe root must be an object.");
	uint64_t version = 0;
	const json::Value* versionField = root.Find("version");
	if (versionField == nullptr || !versionField->IsNumber() || !json::NumberToU64(versionField->text, version) || version != 1) {
		Throw("Unsupported patch recipe version.");
	}
	const json::Value* patches = root.Find("patches");
	if (patches == nullptr || !patches->IsArray()) Throw("Patch recipe requires a `patches` array.");

	Recipe recipe;
	recipe.name        = ReadOptionalString(root, "name");
	recipe.description = ReadOptionalString(root, "description");
	ReadMultiplayer(root, recipe);
	for (size_t i = 0; i < patches->items.size(); ++i) {
		try {
			recipe.operations.push_back(ParseOperation(patches->items[i]));
		}
		catch (const RecipeError& failure) {
			Throw("Patch " + std::to_string(i) + " failed: " + failure.message);
		}
	}
	return recipe;
}

class Sha256 {
public:
	Sha256() {
		if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) algorithm_ = nullptr;
		if (algorithm_ != nullptr && BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) != 0) hash_ = nullptr;
	}
	~Sha256() {
		if (hash_ != nullptr) BCryptDestroyHash(hash_);
		if (algorithm_ != nullptr) BCryptCloseAlgorithmProvider(algorithm_, 0);
	}
	Sha256(const Sha256&)            = delete;
	Sha256& operator=(const Sha256&) = delete;

	bool Update(const void* data, size_t size) {
		ok_ = ok_ && hash_ != nullptr && BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0) == 0;
		return ok_;
	}
	bool Finish(std::array<uint8_t, 32>& digest) {
		return ok_ && hash_ != nullptr && BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
	}

private:
	BCRYPT_ALG_HANDLE  algorithm_ = nullptr;
	BCRYPT_HASH_HANDLE hash_      = nullptr;
	bool               ok_        = true;
};

std::string ReadFile(const std::filesystem::path& path, bool& ok) {
	std::ifstream stream(path, std::ios::binary);
	ok = static_cast<bool>(stream);
	if (!ok) return {};
	std::ostringstream buffer;
	buffer << stream.rdbuf();
	ok = !stream.bad();
	return buffer.str();
}

bool HasJsonExtension(const std::filesystem::path& path) {
	std::wstring extension = path.extension().wstring();
	std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
	return extension == L".json";
}

std::vector<std::filesystem::path> CollectRecipeFiles(const std::filesystem::path& directory) {
	std::vector<std::filesystem::path> files;
	std::error_code                    error;
	if (!std::filesystem::is_directory(directory, error)) return files;
	for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
		std::error_code typeError;
		if (it->is_regular_file(typeError) && HasJsonExtension(it->path())) files.push_back(it->path());
	}
	std::sort(files.begin(), files.end());
	return files;
}

}

bool FingerprintEffectiveWrites(const std::vector<std::pair<uint64_t, std::vector<uint8_t>>>& writes, std::array<uint8_t, 32>& digest,
                                std::string* error) {
	digest.fill(0);
	const auto fail = [error] {
		if (error != nullptr) *error = "The effective memory writes could not be fingerprinted safely.";
		return false;
	};
	try {
		std::map<uint64_t, uint8_t> effective;
		for (const auto& [rva, bytes] : writes) {
			if (bytes.size() > MaxOperationBytes) return fail();
			if (!bytes.empty() && rva > UINT64_MAX - (bytes.size() - 1)) return fail();
			for (size_t i = 0; i < bytes.size(); ++i) {
				effective[rva + i] = bytes[i];
				if (effective.size() > MaxFingerprintBytes) return fail();
			}
		}
		Sha256 hash;
		hash.Update(FingerprintPrefix, sizeof(FingerprintPrefix));
		const auto count = static_cast<uint32_t>(effective.size());
		uint8_t    countBytes[4];
		for (int i = 0; i < 4; ++i) countBytes[i] = static_cast<uint8_t>(count >> (8 * i));
		hash.Update(countBytes, sizeof(countBytes));
		for (const auto& [rva, value] : effective) {
			uint8_t entry[9];
			for (int i = 0; i < 8; ++i) entry[i] = static_cast<uint8_t>(rva >> (8 * i));
			entry[8] = value;
			hash.Update(entry, sizeof(entry));
		}
		if (!hash.Finish(digest)) return fail();
		return true;
	}
	catch (...) {
		return fail();
	}
}

bool ApplyMemoryPatchRecipe(std::string_view text, const GameImage& image, MemoryPatchFileResult* result) {
	auto fail = [result](std::string message) {
		if (result != nullptr) {
			result->status = MemoryPatchFileStatus::Failed;
			result->error  = std::move(message);
		}
		return false;
	};
	if (text.empty()) return fail("recipe text was empty.");
	Recipe recipe;
	try {
		recipe = ParseRecipe(text);
	}
	catch (const RecipeError& failure) {
		return fail(failure.message);
	}
	catch (...) {
		return fail("unexpected exception.");
	}

	if (result != nullptr) {
		result->name                = recipe.name;
		result->description         = recipe.description;
		result->hasMultiplayer      = recipe.hasMultiplayer;
		result->multiplayerFallback = recipe.multiplayerFallback;
		result->multiplayerId       = recipe.multiplayerId;
		result->role                = recipe.role;
		result->operationCount      = static_cast<uint32_t>(recipe.operations.size());
		result->operationsApplied   = 0;
		std::vector<std::pair<uint64_t, std::vector<uint8_t>>> writes;
		writes.reserve(recipe.operations.size());
		for (const PatchOperation& op : recipe.operations) writes.emplace_back(op.rva, op.bytes);
		result->fingerprintValid = FingerprintEffectiveWrites(writes, result->fingerprint, &result->fingerprintError);
	}

	for (size_t i = 0; i < recipe.operations.size(); ++i) {
		const PatchOperation& op = recipe.operations[i];
		const std::string     prefix = "Patch " + std::to_string(i) + " failed: ";
		if (!detail::RangeInImage(image, op.rva, op.bytes.size())) return fail(prefix + "Patch RVA is outside the addressable image.");
		uint8_t* const address = image.base + op.rva;
		if (!op.expected.empty()) {
			std::vector<uint8_t> live(op.expected.size());
			if (!memory::ReadBytes(address, live.data(), live.size()) || live != op.expected) {
				return fail(prefix + "Expected bytes did not match the loaded image.");
			}
		}
		if (!memory::WriteProtectedBytes(address, op.bytes.data(), op.bytes.size())) return fail(prefix + "Patch write failed.");
		if (result != nullptr) ++result->operationsApplied;
	}
	if (result != nullptr) {
		result->status = MemoryPatchFileStatus::Applied;
		result->error.clear();
	}
	return true;
}

void ScanMemoryPatchDirectory(const std::filesystem::path& directory, bool enabled, std::string_view disabledReason, const GameImage& image,
                              std::vector<MemoryPatchFileResult>& results) {
	for (const std::filesystem::path& file : CollectRecipeFiles(directory)) {
		MemoryPatchFileResult result;
		result.path = file;
		if (!enabled) {
			result.status = MemoryPatchFileStatus::Disabled;
			result.error  = std::string(disabledReason);
			results.push_back(std::move(result));
			continue;
		}
		try {
			bool              ok   = false;
			const std::string text = ReadFile(file, ok);
			if (!ok) {
				result.status = MemoryPatchFileStatus::Failed;
				result.error  = "unable to read patch file.";
			}
			else {
				ApplyMemoryPatchRecipe(text, image, &result);
			}
		}
		catch (...) {
			result.status = MemoryPatchFileStatus::Failed;
			result.error  = "unexpected exception.";
		}
		results.push_back(std::move(result));
	}
}

void ApplyStartupMemoryPatches(const std::filesystem::path& gameDirectory, std::string_view activeMod, bool allowModExtensions,
                               bool allowGlobalExtensions, const GameImage& image, std::vector<MemoryPatchFileResult>& results) {
	if (!activeMod.empty()) {
		const auto modDirectory = gameDirectory / "mods" / std::filesystem::path(std::u8string(activeMod.begin(), activeMod.end())) / "d2rloader" / "patches";
		ScanMemoryPatchDirectory(modDirectory, allowModExtensions, "allow_mod_extensions is disabled", image, results);
	}
	ScanMemoryPatchDirectory(gameDirectory / "d2rloader" / "patches", allowGlobalExtensions, "allow_global_extensions is disabled", image, results);
}

SharedPatchFingerprints CollectSharedPatchFingerprints(const std::vector<MemoryPatchFileResult>& results) {
	SharedPatchFingerprints shared;
	for (const MemoryPatchFileResult& result : results) {
		if (result.status == MemoryPatchFileStatus::Disabled || result.role != MultiplayerRole::Shared) continue;
		if (result.status == MemoryPatchFileStatus::Failed) {
			shared.complete = false;
			continue;
		}
		if (!result.fingerprintValid) {
			shared.complete = false;
			continue;
		}
		shared.digests.push_back(result.fingerprint);
	}
	return shared;
}

}
