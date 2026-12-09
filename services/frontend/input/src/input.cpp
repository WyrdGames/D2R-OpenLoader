#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/frontend/input.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <system_error>

namespace openloader::frontend {

using D2RL::Input::ActionEvent;
using D2RL::Input::ActionEventKind;
using D2RL::Input::ActionHandle;
using D2RL::Input::ActionRegistration;
using D2RL::Input::ActionResult;
using D2RL::Input::Binding;
using D2RL::Input::BindingSlot;
using D2RL::Input::Key;
using D2RL::Input::Modifier;
using Result = D2RL::Input::Result;

// One registered input action.
// Field offsets of the reference record are noted for reference.
struct InputProvider::Record {
	core::OwnerKey owner;              // context, generation
	ActionHandle   handle = 0;
	uint64_t       order  = 0;
	std::string    pluginId;
	std::string    logicalId;
	std::string    displayName;
	std::string    category;
	Binding        defaultPrimary {};
	Binding        defaultSecondary {};
	Binding        primary {};
	Binding        secondary {};
	Binding        customPrimary {};
	Binding        customSecondary {};
	D2RL::Input::ActionCallback callback = nullptr;
	void*          userData = nullptr;
	uint8_t        state    = 0;       //0 staged, 1 active, 2 closing
	bool           primaryPressed   = false;
	bool           secondaryPressed = false;
	bool           hasCustomDefaults = false;
	uint32_t       inFlight = 0;
};

namespace {

constexpr uint8_t StateStaged  = 0;
constexpr uint8_t StateActive  = 1;
constexpr uint8_t StateClosing = 2;

constexpr uintmax_t SavedFileLimit = 1u << 20;

std::atomic<InputProvider*> g_instance {nullptr};

// TLS slot (reference naming the record whose callback runs on this
// thread, so a callback can unregister its own action without waiting on
// itself.
thread_local const void* t_currentRecord = nullptr;

bool IsLogicalIdChar(char c) noexcept {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '-' || c == '.' || c == '_';
}

bool IsValidLogicalId(const char* id) noexcept {
	if (id == nullptr || *id == '\0') {
		return false;
	}
	for (const char* p = id; *p != '\0'; ++p) {
		if (!IsLogicalIdChar(*p)) {
			return false;
		}
	}
	return true;
}

// Null fails; empty fails unless allowed; otherwise the text must
// convert from UTF-8.
bool IsValidText(const char* text, bool allowEmpty) noexcept {
	if (text == nullptr) {
		return false;
	}
	if (*text == '\0') {
		return allowEmpty;
	}
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0) > 1;
}

bool IsValidKey(uint32_t key) noexcept {
	if ((key >= 0x30 && key <= 0x39) || (key >= 0x41 && key <= 0x5a) || (key >= 0x60 && key <= 0x69) ||
	    (key >= 0x70 && key <= 0x87)) {
		return true;
	}
	switch (key) {
	case 0x00: case 0x08: case 0x09: case 0x0d: case 0x13: case 0x14:
	case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x2a:
	case 0x2c: case 0x2d: case 0x2e: case 0x2f:
	case 0x6a: case 0x6b: case 0x6d: case 0x6e: case 0x6f:
	case 0x91:
	case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf: case 0xc0:
	case 0xdb: case 0xdc: case 0xdd: case 0xde:
		return true;
	default:
		return false;
	}
}

// Modifier mask from the game key state: shift 1, control 2, alt 4.
uint32_t ModifierMask(InputGame& game) noexcept {
	uint32_t mask = 0;
	if (game.IsKeyDown(0x10)) {
		mask |= 1;
	}
	if (game.IsKeyDown(0x11)) {
		mask |= 2;
	}
	if (game.IsKeyDown(0x12)) {
		mask |= 4;
	}
	return mask;
}

bool ModifierMatches(Modifier modifier, uint32_t mask) noexcept {
	switch (modifier) {
	case Modifier::None:    return mask == 0;
	case Modifier::Shift:   return mask == 1;
	case Modifier::Control: return mask == 2;
	case Modifier::Alt:     return mask == 4;
	default:                return false;
	}
}

bool BindingMatches(const Binding& binding, uint32_t key, uint32_t mask) noexcept {
	return static_cast<uint32_t>(binding.key) == key && key != 0 && ModifierMatches(binding.modifier, mask);
}

// Release matches the key itself, or the modifier key of the binding.
bool ReleaseMatches(const Binding& binding, uint32_t key) noexcept {
	if (static_cast<uint32_t>(binding.key) == key) {
		return true;
	}
	return key >= 0x10 && key <= 0x12 && static_cast<uint32_t>(binding.modifier) == key - 0xf;
}

std::string SavedName(std::string_view pluginId, std::string_view logicalId) {
	std::string name;
	name.reserve(pluginId.size() + 1 + logicalId.size());
	name.append(pluginId).append("/").append(logicalId);
	return name;
}

// --- input-bindings.toml -------------------------------------------------

// Minimal TOML reader for the file the writer produces: tables, dotted and
// quoted keys, integers, booleans and basic strings.
class TomlReader {
public:
	struct Value {
		enum class Kind { Integer, Boolean, String } kind = Kind::Integer;
		int64_t     integer = 0;
		bool        boolean = false;
		std::string text;
	};
	using Handler = void (*)(void* user, const std::vector<std::string>& path, const Value& value);

