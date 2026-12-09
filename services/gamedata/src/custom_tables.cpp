#include <openloader/gamedata/custom_tables.h>

#include <openloader/core/core.h>
#include <openloader/gamedata/gamedata.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace openloader::gamedata {

namespace CT = D2RL::CustomTables;

namespace {

constexpr uint32_t MaxColumns          = 349;      // registerTable: columnCount < 0x15e
constexpr uint32_t MaxRowSize          = 0x100000; // 1 MiB
constexpr uint32_t MaxColumnStride     = 0x1000;
constexpr size_t   MaxTablesPerOwner   = 64;       //> 0x3f existing
constexpr size_t   MaxTables           = 256;      //> 0xff0 bytes of 16-byte entries
constexpr size_t   MaxNameLength       = 64;
constexpr size_t   MaxPluginIdLength   = 127;
constexpr uint64_t MaxSnapshotBytes    = 0x20000000; // callback and validator

std::string Format(const char* format, ...) {
	char    buffer[1024];
	va_list args;
	va_start(args, format);
	const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
	va_end(args);
	return written < 0 ? std::string() : std::string(buffer);
}

// A name or plugin id starts with a lowercase letter or digit.
bool IsSegmentStart(char c) noexcept {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z');
}

// Lowercase letters, digits, '-', '.' and '_'.
bool IsSegmentChar(char c) noexcept {
	return IsSegmentStart(c) || c == '-' || c == '.' || c == '_';
}

// name and plugin-id rule: start character, allowed characters,
// 1..maxLength characters.
bool ValidSegment(const char* text, size_t maxLength, std::string& out) {
	if (text == nullptr || !IsSegmentStart(text[0])) {
		return false;
	}
	size_t length = 0;
	for (; length < maxLength && text[length] != '\0'; ++length) {
		if (!IsSegmentChar(text[length])) {
			return false;
		}
	}
	if (length == 0 || text[length] != '\0') {
		return false;
	}
	out.assign(text, length);
	return true;
}

bool IsPrintable(char c) noexcept {
	return static_cast<unsigned char>(c - 0x20) <= 0x5e;
}

char Lower(char c) noexcept {
	return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 0x20) : c;
}

bool EqualNoCase(std::string_view a, std::string_view b) noexcept {
	if (a.size() != b.size()) {
		return false;
	}
	for (size_t i = 0; i < a.size(); ++i) {
		if (Lower(a[i]) != Lower(b[i])) {
			return false;
		}
	}
	return true;
}

uint32_t ColumnSize(const CustomTableColumn& column) noexcept {
	switch (column.type) {
	case CT::ColumnType::Ascii: return column.length;
	case CT::ColumnType::Byte: return 1;
	case CT::ColumnType::Word: return 2;
	case CT::ColumnType::Dword: return 4;
	}
	return 0;
}

