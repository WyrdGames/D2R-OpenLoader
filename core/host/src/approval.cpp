#include <openloader/core/approval.h>
#include <openloader/core/config.h>

#include <fstream>

namespace openloader::core {

namespace {

bool IsHex64(const std::string& text) {
	if (text.size() != 64) return false;
	for (const char c : text) {
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
	}
	return true;
}

} // namespace

ApprovalFile LoadApprovalFile(const std::filesystem::path& path) {
	ApprovalFile file;
	std::error_code ec;
	if (!std::filesystem::exists(path, ec) || ec) {
		file.present = false;
		file.parsed = true;
		return file;
	}
	file.present = true;

	const auto doc = ConfigDocument::ReadFile(path);
	if (!doc.ok()) {
		file.parsed = false;
		file.error = doc.error();
		return file;
	}

	const auto keys = doc.Keys("approved");
	if (keys.status == ConfigStatus::Missing) {
		file.parsed = false;
		file.error = "[approved] table is required";
		return file;
	}
	if (keys.status == ConfigStatus::WrongType) {
		file.parsed = false;
		file.error = "[approved] must be a table";
		return file;
	}

	file.parsed = true;
	for (const auto& key : keys.value) {
		if (!IsHex64(key)) {
			continue;
		}
		const auto label = doc.GetString("approved", key);
		file.entries[key] = label.ok() ? label.value : "";
	}
	return file;
}

bool IsApproved(const ApprovalFile& file, const std::string& sha256Hex) {
	if (!file.present) return true;
	if (!file.parsed) return false;
	return file.entries.contains(sha256Hex);
}

} // namespace openloader::core