	TomlReader(std::string_view text, Handler handler, void* user) : text_(text), handler_(handler), user_(user) {}

	bool Run(std::string& error) {
		size_t lineNumber = 0;
		size_t start      = 0;
		while (start <= text_.size()) {
			size_t end = text_.find('\n', start);
			if (end == std::string_view::npos) {
				end = text_.size();
			}
			++lineNumber;
			line_ = text_.substr(start, end - start);
			if (!line_.empty() && line_.back() == '\r') {
				line_.remove_suffix(1);
			}
			pos_ = 0;
			if (!Line(error)) {
				error = "line " + std::to_string(lineNumber) + ": " + error;
				return false;
			}
			if (end == text_.size()) {
				break;
			}
			start = end + 1;
		}
		return true;
	}

private:
	void SkipSpace() {
		while (pos_ < line_.size() && (line_[pos_] == ' ' || line_[pos_] == '\t')) {
			++pos_;
		}
	}
	bool AtEnd() {
		SkipSpace();
		return pos_ >= line_.size() || line_[pos_] == '#';
	}

	bool Line(std::string& error) {
		if (AtEnd()) {
			return true;
		}
		if (line_[pos_] == '[') {
			++pos_;
			std::vector<std::string> path;
			if (!KeyPath(path, error)) {
				return false;
			}
			SkipSpace();
			if (pos_ >= line_.size() || line_[pos_] != ']') {
				error = "expected ']'";
				return false;
			}
			++pos_;
			if (!AtEnd()) {
				error = "unexpected text after table header";
				return false;
			}
			table_ = std::move(path);
			return true;
		}
		std::vector<std::string> key;
		if (!KeyPath(key, error)) {
			return false;
		}
		SkipSpace();
		if (pos_ >= line_.size() || line_[pos_] != '=') {
			error = "expected '='";
			return false;
		}
		++pos_;
		SkipSpace();
		Value value;
		if (!ParseValue(value, error)) {
			return false;
		}
		if (!AtEnd()) {
			error = "unexpected text after value";
			return false;
		}
		std::vector<std::string> full = table_;
		full.insert(full.end(), key.begin(), key.end());
		handler_(user_, full, value);
		return true;
	}