// Copies and validates the column array.
CT::Result CopyColumns(const CT::TableRegistration& registration, std::vector<CustomTableColumn>& columns) {
	struct Range {
		uint64_t begin;
		uint64_t end;
	};
	std::vector<Range> ranges;
	columns.reserve(registration.columnCount);
	const auto* base = reinterpret_cast<const uint8_t*>(registration.columns);
	for (uint32_t i = 0; i < registration.columnCount; ++i) {
		const auto* column = reinterpret_cast<const CT::ColumnDefinition*>(base + static_cast<size_t>(i) * registration.columnStride);
		if (column->structSize < CT::ColumnDefinitionRequiredSize || column->structSize > registration.columnStride
		    || column->name == nullptr) {
			return CT::Result::InvalidArgument;
		}
		if (column->reserved != 0 || column->flags != 0) {
			return CT::Result::Unsupported;
		}
		size_t length = 0;
		while (length < MaxNameLength && column->name[length] != '\0') {
			if (!IsPrintable(column->name[length])) {
				return CT::Result::InvalidArgument;
			}
			++length;
		}
		if (length == 0 || column->name[length] != '\0') {
			return CT::Result::InvalidArgument;
		}
		const std::string_view name(column->name, length);
		for (const auto& existing : columns) {
			if (EqualNoCase(existing.name, name)) {
				return CT::Result::Conflict;
			}
		}
		uint32_t size = 0;
		switch (column->type) {
		case CT::ColumnType::Ascii:
			if (column->length < 2) {
				return CT::Result::Unsupported;
			}
			size = column->length;
			break;
		case CT::ColumnType::Byte: size = 1; break;
		case CT::ColumnType::Word: size = 2; break;
		case CT::ColumnType::Dword: size = 4; break;
		default: return CT::Result::Unsupported;
		}
		if (column->type != CT::ColumnType::Ascii && column->length != 0) {
			return CT::Result::Unsupported;
		}
		if (size > registration.rowSize || column->offset > registration.rowSize - size) {
			return CT::Result::InvalidArgument;
		}
		const uint64_t begin = column->offset;
		const uint64_t end   = begin + size;
		for (const auto& range : ranges) {
			if (begin < range.end && range.begin < end) {
				return CT::Result::Conflict;
			}
		}
		ranges.push_back({begin, end});
		columns.push_back({std::string(name), column->type, column->offset, column->length});
	}
	return CT::Result::Success;
}

bool ParseUnsigned(std::string_view cell, uint64_t max, uint64_t& value) noexcept {
	value = 0;
	for (const char c : cell) {
		if (c < '0' || c > '9') {
			return false;
		}
		const uint64_t digit = static_cast<uint64_t>(c - '0');
		if (value > (max - digit) / 10) {
			return false;
		}
		value = value * 10 + digit;
	}
	return true;
}

const char* BankLabel(CT::TableBank bank) noexcept {
	return bank == CT::TableBank::Base ? "Base" : "RotW";
}

CustomTableProvider* Provider() noexcept {
	GameDataServices* services = GameDataServices::Current();
	return services != nullptr ? &services->CustomTables() : nullptr;
}

CT::Result __cdecl RegisterTableEntry(const D2RL::PluginContext* context, const CT::TableRegistration* registration,
                                      CT::TableHandle* handle) noexcept {
	CustomTableProvider* provider = Provider();
	return provider != nullptr ? provider->RegisterTable(context, registration, handle) : CT::Result::Unavailable;
}

CT::Result __cdecl UnregisterTableEntry(const D2RL::PluginContext* context, CT::TableHandle handle) noexcept {
	CustomTableProvider* provider = Provider();
	return provider != nullptr ? provider->UnregisterTable(context, handle) : CT::Result::Unavailable;
}

CT::Result __cdecl GetTableInfoEntry(const D2RL::PluginContext* context, CT::TableHandle handle, CT::TableBank bank,
                                     CT::TableInfo* info) noexcept {
	CustomTableProvider* provider = Provider();
	return provider != nullptr ? provider->GetTableInfo(context, handle, bank, info) : CT::Result::Unavailable;
}

CT::Result __cdecl CopyRowsEntry(const D2RL::PluginContext* context, CT::TableHandle handle, CT::TableBank bank,
                                 uint64_t expectedRevision, void* output, uint64_t outputByteCount) noexcept {
	CustomTableProvider* provider = Provider();
	return provider != nullptr ? provider->CopyRows(context, handle, bank, expectedRevision, output, outputByteCount)
	                           : CT::Result::Unavailable;
}

// Reference static table, size 0x28, version 1.
const D2RL::CustomTableService ServiceTable {
	D2RL::CustomTableServiceSize, D2RL::CustomTableService::AbiVersion, &RegisterTableEntry, &UnregisterTableEntry,
	&GetTableInfoEntry, &CopyRowsEntry,
};

}

std::string CustomTableResourcePath(CT::TableBank bank, std::string_view relativePath) {
	std::string path = bank == CT::TableBank::Base ? "data/global/excel/base/" : "data/global/excel/";
	path.append(relativePath);
	path.append(".txt");
	return path;
}

