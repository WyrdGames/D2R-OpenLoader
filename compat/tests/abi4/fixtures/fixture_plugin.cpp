// Configurable test plugin. Each fixture DLL is this file built with a
// different set of FIXTURE_* definitions (see core/CMakeLists.txt).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/console.h>
#include <D2RLPlugin/context.h>
#include <D2RLPlugin/diagnostics.h>
#include <D2RLPlugin/lifecycle.h>
#include <D2RLPlugin/mutations.h>
#include <D2RLPlugin/services.h>

#include <cstdarg>
#include <cstdio>

#ifndef FIXTURE_ID
#define FIXTURE_ID "fixture.plugin"
#endif
#ifndef FIXTURE_INFO_ABI
#define FIXTURE_INFO_ABI D2RL_PLUGIN_ABI_VERSION
#endif
#ifndef FIXTURE_INFO_SIZE
#define FIXTURE_INFO_SIZE sizeof(D2RL::PluginInfo)
#endif
#ifndef FIXTURE_FLAGS
#define FIXTURE_FLAGS 0x0C
#endif
#ifndef FIXTURE_NAME
#define FIXTURE_NAME "Fixture"
#endif
#ifndef FIXTURE_AUTHOR
#define FIXTURE_AUTHOR "Tests"
#endif
// 0 succeed, 1 decline, 2 access violation
#ifndef FIXTURE_LOAD
#define FIXTURE_LOAD 0
#endif

namespace {

using RecordFn = void(__cdecl*)(const char*);

void Record(const char* format, ...) {
	static RecordFn record = reinterpret_cast<RecordFn>(
		reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(nullptr), "D2RLTestRecord")));
	if (record == nullptr) {
		return;
	}
	char    line[512] {};
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	record(line);
}

const D2RL::PluginInfo Info {
	.infoSize    = static_cast<uint32_t>(FIXTURE_INFO_SIZE),
	.abiVersion  = FIXTURE_INFO_ABI,
	.id          = FIXTURE_ID,
	.name        = FIXTURE_NAME,
	.version     = "1.0.0",
	.author      = FIXTURE_AUTHOR,
	.description = "Test fixture",
	.flags       = static_cast<D2RL::PluginFlags>(FIXTURE_FLAGS),
	.reserved    = {},
};

const D2RL::PluginContext* g_context = nullptr;

#ifdef FIXTURE_COMMAND
D2RL::ConsoleCommandResult __cdecl Ping(D2R::Game::Client*, const D2RL::ConsoleCommandContext* command, void* userData) noexcept {
	Record("cmd:%s:%u:%s:%s:%d", FIXTURE_ID, command->contextSize, command->name, command->args,
	       command->plugin == g_context && userData == &g_context ? 1 : 0);
	command->plugin->WriteConsoleMessage("pong");
	return D2RL::ConsoleCommandResult::Handled;
}

D2RL::ConsoleCommandResult __cdecl Crash(D2R::Game::Client*, const D2RL::ConsoleCommandContext*, void*) noexcept {
	Record("crashcmd:%s", FIXTURE_ID);
	*static_cast<volatile int*>(nullptr) = 1;
	return D2RL::ConsoleCommandResult::Handled;
}
#endif

#ifdef FIXTURE_PATCHING
// Targets live in the test executable, which the tests pass as exeBase:
// D2RLTestHookTarget code: mov eax, 1; ret
// D2RLTestPatchTarget read-only data, see plugin_tests.cpp for the layout
using TargetFn = int(__cdecl*)();
TargetFn g_original = nullptr;

int __cdecl Detour() {
	return g_original() + 41;
}

int __cdecl SecondDetour() {
	return 7;
}