	bool KeyPath(std::vector<std::string>& path, std::string& error) {
		for (;;) {
			SkipSpace();
			std::string part;
			if (pos_ < line_.size() && line_[pos_] == '"') {
				if (!BasicString(part, error)) {
					return false;
				}
			} else {
				const size_t begin = pos_;
				while (pos_ < line_.size()) {
					const char c = line_[pos_];
					if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
					      c == '-')) {
						break;
					}
					++pos_;
				}
				if (pos_ == begin) {
					error = "expected a key";
					return false;
				}
				part.assign(line_.substr(begin, pos_ - begin));
			}
			path.push_back(std::move(part));
			SkipSpace();
			if (pos_ < line_.size() && line_[pos_] == '.') {
				++pos_;
				continue;
			}
			return true;
		}
	}

	bool BasicString(std::string& out, std::string& error) {
		++pos_; // opening quote
		while (pos_ < line_.size()) {
			const char c = line_[pos_++];
			if (c == '"') {
				return true;
			}
			if (c != '\\') {
				out.push_back(c);
				continue;
			}
			if (pos_ >= line_.size()) {
				break;
			}
			const char e = line_[pos_++];
			switch (e) {
			case '\\': out.push_back('\\'); break;
			case '"':  out.push_back('"'); break;
			case 'n':  out.push_back('\n'); break;
			case 't':  out.push_back('\t'); break;
			case 'r':  out.push_back('\r'); break;
			case 'b':  out.push_back('\b'); break;
			case 'f':  out.push_back('\f'); break;
			default:
				error = "invalid escape sequence";
				return false;
			}
		}
		error = "unterminated string";
		return false;
	}

	bool ParseValue(Value& value, std::string& error) {
		if (pos_ >= line_.size()) {
			error = "expected a value";
			return false;
		}
		if (line_[pos_] == '"') {
			value.kind = Value::Kind::String;
			return BasicString(value.text, error);
		}
		if (line_.substr(pos_).starts_with("true")) {
			value.kind    = Value::Kind::Boolean;
			value.boolean = true;
			pos_ += 4;
			return true;
		}
		if (line_.substr(pos_).starts_with("false")) {
			value.kind = Value::Kind::Boolean;
			pos_ += 5;
			return true;
		}
		bool negative = false;
		if (line_[pos_] == '+' || line_[pos_] == '-') {
			negative = line_[pos_] == '-';
			++pos_;
		}
		const size_t begin = pos_;
		uint64_t     magnitude = 0;
		bool         overflow  = false;
		while (pos_ < line_.size() && ((line_[pos_] >= '0' && line_[pos_] <= '9') || line_[pos_] == '_')) {
			if (line_[pos_] != '_') {
				const uint64_t digit = static_cast<uint64_t>(line_[pos_] - '0');
				if (magnitude > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
					overflow = true;
				} else {
					magnitude = magnitude * 10 + digit;
				}
			}
			++pos_;
		}
		if (pos_ == begin) {
			error = "invalid value";
			return false;
		}
		if (overflow || magnitude > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
			error = "integer out of range";
			return false;
		}
		value.kind    = Value::Kind::Integer;
		value.integer = negative ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
		return true;
	}

	std::string_view         text_;
	std::string_view         line_;
	size_t                   pos_ = 0;
	std::vector<std::string> table_;
	Handler                  handler_;
	void*                    user_;
};

struct SavedFields {
	std::string name;
	uint32_t    values[8] {};
	bool        hasCustomDefaults = false;
};

// The reference loader reads every value through the settings map,
// which stores it as text: integers in decimal, booleans as true/false.
std::string ValueText(const TomlReader::Value& value) {
	switch (value.kind) {
	case TomlReader::Value::Kind::Integer: return std::to_string(value.integer);
	case TomlReader::Value::Kind::Boolean: return value.boolean ? "true" : "false";
	default: return value.text;
	}
}

// A binding field is set only from a non-empty run of decimal digits that
// fits in 32 bits; anything else leaves the field (and entry) untouched.
std::optional<uint32_t> ParseSavedUint(std::string_view text) noexcept {
	if (text.empty()) {
		return std::nullopt;
	}
	uint64_t value = 0;
	for (const char c : text) {
		if (c < '0' || c > '9') {
			return std::nullopt;
		}
		value = value * 10 + static_cast<uint64_t>(c - '0');
		if (value > std::numeric_limits<uint32_t>::max()) {
			return std::nullopt;
		}
	}
	return static_cast<uint32_t>(value);
}

SavedFields& SavedFieldsFor(std::vector<SavedFields>& list, std::string_view name) {
	auto it = std::find_if(list.begin(), list.end(), [&](const SavedFields& entry) { return entry.name == name; });
	if (it == list.end()) {
		list.push_back(SavedFields {.name = std::string(name)});
		return list.back();
	}
	return *it;
}