CustomTableParseResult ParseCustomTableTxt(std::string_view text, const std::vector<CustomTableColumn>& columns,
                                           uint32_t rowSize) {
	CustomTableParseResult result;
	auto fail = [&result](const char* reason) {
		result.ok     = false;
		result.reason = reason;
		result.rows.clear();
		result.rowCount = 0;
		return result;
	};
	if (text.empty()) {
		return fail("the matching source TXT is unavailable");
	}
	if (text.back() != '\n') {
		return fail("the source TXT does not end with a line feed");
	}
	if (text.find('\0') != std::string_view::npos) {
		return fail("the source TXT contains an embedded NUL byte");
	}
	const size_t headerEnd = text.find('\n');
	if (headerEnd == 0 || headerEnd == std::string_view::npos) {
		return fail("the source TXT header is missing");
	}
	std::string_view header = text.substr(0, headerEnd);
	if (header.back() == '\r') {
		header.remove_suffix(1);
	}
	if (header.empty()) {
		return fail("the source TXT header is missing");
	}
	if (columns.size() > MaxColumns) {
		return fail("the registered table has too many columns");
	}

	// Header: tab-separated printable names, unique without case. Unknown
	// names are allowed; each registered column must appear once.
	std::vector<std::string_view>          names;
	std::vector<const CustomTableColumn*> bindings;
	for (size_t start = 0;;) {
		const size_t     tab  = header.find('\t', start);
		std::string_view name = header.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start);
		if (name.empty() || !std::all_of(name.begin(), name.end(), IsPrintable)) {
			return fail("the source TXT header contains an invalid column name");
		}
		if (names.size() > MaxColumns - 1) {
			return fail("the source TXT header has too many columns");
		}
		for (const auto existing : names) {
			if (EqualNoCase(existing, name)) {
				return fail("the source TXT header contains a duplicate column");
			}
		}
		const CustomTableColumn* binding = nullptr;
		for (const auto& column : columns) {
			if (EqualNoCase(column.name, name)) {
				binding = &column;
				break;
			}
		}
		names.push_back(name);
		bindings.push_back(binding);
		if (tab == std::string_view::npos) {
			break;
		}
		start = tab + 1;
	}
	for (const auto& column : columns) {
		if (std::find(bindings.begin(), bindings.end(), &column) == bindings.end()) {
			return fail("the source TXT header is missing a registered column");
		}
	}

	// Rows: every line is a data row; the cell count matches the header and
	// at least one cell is non-empty.
	std::vector<std::vector<std::string_view>> rows;
	for (size_t lineStart = headerEnd + 1; lineStart < text.size();) {
		const size_t     lineEnd = text.find('\n', lineStart);
		std::string_view line    = text.substr(lineStart, lineEnd - lineStart);
		if (!line.empty() && line.back() == '\r') {
			line.remove_suffix(1);
		}
		if (line.empty()) {
			return fail("the source TXT contains a blank or malformed row");
		}
		std::vector<std::string_view> cells;
		bool                          anyValue = false;
		for (size_t start = 0;;) {
			if (cells.size() == names.size()) {
				return fail("a source TXT row has too many cells");
			}
			const size_t     tab  = line.find('\t', start);
			std::string_view cell = line.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start);
			if (!std::all_of(cell.begin(), cell.end(), IsPrintable)) {
				return fail("a source TXT cell is invalid or does not fit its registered column");
			}
			if (const CustomTableColumn* column = bindings[cells.size()]) {
				uint64_t value = 0;
				bool     fits  = true;
				switch (column->type) {
				case CT::ColumnType::Ascii: fits = cell.size() <= static_cast<size_t>(column->length) - 1; break;
				case CT::ColumnType::Byte: fits = ParseUnsigned(cell, 0xff, value); break;
				case CT::ColumnType::Word: fits = ParseUnsigned(cell, 0xffff, value); break;
				case CT::ColumnType::Dword: fits = ParseUnsigned(cell, 0xffffffff, value); break;
				default: fits = false; break;
				}
				if (!fits) {
					return fail("a source TXT cell is invalid or does not fit its registered column");
				}
			}
			anyValue = anyValue || !cell.empty();
			cells.push_back(cell);
			if (tab == std::string_view::npos) {
				break;
			}
			start = tab + 1;
		}
		if (cells.size() != names.size()) {
			return fail("a source TXT row has too few cells");
		}
		if (!anyValue) {
			return fail("the source TXT contains an empty data row");
		}
		if (rows.size() == 0xffffffffu) {
			return fail("the source TXT has too many rows");
		}
		rows.push_back(std::move(cells));
		lineStart = lineEnd + 1;
	}
	if (rowSize == 0 || rows.size() > MaxSnapshotBytes / rowSize) {
		return fail("the compiled row snapshot would be too large");
	}

	// Row build: zero-filled rows, Ascii copied with a NUL terminator,
	// numbers little-endian.
	result.rows.assign(rows.size() * static_cast<size_t>(rowSize), 0);
	for (size_t r = 0; r < rows.size(); ++r) {
		uint8_t* row = result.rows.data() + r * rowSize;
		for (size_t c = 0; c < rows[r].size(); ++c) {
			const CustomTableColumn* column = bindings[c];
			if (column == nullptr) {
				continue;
			}
			const std::string_view cell = rows[r][c];
			uint8_t*               field = row + column->offset;
			if (column->type == CT::ColumnType::Ascii) {
				std::memcpy(field, cell.data(), cell.size());
				continue;
			}
			uint64_t value = 0;
			ParseUnsigned(cell, 0xffffffff, value);
			const uint32_t size = ColumnSize(*column);
			for (uint32_t b = 0; b < size; ++b) {
				field[b] = static_cast<uint8_t>(value >> (8 * b));
			}
		}
	}
	result.ok       = true;
	result.rowCount = static_cast<uint32_t>(rows.size());
	return result;
}

