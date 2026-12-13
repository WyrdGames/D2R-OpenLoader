#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/context.h>
#include <D2RLPlugin/lifecycle.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwchar>

namespace {

using RecordFn = void(__cdecl*)(const char*);

void Record(const char* format, ...) {
	static const auto record = reinterpret_cast<RecordFn>(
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

const D2RL::PluginInfo kInfo {
	.infoSize    = sizeof(D2RL::PluginInfo),
	.abiVersion  = D2RL_PLUGIN_ABI_VERSION,
	.id          = "test.win32.warmup.worker",
	.name        = "Win32 UI Warmup Worker",
	.version     = "1.0.0",
	.author      = "Tests",
	.description = "Regression fixture for Win32 UI subsystem pre-initialization",
	.flags       = D2RL::PluginFlags::Shared,
	.reserved    = {},
};

HINSTANCE        g_module = nullptr;
HANDLE           g_ready  = nullptr;
HANDLE           g_stop   = nullptr;
HANDLE           g_worker = nullptr;
std::atomic<int> g_cycles {0};
std::atomic<int> g_failed {0};

DWORD WINAPI WorkerProc(LPVOID) {
	SetEvent(g_ready);
	const DWORD pid = GetCurrentProcessId();
	for (unsigned iter = 0;; ++iter) {
		wchar_t className[96] {};
		std::swprintf(className, 96, L"OpenLoaderWarmupClass_%lu_%u", pid, iter);
		WNDCLASSEXW wc {};
		wc.cbSize        = sizeof(wc);
		wc.lpfnWndProc   = DefWindowProcW;
		wc.hInstance     = g_module;
		wc.lpszClassName = className;
		if (RegisterClassExW(&wc) == 0 || UnregisterClassW(className, g_module) == FALSE) {
			g_failed.fetch_add(1);
			break;
		}
		g_cycles.fetch_add(1);
		if (WaitForSingleObject(g_stop, 0) == WAIT_OBJECT_0) {
			break;
		}
		SwitchToThread();
	}
	return 0;
}

void CloseEventHandles() {
	if (g_ready != nullptr) {
		CloseHandle(g_ready);
		g_ready = nullptr;
	}
	if (g_stop != nullptr) {
		CloseHandle(g_stop);
		g_stop = nullptr;
	}
}

}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		g_module = instance;
	}
	return TRUE;
}

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
	return &kInfo;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext*) noexcept {
	const HMODULE ntdll         = GetModuleHandleW(L"ntdll.dll");
	const bool    isWine        = ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
	const bool    uxthemeLoaded = GetModuleHandleW(L"uxtheme.dll") != nullptr;
	Record("ui_warmup:uxtheme:%d:%d", isWine ? 1 : 0, uxthemeLoaded ? 1 : 0);

	g_cycles.store(0);
	g_failed.store(0);
	g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	g_stop  = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (g_ready == nullptr || g_stop == nullptr) {
		CloseEventHandles();
		return false;
	}
	g_worker = CreateThread(nullptr, 0, &WorkerProc, nullptr, 0, nullptr);
	if (g_worker == nullptr) {
		CloseEventHandles();
		return false;
	}
	if (WaitForSingleObject(g_ready, 5000) != WAIT_OBJECT_0) {
		SetEvent(g_stop);
		if (WaitForSingleObject(g_worker, 5000) == WAIT_OBJECT_0) {
			CloseHandle(g_worker);
			g_worker = nullptr;
			CloseEventHandles();
		}
		return false;
	}
	return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
	if (g_stop != nullptr) {
		SetEvent(g_stop);
	}
	bool joined = false;
	if (g_worker != nullptr) {
		joined = WaitForSingleObject(g_worker, 10000) == WAIT_OBJECT_0;
		if (joined) {
			CloseHandle(g_worker);
			g_worker = nullptr;
		}
	}
	if (joined) {
		CloseEventHandles();
	}
	Record("ui_warmup:worker:join:%d:cycles:%d:failed:%d", joined ? 1 : 0, g_cycles.load(), g_failed.load());
}
