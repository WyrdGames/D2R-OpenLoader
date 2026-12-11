#pragma once

#include <D2RLPlugin/console.h>
#include <D2RLPlugin/context.h>

#include <openloader/core/log.h>

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core {

// Copy of a plugin's ConsoleCommandRegistration. The registration's strings
// belong to the plugin, so registerConsoleCommand copies them.
struct ConsoleCommandRecord {
	std::string                  name;
	std::string                  description;
	std::string                  usage;
	std::string                  aliases;
	uint32_t                     flags    = 0;
	D2RL::ConsoleCommandCallback callback = nullptr;
	void*                        userData = nullptr;
	D2RL::ConsoleCommandScope    scope    = D2RL::ConsoleCommandScope::LocalOnly;
	D2RL::ConsoleCommandAccess   access   = D2RL::ConsoleCommandAccess::Any;
	const D2RL::PluginContext*   plugin   = nullptr;
	uint64_t                     token    = 0; // core-assigned dispatch token
	bool                         published = false;
};

// Validates and copies a registration: at least 0x28 bytes, a nonempty name
// and a callback. Optional fields are read only when registrationSize covers them.
[[nodiscard]] bool CopyConsoleRegistration(const D2RL::ConsoleCommandRegistration* registration,
                                           ConsoleCommandRecord& record);

// The game console that receives plugin commands. The core submits each
// published record with its token. When the console runs the command it calls
// Core::DispatchConsoleCommand(token, client, input) (the reference core passes
// InvokePluginConsoleCommand,, as the console callback).
class ConsoleBackend {
public:
	virtual ~ConsoleBackend() = default;
	virtual bool RegisterCommand(const ConsoleCommandRecord& record) noexcept = 0;
	virtual void UnregisterCommand(uint64_t token) noexcept = 0;
	virtual void WriteMessage(const D2RL::PluginContext* plugin, std::string_view message,
	                          D2RL::ConsoleMessageKind kind) noexcept = 0;
};

// Names, aliases and dispatch shared by the console backends. Execute parses
// "<name> <args>", resolves the name or an alias, and dispatches through the
// active core. An alias runs under the command's own name, as the reference
// console resolves it before DispatchPluginConsoleCommand.
class ConsoleCommandTable {
public:
	// False when the name or an alias is taken.
	bool Add(const ConsoleCommandRecord& record) noexcept;
	void Remove(uint64_t token) noexcept;
	// Returns false when no command matches.
	bool Execute(std::string_view input, D2RL::ConsoleCommandResult* result);
	[[nodiscard]] bool Has(std::string_view name) const;

private:
	mutable std::mutex              mutex_;
	std::map<std::string, uint64_t> names_;    // command names and aliases
	std::map<uint64_t, std::string> commands_; // token -> command name
};

// Console used by tests and by hosts without a game console.
class InMemoryConsoleBackend final : public ConsoleBackend {
public:
	struct Message {
		const D2RL::PluginContext* plugin = nullptr;
		std::string                text;
		D2RL::ConsoleMessageKind   kind = D2RL::ConsoleMessageKind::Output;
	};

	bool RegisterCommand(const ConsoleCommandRecord& record) noexcept override;
	void UnregisterCommand(uint64_t token) noexcept override;
	void WriteMessage(const D2RL::PluginContext* plugin, std::string_view message,
	                  D2RL::ConsoleMessageKind kind) noexcept override;

	bool Execute(std::string_view input, D2RL::ConsoleCommandResult* result = nullptr) { return table_.Execute(input, result); }

	[[nodiscard]] bool Has(std::string_view name) const { return table_.Has(name); }
	[[nodiscard]] std::vector<Message> Messages() const;
	void ClearMessages();
	// Forces RegisterCommand to fail, to exercise the publication warning.
	void SetRejectRegistrations(bool reject) noexcept { reject_ = reject; }

private:
	ConsoleCommandTable table_;
	mutable std::mutex  mutex_;
	std::vector<Message> messages_;
	bool                reject_ = false;
};

// The host's console: commands run through Execute, and messages go to the
// loader log as "[console] [plugin id] text" (Warning and Error keep their level).
class LogConsoleBackend final : public ConsoleBackend {
public:
	explicit LogConsoleBackend(LogSink& log) noexcept : log_(log) {}

	bool RegisterCommand(const ConsoleCommandRecord& record) noexcept override { return table_.Add(record); }
	void UnregisterCommand(uint64_t token) noexcept override { table_.Remove(token); }
	void WriteMessage(const D2RL::PluginContext* plugin, std::string_view message,
	                  D2RL::ConsoleMessageKind kind) noexcept override;

	bool Execute(std::string_view input, D2RL::ConsoleCommandResult* result = nullptr) { return table_.Execute(input, result); }
	[[nodiscard]] bool Has(std::string_view name) const { return table_.Has(name); }

private:
	LogSink&            log_;
	ConsoleCommandTable table_;
};

}