void ApplyPatches(const D2RL::PluginContext* context) {
	const HMODULE exe        = GetModuleHandleW(nullptr);
	const auto    hookTarget = reinterpret_cast<uintptr_t>(GetProcAddress(exe, "D2RLTestHookTarget"));
	const auto    dataTarget = reinterpret_cast<uintptr_t>(GetProcAddress(exe, "D2RLTestPatchTarget"));
	if (hookTarget == 0 || dataTarget == 0) {
		Record("targets:%s:missing", FIXTURE_ID);
		return;
	}
	const auto*    data    = reinterpret_cast<const volatile uint8_t*>(dataTarget);
	const uint64_t hookRva = hookTarget - context->exeBase;
	const uint64_t dataRva = dataTarget - context->exeBase;
	Record("startupbyte:%s:%02X", FIXTURE_ID, data[24]);

	static const uint8_t hookExpected[5] = {0xB8, 0x01, 0x00, 0x00, 0x00};
	Record("hook:%s:%d", FIXTURE_ID,
	       context->InstallInlineHook(hookRva, hookExpected, 5, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g_original)) ? 1 : 0);
	// One inline hook per address: the second registration fails.
	Record("hook2:%s:%d", FIXTURE_ID,
	       context->InstallInlineHook(hookRva, hookExpected, 5, reinterpret_cast<void*>(&SecondDetour), nullptr) ? 1 : 0);

	static const uint8_t patchExpected[4] = {0x10, 0x20, 0x30, 0x40};
	static const uint8_t patchBytes[4]    = {0xA1, 0xA2, 0xA3, 0xA4};
	Record("patch:%s:%d", FIXTURE_ID, context->PatchBytes(dataRva, patchExpected, 4, patchBytes, 4) ? 1 : 0);

	namespace M = D2RL::Mutations;
	const D2RL::MutationService* mutation = nullptr;
	const auto query = context->QueryService(D2RL::ServiceId::Mutation, D2RL::MutationService::AbiVersion,
	                                         reinterpret_cast<const void**>(&mutation));
	Record("mutation:query:%s:%u:%u", FIXTURE_ID, static_cast<uint32_t>(query), mutation != nullptr ? mutation->serviceVersion : 0u);
	if (mutation != nullptr) {
		static const uint8_t commitExpected[4] = {0x50, 0x60, 0x70, 0x80};
		static const uint8_t commitBytes[4]    = {0xB1, 0xB2, 0xB3, 0xB4};
		M::TransactionHandle transaction       = M::InvalidTransactionHandle;
		M::OperationHandle   operation         = M::InvalidOperationHandle;
		mutation->beginTransaction(context, &transaction);
		M::BytePatchRequest request {M::BytePatchRequestSize, 0, dataRva + 8, commitExpected, 4, 0, commitBytes, 4, 0};
		mutation->stageBytePatch(context, transaction, &request, &operation);
		M::CommitResult result {M::CommitResultSize};
		const auto      status = mutation->commit(context, transaction, &result);
		Record("mutation:commit:%s:%u:%u:%u", FIXTURE_ID, static_cast<uint32_t>(status), static_cast<uint32_t>(result.result),
		       static_cast<uint32_t>(result.flags));

		// The second operation's expected bytes do not match: nothing is written.
		static const uint8_t firstExpected[4] = {0x90, 0x91, 0x92, 0x93};
		static const uint8_t firstBytes[4]    = {0xC1, 0xC2, 0xC3, 0xC4};
		static const uint8_t wrongExpected[4] = {0x00, 0x00, 0x00, 0x00};
		M::TransactionHandle failing          = M::InvalidTransactionHandle;
		M::OperationHandle   first            = M::InvalidOperationHandle;
		M::OperationHandle   second           = M::InvalidOperationHandle;
		mutation->beginTransaction(context, &failing);
		M::BytePatchRequest firstRequest {M::BytePatchRequestSize, 0, dataRva + 16, firstExpected, 4, 0, firstBytes, 4, 0};
		M::BytePatchRequest secondRequest {M::BytePatchRequestSize, 0, dataRva + 20, wrongExpected, 4, 0, firstBytes, 4, 0};
		mutation->stageBytePatch(context, failing, &firstRequest, &first);
		mutation->stageBytePatch(context, failing, &secondRequest, &second);
		M::CommitResult failed {M::CommitResultSize};
		const auto      failedStatus = mutation->commit(context, failing, &failed);
		Record("mutation:fail:%s:%u:%u:%u:%d", FIXTURE_ID, static_cast<uint32_t>(failedStatus), static_cast<uint32_t>(failed.failureReason),
		       static_cast<uint32_t>(failed.flags), failed.operation == second ? 1 : 0);
	}

	const D2RL::DiagnosticsService* diagnostics = nullptr;
	const auto diagnosticsQuery = context->QueryService(D2RL::ServiceId::Diagnostics, D2RL::DiagnosticsService::AbiVersion,
	                                                    reinterpret_cast<const void**>(&diagnostics));
	Record("diagnostics:query:%s:%u", FIXTURE_ID, static_cast<uint32_t>(diagnosticsQuery));
	if (diagnostics != nullptr) {
		D2RL::Diagnostics::HookQuery  hookQuery {D2RL::Diagnostics::HookQuerySize, 0, hookRva, hookExpected, 5, 0};
		D2RL::Diagnostics::HookStatus status {};
		status.structSize   = D2RL::Diagnostics::HookStatusSize;
		const auto result   = diagnostics->queryHookStatus(context, &hookQuery, &status);
		Record("hookstatus:%s:%u:%u:%u:%s", FIXTURE_ID, static_cast<uint32_t>(result), static_cast<uint32_t>(status.state),
		       static_cast<uint32_t>(status.kind), status.ownerPluginId);
	}
}
#endif

}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &Info;
}

#ifndef FIXTURE_NO_LOAD_EXPORT
D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
	g_context = context;
	Record("load:%s:%u:%u:%u", FIXTURE_ID, context->contextSize, context->abiVersion, static_cast<uint32_t>(context->loadScope));
	context->LogInfo("fixture loading");

	const void* table = nullptr;
	Record("query:%s:%u", FIXTURE_ID, static_cast<uint32_t>(context->QueryService(D2RL::ServiceId::Mutation, 1, &table)));

#ifdef FIXTURE_CONFIG
	char     config[256] {};
	uint32_t required = 0;
	if (context->ReadConfig(config, sizeof(config), &required)) {
		Record("config:%s:%u:%s", FIXTURE_ID, required, config);
	} else {
		Record("config:%s:missing", FIXTURE_ID);
	}
#endif

#ifdef FIXTURE_COMMAND
	const bool ping  = context->RegisterConsoleCommand(FIXTURE_ID ".ping", Ping, "Replies pong", &g_context);
	const bool crash = context->RegisterConsoleCommand(FIXTURE_ID ".crash", Crash, "Faults");
	Record("register:%s:%d", FIXTURE_ID, ping && crash ? 1 : 0);
#endif

#ifdef FIXTURE_PATCHING
	ApplyPatches(context);
#endif

#if FIXTURE_LOAD == 1
	return false;
#elif FIXTURE_LOAD == 2
	*static_cast<volatile int*>(nullptr) = 1;
	return true;
#else
	return true;
#endif
}
#endif

#ifndef FIXTURE_NO_UNLOAD_EXPORT
D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	const void* table  = nullptr;
	const auto  result = g_context != nullptr ? g_context->QueryService(D2RL::ServiceId::Mutation, 1, &table)
	                                          : D2RL::ServiceQueryResult::InvalidArgument;
	Record("unload:%s:%u", FIXTURE_ID, static_cast<uint32_t>(result));
	g_context = nullptr;
}
#endif