CustomTableProvider::Bank* CustomTableProvider::Entry::BankFor(CT::TableBank bank) noexcept {
	if (bank == CT::TableBank::Base) {
		return &base;
	}
	if (bank == CT::TableBank::Rotw) {
		return &rotw;
	}
	return nullptr;
}

CustomTableProvider::CustomTableProvider(GameDataServices& services) noexcept : services_(services) {}

CustomTableProvider::~CustomTableProvider() = default;

const void* CustomTableProvider::Table() const noexcept {
	const GameData game = services_.Game();
	return game.runtime != nullptr && game.customTables != nullptr ? &ServiceTable : nullptr;
}

size_t CustomTableProvider::TableCount() const {
	std::lock_guard lock(mutex_);
	return tables_.size();
}

std::shared_ptr<CustomTableProvider::Entry> CustomTableProvider::FindLocked(CT::TableHandle handle) const {
	for (const auto& entry : tables_) {
		if (entry && entry->handle == handle) {
			return entry;
		}
	}
	return nullptr;
}

bool CustomTableProvider::PublishOwner(const core::OwnerKey& owner) noexcept {
	std::lock_guard lock(mutex_);
	for (const auto& entry : tables_) {
		if (entry && entry->owner == owner) {
			if (entry->base.state == CT::TableState::Staged) {
				entry->base.state = CT::TableState::Active;
			}
			if (entry->rotw.state == CT::TableState::Staged) {
				entry->rotw.state = CT::TableState::Active;
			}
		}
	}
	return true;
}

void CustomTableProvider::QuiesceOwner(const core::OwnerKey& owner) noexcept {
	// The load mutex first: a load in flight finishes before its banks close.
	std::lock_guard loadLock(loadMutex_);
	std::lock_guard lock(mutex_);
	for (const auto& entry : tables_) {
		if (entry && entry->owner == owner) {
			if ((entry->banks & static_cast<uint32_t>(CT::TableBank::Base)) != 0) {
				entry->base.state = CT::TableState::Closing;
			}
			if ((entry->banks & static_cast<uint32_t>(CT::TableBank::Rotw)) != 0) {
				entry->rotw.state = CT::TableState::Closing;
			}
		}
	}
}

