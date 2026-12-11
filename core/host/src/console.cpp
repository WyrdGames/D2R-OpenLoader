#include <openloader/core/console.h>
#include <openloader/core/core.h>

namespace openloader::core {

namespace {

std::string CopyText(const char* text) {
	return text != nullptr ? std::string(text) : std::string();
}

std::vector<std::string> SplitAliases(std::string_view aliases) {
	std::vector<std::string> names;
	std::string              current;
	for (const char c : aliases) {
		if (c == ',' || c == ';' || c == ' ' || c == '\t') {
			if (!current.empty()) {
				names.push_back(std::move(current));
				current.clear();
			}
		} else {
			current += c;
		}
	}
	if (!current.empty()) {
		names.push_back(std::move(current));
	}
	return names;
}

}

bool CopyConsoleRegistration(const D2RL::ConsoleCommandRegistration* registration, ConsoleCommandRecord& record) {
	if (registration == nullptr || registration->registrationSize < D2RL::ConsoleCommandRegistrationRequiredSize
	    || registration->name == nullptr || registration->name[0] == '\0' || registration->callback == nullptr) {
		return false;
	}
	record             = {};
	record.flags       = registration->flags;
	record.name        = registration->name;
	record.description = CopyText(registration->description);
	record.callback    = registration->callback;
	record.userData    = registration->userData;
	record.usage       = CopyText(D2RL::ConsoleCommandUsage(registration));
	record.aliases     = CopyText(D2RL::ConsoleCommandAliases(registration));
	record.scope       = D2RL::ConsoleCommandScopeValue(registration);
	record.access      = D2RL::ConsoleCommandAccessValue(registration);
	return true;
}

bool ConsoleCommandTable::Add(const ConsoleCommandRecord& record) noexcept {
	try {
		std::lock_guard lock(mutex_);
		std::vector<std::string> names {record.name};
		for (auto& alias : SplitAliases(record.aliases)) {
			names.push_back(std::move(alias));
		}
		for (const auto& name : names) {
			if (names_.contains(name)) {
				return false;
			}
		}
		for (const auto& name : names) {
			names_.emplace(name, record.token);
		}
		commands_[record.token] = record.name;
		return true;
	} catch (...) {
		return false;
	}
}

void ConsoleCommandTable::Remove(uint64_t token) noexcept {
	std::lock_guard lock(mutex_);
	std::erase_if(names_, [token](const auto& entry) { return entry.second == token; });
	commands_.erase(token);
}

bool ConsoleCommandTable::Execute(std::string_view input, D2RL::ConsoleCommandResult* result) {
	size_t start = 0;
	while (start < input.size() && (input[start] == ' ' || input[start] == '\t')) {
		++start;
	}
	size_t end = start;
	while (end < input.size() && input[end] != ' ' && input[end] != '\t') {
		++end;
	}
	const std::string name(input.substr(start, end - start));
	uint64_t          token = 0;
	std::string       command;
	{
		std::lock_guard lock(mutex_);
		const auto      it = names_.find(name);
		if (it == names_.end()) {
			return false;
		}
		token   = it->second;
		command = commands_[token];
	}
	Core* core = Core::Active();
	if (core == nullptr) {
		return false;
	}
	size_t args = end;
	while (args < input.size() && (input[args] == ' ' || input[args] == '\t')) {
		++args;
	}
	const auto status = core->DispatchConsoleCommand(token, nullptr,
	                                                 Core::ConsoleInvocation {input.substr(start), command, input.substr(args)});
	if (result != nullptr) {
		*result = status;
	}
	return true;
}

bool ConsoleCommandTable::Has(std::string_view name) const {
	std::lock_guard lock(mutex_);
	return names_.contains(std::string(name));
}

bool InMemoryConsoleBackend::RegisterCommand(const ConsoleCommandRecord& record) noexcept {
	return !reject_ && table_.Add(record);
}

void InMemoryConsoleBackend::UnregisterCommand(uint64_t token) noexcept {
	table_.Remove(token);
}

void InMemoryConsoleBackend::WriteMessage(const D2RL::PluginContext* plugin, std::string_view message,
                                          D2RL::ConsoleMessageKind kind) noexcept {
	try {
		std::lock_guard lock(mutex_);
		messages_.push_back(Message {plugin, std::string(message), kind});
	} catch (...) {
	}
}

std::vector<InMemoryConsoleBackend::Message> InMemoryConsoleBackend::Messages() const {
	std::lock_guard lock(mutex_);
	return messages_;
}

void InMemoryConsoleBackend::ClearMessages() {
	std::lock_guard lock(mutex_);
	messages_.clear();
}

void LogConsoleBackend::WriteMessage(const D2RL::PluginContext* plugin, std::string_view message,
                                     D2RL::ConsoleMessageKind kind) noexcept {
	try {
		std::string line = "[console] ";
		if (plugin != nullptr && plugin->pluginId != nullptr) {
			line += std::string("[") + plugin->pluginId + "] ";
		}
		line += message;
		const LogLevel level = kind == D2RL::ConsoleMessageKind::Error     ? LogLevel::Error
		                       : kind == D2RL::ConsoleMessageKind::Warning ? LogLevel::Warn
		                                                                   : LogLevel::Info;
		log_.Write(level, line);
	} catch (...) {
	}
}

}