// One flattened setting of the saved file: the key is the dotted,
// lowercased path `bindings.<name>.<suffix>`; the name may itself contain dots.
void ApplySavedSetting(std::vector<SavedFields>& list, std::string key, const std::string& text) {
	for (char& c : key) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	constexpr std::string_view Prefix = "bindings.";
	if (!key.starts_with(Prefix)) {
		return;
	}
	static constexpr const char* Suffixes[8] = {
		".primary_key",        ".primary_modifier",        ".secondary_key",        ".secondary_modifier",
		".custom_primary_key", ".custom_primary_modifier", ".custom_secondary_key", ".custom_secondary_modifier",
	};
	for (size_t i = 0; i < 8; ++i) {
		const std::string_view suffix = Suffixes[i];
		if (key.size() <= Prefix.size() + suffix.size() || !key.ends_with(suffix)) {
			continue;
		}
		const auto value = ParseSavedUint(text);
		if (value) {
			const std::string_view name(key.data() + Prefix.size(), key.size() - Prefix.size() - suffix.size());
			SavedFieldsFor(list, name).values[i] = *value;
		}
		return;
	}
	constexpr std::string_view Flag = ".has_custom_defaults";
	if (key.size() > Prefix.size() + Flag.size() && key.ends_with(Flag)) {
		const std::string_view name(key.data() + Prefix.size(), key.size() - Prefix.size() - Flag.size());
		SavedFieldsFor(list, name).hasCustomDefaults = text == "true";
	}
}

void AppendEscaped(std::string& out, std::string_view text) {
	for (const char c : text) {
		if (c == '\\' || c == '"') {
			out.push_back('\\');
		}
		out.push_back(c);
	}
}

void AppendBinding(std::string& out, const char* prefix, const Binding& binding) {
	char line[160];
	std::snprintf(line, sizeof(line), "%s_key = %u\n%s_modifier = %u\n", prefix, static_cast<uint32_t>(binding.key),
	              prefix, static_cast<uint32_t>(binding.modifier));
	out.append(line);
}

} // namespace

bool IsValidInputBinding(const Binding& binding) noexcept {
	const auto key      = static_cast<uint32_t>(binding.key);
	const auto modifier = static_cast<uint32_t>(binding.modifier);
	if (!IsValidKey(key) || modifier >= 4) {
		return false;
	}
	return key != 0 || modifier == 0;
}

namespace {

Result __cdecl RegisterActionThunk(const D2RL::PluginContext* context, const ActionRegistration* registration,
                                   ActionHandle* action) noexcept {
	InputProvider* provider = InputProvider::Instance();
	return provider != nullptr ? provider->RegisterAction(context, registration, action) : Result::Unavailable;
}

Result __cdecl UnregisterActionThunk(const D2RL::PluginContext* context, ActionHandle action) noexcept {
	InputProvider* provider = InputProvider::Instance();
	return provider != nullptr ? provider->UnregisterAction(context, action) : Result::Unavailable;
}

Result __cdecl GetBindingThunk(const D2RL::PluginContext* context, ActionHandle action, BindingSlot slot,
                               Binding* binding) noexcept {
	InputProvider* provider = InputProvider::Instance();
	return provider != nullptr ? provider->GetBinding(context, action, slot, binding) : Result::Unavailable;
}

// The Input service table.
const D2RL::InputService Table {
	.serviceSize      = D2RL::InputServiceSize,
	.serviceVersion   = D2RL::InputService::AbiVersion,
	.registerAction   = RegisterActionThunk,
	.unregisterAction = UnregisterActionThunk,
	.getBinding       = GetBindingThunk,
};

} // namespace

InputProvider::InputProvider(InputGame& game) noexcept : game_(game) {}

InputProvider::~InputProvider() {
	Detach();
}

const void* InputProvider::Table() const noexcept {
	return &openloader::frontend::Table;
}

InputProvider* InputProvider::Instance() noexcept {
	return g_instance.load(std::memory_order_acquire);
}

void InputProvider::OnAttach() noexcept {
	g_instance.store(this, std::memory_order_release);
}

void InputProvider::OnDetach() noexcept {
	InputProvider* self = this;
	g_instance.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
}

// --- registration ---------------------------------------------------------