void CustomTableProvider::FinalizeOwner(const core::OwnerKey& owner) noexcept {
	std::vector<std::shared_ptr<Entry>> erased; // released after the lock
	std::lock_guard                     lock(mutex_);
	auto it = std::stable_partition(tables_.begin(), tables_.end(),
	                                [&owner](const std::shared_ptr<Entry>& entry) { return !(entry && entry->owner == owner); });
	erased.assign(std::make_move_iterator(it), std::make_move_iterator(tables_.end()));
	tables_.erase(it, tables_.end());
}

CT::Result CustomTableProvider::Insert(std::shared_ptr<Entry> entry, CT::TableHandle* handle) {
	std::lock_guard lock(mutex_);
	if (!tables_.empty()) {
		size_t owned = 0;
		for (const auto& existing : tables_) {
			if (existing && existing->owner == entry->owner) {
				++owned;
			}
		}
		if (tables_.size() >= MaxTables || owned >= MaxTablesPerOwner) {
			return CT::Result::TooLarge;
		}
		for (const auto& existing : tables_) {
			if (existing && existing->pluginId == entry->pluginId && existing->name == entry->name) {
				return CT::Result::Conflict;
			}
		}
	}
	entry->handle = nextHandle_ == 0 ? 1 : nextHandle_;
	nextHandle_   = entry->handle + 1;
	tables_.push_back(entry);
	*handle = entry->handle;
	return CT::Result::Success;
}

CT::Result CustomTableProvider::RegisterTable(const D2RL::PluginContext* context, const CT::TableRegistration* registration,
                                              CT::TableHandle* handle) noexcept {
	if (handle == nullptr) {
		return CT::Result::InvalidArgument;
	}
	*handle = CT::InvalidHandle;
	if (registration == nullptr || registration->structSize < CT::TableRegistrationRequiredSize) {
		return CT::Result::InvalidArgument;
	}
	const CT::TableRegistration copy = *registration;
	if (copy.name == nullptr || copy.columns == nullptr || copy.columnCount == 0
	    || copy.columnStride < CT::ColumnDefinitionRequiredSize) {
		return CT::Result::InvalidArgument;
	}
	const uint32_t banks = static_cast<uint32_t>(copy.banks);
	if (copy.flags != 0 || banks - 1 >= 3) {
		return CT::Result::Unsupported;
	}
	if (copy.columnStride > MaxColumnStride || copy.columnCount > MaxColumns || copy.rowSize == 0
	    || copy.rowSize > MaxRowSize) {
		return CT::Result::TooLarge;
	}
	try {
		core::Core&   core = services_.Core();
		core::OwnerUse use = core.Owners().Acquire(context, core::AcquirePolicy::Active);
		if (!use) {
			return CT::Result::OwnerInactive;
		}
		if (use.Snapshot().state != core::OwnerState::Loading) {
			return CT::Result::Busy;
		}
		auto entry     = std::make_shared<Entry>();
		entry->owner   = use.Snapshot().key;
		entry->banks   = banks;
		entry->rowSize = copy.rowSize;
		entry->scope   = context->loadScope;

		// Name, then plugin id, then "d2rloader/<id>/<name>".
		if (!ValidSegment(copy.name, MaxNameLength, entry->name)) {
			return CT::Result::InvalidArgument;
		}
		if (!ValidSegment(context->pluginId, MaxPluginIdLength, entry->pluginId)) { // context
			return CT::Result::InvalidArgument;
		}
		entry->path = "d2rloader/" + entry->pluginId + "/" + entry->name;

		if (const CT::Result result = CopyColumns(copy, entry->columns); result != CT::Result::Success) {
			return result;
		}
		if ((banks & static_cast<uint32_t>(CT::TableBank::Base)) != 0) {
			entry->base.state = CT::TableState::Staged;
		}
		if ((banks & static_cast<uint32_t>(CT::TableBank::Rotw)) != 0) {
			entry->rotw.state = CT::TableState::Staged;
		}
		return Insert(std::move(entry), handle);
	} catch (...) {
		return CT::Result::Unavailable;
	}
}

