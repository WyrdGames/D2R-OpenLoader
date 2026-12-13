#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/api.h>

#include <cstdarg>
#include <cstdio>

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

ol_plugin_manifest MakeManifest() {
	ol_plugin_manifest manifest {};
	manifest.structSize = OL_PLUGIN_MANIFEST_V1_SIZE;
	manifest.apiVersion = OL_API_VERSION;
	manifest.id         = "test.win32.warmup.open";
	manifest.name       = "Win32 UI Warmup Open";
	manifest.version    = "1.0.0";
	return manifest;
}

const ol_plugin_manifest kManifest = MakeManifest();

}

extern "C" {

OL_PLUGIN_EXPORT const ol_plugin_manifest* OL_CALL ol_plugin_query(void) OL_NOEXCEPT {
	return &kManifest;
}

OL_PLUGIN_EXPORT ol_result OL_CALL ol_plugin_load(const ol_load_params*) OL_NOEXCEPT {
	const HMODULE ntdll         = GetModuleHandleW(L"ntdll.dll");
	const bool    isWine        = ntdll != nullptr && GetProcAddress(ntdll, "wine_get_version") != nullptr;
	const bool    uxthemeLoaded = GetModuleHandleW(L"uxtheme.dll") != nullptr;
	Record("ui_warmup:open:uxtheme:%d:%d", isWine ? 1 : 0, uxthemeLoaded ? 1 : 0);
	return OL_OK;
}

OL_PLUGIN_EXPORT void OL_CALL ol_plugin_unload(ol_plugin) OL_NOEXCEPT {
	Record("ui_warmup:open:unload");
}

}