Result InputProvider::RegisterAction(const D2RL::PluginContext* context, const ActionRegistration* registration,
                                     ActionHandle* action) noexcept {
	if (context == nullptr || registration == nullptr || action == nullptr || context->pluginId == nullptr) {
		return Result::InvalidArgument;
	}
	if (*context->pluginId == '\0') {
		return Result::InvalidArgument;
	}
	*action = D2RL::Input::InvalidHandle;
	if (registration->structSize < D2RL::Input::ActionRegistrationRequiredSize) {
		return Result::InvalidArgument;
	}
	if (!IsValidLogicalId(registration->logicalId) || !IsValidText(registration->displayName, false) ||
	    !IsValidText(registration->category, true) || !IsValidInputBinding(registration->defaultPrimary) ||
	    !IsValidInputBinding(registration->defaultSecondary) || registration->callback == nullptr) {
		return Result::InvalidArgument;
	}
	if (registration->flags != 0) {
		return Result::Unsupported;
	}

	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	if (use.Snapshot().state != core::OwnerState::Loading) {
		return Result::Busy;
	}

	try {
		std::unique_lock lock(mutex_);
		LoadSavedLocked();
		const std::string_view pluginId  = context->pluginId;
		const std::string_view logicalId = registration->logicalId;
		for (const RecordPtr& existing : records_) {
			if (existing->state != StateClosing && existing->pluginId == pluginId && existing->logicalId == logicalId) {
				return Result::Conflict;
			}
		}

		auto record              = std::make_shared<Record>();
		record->owner            = use.Snapshot().key;
		record->handle           = handles_.Next();
		record->order            = nextOrder_++;
		record->pluginId         = pluginId;
		record->logicalId        = logicalId;
		record->displayName      = registration->displayName;
		record->category         = *registration->category != '\0' ? registration->category : "Extensions";
		record->defaultPrimary   = registration->defaultPrimary;
		record->defaultSecondary = registration->defaultSecondary;
		record->primary          = registration->defaultPrimary;
		record->secondary        = registration->defaultSecondary;
		record->callback         = registration->callback;
		record->userData         = registration->userData;
		if (const SavedEntry* saved = FindSavedLocked(SavedName(pluginId, logicalId))) {
			record->primary           = saved->primary;
			record->secondary         = saved->secondary;
			record->customPrimary     = saved->customPrimary;
			record->customSecondary   = saved->customSecondary;
			record->hasCustomDefaults = saved->hasCustomDefaults;
		}
		records_.push_back(record);
		*action = record->handle;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result InputProvider::UnregisterAction(const D2RL::PluginContext* context, ActionHandle action) noexcept {
	if (context == nullptr || action == D2RL::Input::InvalidHandle) {
		return Result::InvalidArgument;
	}
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::IncludeTeardown);
	if (!use) {
		return Result::OwnerInactive;
	}
	try {
		std::unique_lock lock(mutex_);
		const auto it = std::find_if(records_.begin(), records_.end(),
		                             [action](const RecordPtr& record) { return record->handle == action; });
		if (it == records_.end()) {
			return Result::NotFound;
		}
		RecordPtr record = *it;
		if (!(record->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		record->state            = StateClosing;
		record->primaryPressed   = false;
		record->secondaryPressed = false;
		records_.erase(it);
		WaitForCallbacksLocked(lock, record);
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

Result InputProvider::GetBinding(const D2RL::PluginContext* context, ActionHandle action, BindingSlot slot,
                                 Binding* binding) noexcept {
	if (static_cast<uint32_t>(slot) >= 2 || context == nullptr) {
		return Result::InvalidArgument;
	}
	if (action == D2RL::Input::InvalidHandle || binding == nullptr) {
		return Result::InvalidArgument;
	}
	*binding = Binding {};
	core::OwnerUse use = AcquireOwner(context, core::AcquirePolicy::Active);
	if (!use) {
		return Result::OwnerInactive;
	}
	try {
		std::lock_guard lock(mutex_);
		RecordPtr record = FindRecordLocked(action);
		if (record == nullptr) {
			return Result::NotFound;
		}
		if (!(record->owner == use.Snapshot().key)) {
			return Result::OwnerMismatch;
		}
		if (record->state == StateClosing) {
			return Result::OwnerInactive;
		}
		*binding = slot == BindingSlot::Primary ? record->primary : record->secondary;
		return Result::Success;
	} catch (...) {
		return Result::Unavailable;
	}
}

// --- owner lifecycle --------------------------------------------------------

bool InputProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const RecordPtr& record : records_) {
		if (record->owner == owner && record->state == StateStaged) {
			record->state = StateActive;
		}
	}
	return true;
}

void InputProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const RecordPtr& record : records_) {
		if (record->owner == owner) {
			record->state            = StateClosing;
			record->primaryPressed   = false;
			record->secondaryPressed = false;
		}
	}
}

void InputProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	try {
		std::unique_lock       lock(mutex_);
		std::vector<RecordPtr> removed;
		for (auto it = records_.begin(); it != records_.end();) {
			if ((*it)->owner == owner) {
				(*it)->state = StateClosing;
				removed.push_back(*it);
				it = records_.erase(it);
			} else {
				++it;
			}
		}
		for (const RecordPtr& record : removed) {
			WaitForCallbacksLocked(lock, record);
		}
	} catch (...) {
	}
}