CT::Result CustomTableProvider::UnregisterTable(const D2RL::PluginContext* context, CT::TableHandle handle) noexcept {
	if (handle == CT::InvalidHandle) {
		return CT::Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return CT::Result::OwnerInactive;
		}
		std::shared_ptr<Entry> erased;
		std::lock_guard        lock(mutex_);
		const auto it = std::find_if(tables_.begin(), tables_.end(),
		                             [handle](const std::shared_ptr<Entry>& entry) { return entry && entry->handle == handle; });
		if (it == tables_.end()) {
			return CT::Result::NotFound;
		}
		if (!((*it)->owner == use.Snapshot().key)) {
			return CT::Result::OwnerMismatch;
		}
		erased = *it;
		tables_.erase(it);
		return CT::Result::Success;
	} catch (...) {
		return CT::Result::Unavailable;
	}
}

CT::Result CustomTableProvider::GetTableInfo(const D2RL::PluginContext* context, CT::TableHandle handle, CT::TableBank bank,
                                             CT::TableInfo* info) noexcept {
	if (handle == CT::InvalidHandle) {
		return CT::Result::InvalidArgument;
	}
	if (info == nullptr || (bank != CT::TableBank::Base && bank != CT::TableBank::Rotw)) {
		return CT::Result::InvalidArgument;
	}
	const uint32_t structSize = info->structSize;
	if (structSize < CT::TableInfoRequiredSize) {
		return CT::Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return CT::Result::OwnerInactive;
		}
		const uint32_t copySize = std::min<uint32_t>(structSize, CT::TableInfoSize);
		CT::TableInfo  out {};
		{
			std::lock_guard lock(mutex_);
			const auto      entry = FindLocked(handle);
			if (!entry) {
				return CT::Result::NotFound;
			}
			if (!(entry->owner == use.Snapshot().key)) {
				return CT::Result::OwnerMismatch;
			}
			if ((entry->banks & static_cast<uint32_t>(bank)) == 0) {
				return CT::Result::NotFound;
			}
			const Bank& state     = *entry->BankFor(bank);
			out.structSize        = copySize;
			out.flags             = entry->flags;
			out.handle            = entry->handle;
			out.ownerGeneration   = entry->owner.generation;
			out.revision          = state.revision;
			out.bank              = bank;
			out.state             = state.state;
			out.rowSize           = entry->rowSize;
			out.rowCount          = state.rowCount;
			out.byteCount         = state.rows ? state.rows->size() : 0;
			out.reserved          = 0;
		}
		std::memcpy(info, &out, copySize);
		return CT::Result::Success;
	} catch (...) {
		return CT::Result::Unavailable;
	}
}

CT::Result CustomTableProvider::CopyRows(const D2RL::PluginContext* context, CT::TableHandle handle, CT::TableBank bank,
                                         uint64_t expectedRevision, void* output, uint64_t outputByteCount) noexcept {
	if (handle == CT::InvalidHandle) {
		return CT::Result::InvalidArgument;
	}
	if (expectedRevision == 0 || (bank != CT::TableBank::Base && bank != CT::TableBank::Rotw)) {
		return CT::Result::InvalidArgument;
	}
	try {
		core::OwnerUse use = services_.Core().Owners().Acquire(context, core::AcquirePolicy::IncludeTeardown);
		if (!use) {
			return CT::Result::OwnerInactive;
		}
		std::shared_ptr<const std::vector<uint8_t>> rows;
		{
			std::lock_guard lock(mutex_);
			const auto      entry = FindLocked(handle);
			if (!entry) {
				return CT::Result::NotFound;
			}
			if (!(entry->owner == use.Snapshot().key)) {
				return CT::Result::OwnerMismatch;
			}
			if ((entry->banks & static_cast<uint32_t>(bank)) == 0) {
				return CT::Result::NotFound;
			}
			const Bank& state = *entry->BankFor(bank);
			if (state.state == CT::TableState::Failed) {
				return CT::Result::Unavailable;
			}
			if (state.state != CT::TableState::Ready || !state.rows) {
				return CT::Result::Busy;
			}
			if (state.revision != expectedRevision) {
				return CT::Result::StaleRevision;
			}
			rows = state.rows;
		}
		if (rows->size() > outputByteCount) {
			return CT::Result::BufferTooSmall;
		}
		if (rows->empty()) {
			return CT::Result::Success;
		}
		if (output == nullptr) {
			return CT::Result::InvalidArgument;
		}
		std::memcpy(output, rows->data(), rows->size());
		return CT::Result::Success;
	} catch (...) {
		return CT::Result::Unavailable;
	}
}

