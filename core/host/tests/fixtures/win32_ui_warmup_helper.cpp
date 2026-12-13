#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {

int g_staticClassFound = 0;

}

extern "C" __declspec(dllexport) int __cdecl Win32UiWarmupHelperStatus() noexcept {
	return g_staticClassFound;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		WNDCLASSEXW wc {};
		wc.cbSize          = sizeof(wc);
		g_staticClassFound = GetClassInfoExW(nullptr, L"STATIC", &wc) != FALSE ? 1 : 0;
	}
	return TRUE;
}