// --- dispatch ---------------------------------------------------------------

bool InputProvider::DispatchKeyDown(uint32_t key) noexcept {
	try {
		const uint32_t         mask = ModifierMask(game_);
		std::vector<RecordPtr> snapshot;
		{
			std::lock_guard lock(mutex_);
			for (const RecordPtr& record : records_) {
				if (record->state == StateActive) {
					snapshot.push_back(record);
				}
			}
		}
		for (const RecordPtr& record : snapshot) {
			for (const bool secondary : {false, true}) {
				{
					std::lock_guard lock(mutex_);
					bool&          pressed = secondary ? record->secondaryPressed : record->primaryPressed;
					const Binding& binding = secondary ? record->secondary : record->primary;
					if (record->state != StateActive || pressed || !BindingMatches(binding, key, mask)) {
						continue;
					}
					pressed = true;
					++record->inFlight;
				}
				if (Invoke(record, secondary, ActionEventKind::Pressed) == ActionResult::Handled) {
					return true;
				}
			}
		}
		return false;
	} catch (...) {
		Log(core::LogLevel::Error, "Plugin input-action dispatch failed with an unexpected exception.");
		return false;
	}
}

void InputProvider::DispatchKeyUp(uint32_t key) noexcept {
	try {
		std::vector<RecordPtr> snapshot;
		{
			std::lock_guard lock(mutex_);
			for (const RecordPtr& record : records_) {
				if (record->state == StateActive) {
					snapshot.push_back(record);
				}
			}
		}
		for (const RecordPtr& record : snapshot) {
			for (const bool secondary : {false, true}) {
				{
					std::lock_guard lock(mutex_);
					bool&          pressed = secondary ? record->secondaryPressed : record->primaryPressed;
					const Binding& binding = secondary ? record->secondary : record->primary;
					if (record->state != StateActive || !pressed || !ReleaseMatches(binding, key)) {
						continue;
					}
					pressed = false;
					++record->inFlight;
				}
				(void)Invoke(record, secondary, ActionEventKind::Released);
			}
		}
	} catch (...) {
		Log(core::LogLevel::Error, "Plugin input-action release dispatch failed with an unexpected exception.");
	}
}

ActionResult InputProvider::Invoke(const RecordPtr& record, bool secondary, ActionEventKind kind) noexcept {
	core::OwnerUse use;
	core::Core*    core = AttachedCore();
	if (core != nullptr) {
		use = core->Owners().AcquirePublished(record->owner.context);
	}
	if (!use || use.Snapshot().key.generation != record->owner.generation) {
		FinishInvoke(record);
		return ActionResult::Ignored;
	}

	ActionEvent event {};
	event.structSize = D2RL::Input::ActionEventSize;
	event.flags      = 0;
	event.action     = record->handle;
	event.kind       = kind;
	event.reserved   = 0;
	{
		std::lock_guard lock(mutex_);
		event.binding = secondary ? record->secondary : record->primary;
	}

	const void* previous = t_currentRecord;
	t_currentRecord      = record.get();
	const ActionResult result = record->callback(record->owner.context, &event, record->userData);
	t_currentRecord      = previous;
	use.Release();

	ActionResult effective = result;
	if (static_cast<uint32_t>(result) > static_cast<uint32_t>(ActionResult::Handled)) {
		char line[512];
		std::snprintf(line, sizeof(line), "Input callback '%s/%s' returned an invalid result.", record->pluginId.c_str(),
		              record->logicalId.c_str());
		Log(core::LogLevel::Error, line);
		// The reference report reads "Plugin callback failed" / "An input
		// callback returned an invalid result."; the core's fault handler
		// takes a location instead.
		if (core != nullptr) {
			core->HandleRuntimeFault(record->owner.context,
			                         "input callback '" + record->pluginId + "/" + record->logicalId + "'");
		}
		effective = ActionResult::Ignored;
	}
	FinishInvoke(record);
	return effective;
}