void CustomTableProvider::LoadTables() noexcept {
	core::LogSink& log = services_.Core().Log();
	try {
		std::lock_guard loadLock(loadMutex_);
		struct Job {
			std::shared_ptr<Entry> entry;
			CT::TableBank          bank;
		};
		std::vector<Job> jobs;
		{
			std::lock_guard lock(mutex_);
			for (const auto& entry : tables_) {
				for (const CT::TableBank bank : {CT::TableBank::Base, CT::TableBank::Rotw}) {
					Bank& state = *entry->BankFor(bank);
					if ((entry->banks & static_cast<uint32_t>(bank)) == 0 || state.state == CT::TableState::Staged
					    || state.state == CT::TableState::Closing) {
						continue;
					}
					state.state = CT::TableState::Loading;
					jobs.push_back({entry, bank});
				}
			}
		}
		CustomTableGame* game = services_.Game().customTables;
		for (const Job& job : jobs) {
			CustomTableParseResult parsed;
			std::string            contents;
			const std::string      resource = CustomTableResourcePath(job.bank, job.entry->path);
			if (game == nullptr || !game->ReadFile(resource, contents)) {
				parsed.reason = "the matching source TXT is unavailable";
			} else {
				parsed = ParseCustomTableTxt(contents, job.entry->columns, job.entry->rowSize);
			}
			if (!parsed.ok) {
				log.Write(core::LogLevel::Warn, Format("Custom Excel table was not loaded: %.*s (reason=%s).",
				                                       static_cast<int>(resource.size()), resource.c_str(), parsed.reason));
			}

			bool     logged   = false;
			uint64_t revision = 0;
			{
				std::lock_guard lock(mutex_);
				const bool      registered = std::find(tables_.begin(), tables_.end(), job.entry) != tables_.end();
				Bank&           state      = *job.entry->BankFor(job.bank);
				if (registered && state.state == CT::TableState::Loading) {
					state.revision = state.revision + 1 + (state.revision == UINT64_MAX ? 1 : 0);
					if (parsed.ok) {
						state.rows     = std::make_shared<const std::vector<uint8_t>>(std::move(parsed.rows));
						state.rowCount = parsed.rowCount;
						state.state    = CT::TableState::Ready;
					} else {
						state.rows.reset();
						state.rowCount = 0;
						state.state    = CT::TableState::Failed;
					}
					revision = state.revision;
					logged   = true;
				}
			}
			if (!logged) {
				continue;
			}
			if (parsed.ok) {
				log.Write(core::LogLevel::Info,
				          Format("Custom table ready: %s (%s, %u rows x %u bytes, revision %llu).", job.entry->path.c_str(),
				                 BankLabel(job.bank), parsed.rowCount, job.entry->rowSize,
				                 static_cast<unsigned long long>(revision)));
			} else {
				log.Write(core::LogLevel::Error,
				          Format("Custom table failed to load: %s (%s, revision %llu).", job.entry->path.c_str(),
				                 BankLabel(job.bank), static_cast<unsigned long long>(revision)));
			}
		}
	} catch (...) {
		log.Write(core::LogLevel::Error, "Custom table loading failed unexpectedly.");
	}
}

}