void InputProvider::FinishInvoke(const RecordPtr& record) noexcept {
	{
		std::lock_guard lock(mutex_);
		if (record->inFlight > 0) {
			--record->inFlight;
		}
	}
	idle_.notify_all();
}

void InputProvider::WaitForCallbacksLocked(std::unique_lock<std::mutex>& lock, const RecordPtr& record) {
	if (t_currentRecord == record.get()) {
		return;
	}
	idle_.wait(lock, [&] { return record->inFlight == 0; });
}

InputProvider::RecordPtr InputProvider::FindRecordLocked(ActionHandle action) const {
	for (const RecordPtr& record : records_) {
		if (record->handle == action) {
			return record;
		}
	}
	return nullptr;
}

// --- host side ----------------------------------------------------------------

bool InputProvider::SetBinding(ActionHandle action, BindingSlot slot, const Binding& binding) noexcept {
	if (static_cast<uint32_t>(slot) >= 2 || !IsValidInputBinding(binding)) {
		return false;
	}
	std::lock_guard lock(mutex_);
	RecordPtr       record = FindRecordLocked(action);
	if (record == nullptr || record->state == StateClosing) {
		return false;
	}
	(slot == BindingSlot::Primary ? record->primary : record->secondary) = binding;
	return true;
}

std::optional<InputProvider::ActionInfo> InputProvider::FindAction(ActionHandle action) const {
	std::lock_guard lock(mutex_);
	RecordPtr       record = FindRecordLocked(action);
	if (record == nullptr) {
		return std::nullopt;
	}
	ActionInfo info;
	info.owner             = record->owner;
	info.pluginId          = record->pluginId;
	info.logicalId         = record->logicalId;
	info.displayName       = record->displayName;
	info.category          = record->category;
	info.defaultPrimary    = record->defaultPrimary;
	info.defaultSecondary  = record->defaultSecondary;
	info.primary           = record->primary;
	info.secondary         = record->secondary;
	info.customPrimary     = record->customPrimary;
	info.customSecondary   = record->customSecondary;
	info.hasCustomDefaults = record->hasCustomDefaults;
	info.state             = record->state;
	info.primaryPressed    = record->primaryPressed;
	info.secondaryPressed  = record->secondaryPressed;
	return info;
}

size_t InputProvider::ActionCount(const core::OwnerKey& owner) const {
	std::lock_guard lock(mutex_);
	return static_cast<size_t>(std::count_if(records_.begin(), records_.end(),
	                                         [&](const RecordPtr& record) { return record->owner == owner; }));
}

size_t InputProvider::ActionCount() const {
	std::lock_guard lock(mutex_);
	return records_.size();
}

// --- saved bindings -----------------------------------------------------------

const InputProvider::SavedEntry* InputProvider::FindSavedLocked(std::string_view name) const {
	for (const SavedEntry& entry : saved_) {
		if (entry.name == name) {
			return &entry;
		}
	}
	return nullptr;
}

// Reads the file once per process.
void InputProvider::LoadSavedLocked() {
	if (savedLoaded_) {
		return;
	}
	savedLoaded_ = true;

	const std::filesystem::path path = game_.BindingsFile();
	if (path.empty()) {
		return;
	}
	std::error_code ec;
	if (!std::filesystem::is_regular_file(path, ec)) {
		return;
	}
	std::string error;
	std::string text;
	const uintmax_t size = std::filesystem::file_size(path, ec);
	if (ec) {
		error = ec.message();
	} else if (size > SavedFileLimit) {
		error = "the file is larger than 1 MiB";
	} else {
		std::ifstream in(path, std::ios::binary);
		std::ostringstream buffer;
		buffer << in.rdbuf();
		if (!in && !in.eof()) {
			error = "the file could not be read";
		}
		text = buffer.str();
	}

	std::vector<SavedFields> fields;
	if (error.empty()) {
		TomlReader reader(
			text,
			[](void* user, const std::vector<std::string>& keyPath, const TomlReader::Value& value) {
				std::string key;
				for (size_t i = 0; i < keyPath.size(); ++i) {
					if (i != 0) {
						key.push_back('.');
					}
					key += keyPath[i];
				}
				ApplySavedSetting(*static_cast<std::vector<SavedFields>*>(user), std::move(key), ValueText(value));
			},
			&fields);
		reader.Run(error);
	}
	if (!error.empty()) {
		Log(core::LogLevel::Error, "Could not read saved plugin input bindings: " + error);
		return;
	}

	for (const SavedFields& source : fields) {
		SavedEntry entry;
		entry.name              = source.name;
		entry.primary           = {static_cast<Key>(source.values[0]), static_cast<Modifier>(source.values[1])};
		entry.secondary         = {static_cast<Key>(source.values[2]), static_cast<Modifier>(source.values[3])};
		entry.customPrimary     = {static_cast<Key>(source.values[4]), static_cast<Modifier>(source.values[5])};
		entry.customSecondary   = {static_cast<Key>(source.values[6]), static_cast<Modifier>(source.values[7])};
		entry.hasCustomDefaults = source.hasCustomDefaults;
		if (!IsValidInputBinding(entry.primary)) {
			entry.primary = {};
		}
		if (!IsValidInputBinding(entry.secondary)) {
			entry.secondary = {};
		}
		if (!IsValidInputBinding(entry.customPrimary) || !IsValidInputBinding(entry.customSecondary)) {
			entry.customPrimary     = {};
			entry.customSecondary   = {};
			entry.hasCustomDefaults = false;
		}
		saved_.push_back(std::move(entry));
	}
}

bool InputProvider::SaveBindings() noexcept {
	try {
		std::string                 content;
		const std::filesystem::path path = game_.BindingsFile();
		{
			std::lock_guard lock(mutex_);
			LoadSavedLocked();
			if (path.empty()) {
				return false;
			}
			for (const RecordPtr& record : records_) {
				if (record->state != StateActive) {
					continue;
				}
				const std::string name = SavedName(record->pluginId, record->logicalId);
				auto it = std::find_if(saved_.begin(), saved_.end(), [&](const SavedEntry& e) { return e.name == name; });
				if (it == saved_.end()) {
					saved_.push_back(SavedEntry {.name = name});
					it = saved_.end() - 1;
				}
				it->primary           = record->primary;
				it->secondary         = record->secondary;
				it->customPrimary     = record->customPrimary;
				it->customSecondary   = record->customSecondary;
				it->hasCustomDefaults = record->hasCustomDefaults;
			}

			std::vector<const SavedEntry*> sorted;
			for (const SavedEntry& entry : saved_) {
				sorted.push_back(&entry);
			}
			std::sort(sorted.begin(), sorted.end(),
			          [](const SavedEntry* a, const SavedEntry* b) { return a->name < b->name; });

			content = "schema_version = 1\n";
			for (const SavedEntry* entry : sorted) {
				content += "\n[bindings.\"";
				AppendEscaped(content, entry->name);
				content += "\"]\n";
				AppendBinding(content, "primary", entry->primary);
				AppendBinding(content, "secondary", entry->secondary);
				content += "has_custom_defaults = ";
				content += entry->hasCustomDefaults ? "true\n" : "false\n";
				AppendBinding(content, "custom_primary", entry->customPrimary);
				AppendBinding(content, "custom_secondary", entry->customSecondary);
			}
		}

		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		std::filesystem::path temporary = path;
		temporary += L".tmp";
		bool written = false;
		{
			std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
			if (out) {
				out.write(content.data(), static_cast<std::streamsize>(content.size()));
				out.flush();
				written = static_cast<bool>(out);
			}
		}
		if (!written) {
			Log(core::LogLevel::Error, "Could not write the temporary plugin input-bindings file.");
			return false;
		}
		if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
			Log(core::LogLevel::Error, "Could not replace the plugin input-bindings file.");
			return false;
		}
		return true;
	} catch (...) {
		return false;
	}
}

}
