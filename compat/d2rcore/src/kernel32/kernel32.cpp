/*
 * kernel32.cpp — KERNEL32 compatibility group (Group 03).
 *
 * Implements 267 pure PE forwarder descriptors, 2 command-line
 * override exports (GetCommandLineA ordinal 2073, GetCommandLineW
 * ordinal 2074) and 2 module-path override exports (GetModuleFileNameA
 * ordinal 2108, GetModuleFileNameW ordinal 2109).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "kernel32.h"

#include <cstring>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

/* ── Forwarder table (267 entries) ──────────────────────────────────── */

static const ol_cr_k32_fwd_t s_fwd_table[] = {
    /* 2008–2039  (32 entries) */
    {2008, "AcquireSRWLockExclusive",           "KERNEL32.AcquireSRWLockExclusive"},
    {2009, "AcquireSRWLockShared",              "KERNEL32.AcquireSRWLockShared"},
    {2010, "ActivateActCtx",                    "KERNEL32.ActivateActCtx"},
    {2011, "AddVectoredExceptionHandler",       "KERNEL32.AddVectoredExceptionHandler"},
    {2012, "AllocConsole",                      "KERNEL32.AllocConsole"},
    {2013, "AttachConsole",                     "KERNEL32.AttachConsole"},
    {2014, "CancelIoEx",                        "KERNEL32.CancelIoEx"},
    {2015, "CloseHandle",                       "KERNEL32.CloseHandle"},
    {2016, "CompareStringEx",                   "KERNEL32.CompareStringEx"},
    {2017, "CompareStringW",                    "KERNEL32.CompareStringW"},
    {2018, "CopyFileW",                         "KERNEL32.CopyFileW"},
    {2019, "CreateActCtxW",                     "KERNEL32.CreateActCtxW"},
    {2020, "CreateDirectoryW",                  "KERNEL32.CreateDirectoryW"},
    {2021, "CreateEventA",                      "KERNEL32.CreateEventA"},
    {2022, "CreateEventW",                      "KERNEL32.CreateEventW"},
    {2023, "CreateFileA",                       "KERNEL32.CreateFileA"},
    {2024, "CreateFileMappingA",                "KERNEL32.CreateFileMappingA"},
    {2025, "CreateFileMappingW",                "KERNEL32.CreateFileMappingW"},
    {2026, "CreateFileW",                       "KERNEL32.CreateFileW"},
    {2027, "CreateIoCompletionPort",            "KERNEL32.CreateIoCompletionPort"},
    {2028, "CreateMutexA",                      "KERNEL32.CreateMutexA"},
    {2029, "CreateMutexW",                      "KERNEL32.CreateMutexW"},
    {2030, "CreateProcessW",                    "KERNEL32.CreateProcessW"},
    {2031, "CreateSemaphoreA",                  "KERNEL32.CreateSemaphoreA"},
    {2032, "CreateSemaphoreExA",                "KERNEL32.CreateSemaphoreExA"},
    {2033, "CreateSemaphoreExW",                "KERNEL32.CreateSemaphoreExW"},
    {2034, "CreateSemaphoreW",                  "KERNEL32.CreateSemaphoreW"},
    {2035, "CreateThread",                      "KERNEL32.CreateThread"},
    {2036, "CreateTimerQueue",                  "KERNEL32.CreateTimerQueue"},
    {2037, "CreateTimerQueueTimer",             "KERNEL32.CreateTimerQueueTimer"},
    {2038, "CreateToolhelp32Snapshot",          "KERNEL32.CreateToolhelp32Snapshot"},
    {2039, "CreateWaitableTimerA",              "KERNEL32.CreateWaitableTimerA"},

    /* 2043–2072  (30 entries) — ordinals 2040–2042 belong to group 01 */
    {2043, "DeactivateActCtx",                  "KERNEL32.DeactivateActCtx"},
    {2044, "DebugBreak",                        "KERNEL32.DebugBreak"},
    {2045, "DecodePointer",                     "KERNEL32.DecodePointer"},
    {2046, "DeleteCriticalSection",             "KERNEL32.DeleteCriticalSection"},
    {2047, "DeleteFileW",                       "KERNEL32.DeleteFileW"},
    {2048, "DeleteTimerQueueTimer",             "KERNEL32.DeleteTimerQueueTimer"},
    {2049, "DuplicateHandle",                   "KERNEL32.DuplicateHandle"},
    {2050, "EncodePointer",                     "KERNEL32.EncodePointer"},
    {2051, "EnterCriticalSection",              "KERNEL32.EnterCriticalSection"},
    {2052, "EnumSystemLocalesW",                "KERNEL32.EnumSystemLocalesW"},
    {2053, "ExitProcess",                       "KERNEL32.ExitProcess"},
    {2054, "ExitThread",                        "KERNEL32.ExitThread"},
    {2055, "FileTimeToLocalFileTime",           "KERNEL32.FileTimeToLocalFileTime"},
    {2056, "FileTimeToSystemTime",              "KERNEL32.FileTimeToSystemTime"},
    {2057, "FindClose",                         "KERNEL32.FindClose"},
    {2058, "FindFirstFileExW",                  "KERNEL32.FindFirstFileExW"},
    {2059, "FindFirstFileW",                    "KERNEL32.FindFirstFileW"},
    {2060, "FindNextFileW",                     "KERNEL32.FindNextFileW"},
    {2061, "FindResourceW",                     "KERNEL32.FindResourceW"},
    {2062, "FlushFileBuffers",                  "KERNEL32.FlushFileBuffers"},
    {2063, "FlushInstructionCache",             "KERNEL32.FlushInstructionCache"},
    {2064, "FlushViewOfFile",                   "KERNEL32.FlushViewOfFile"},
    {2065, "FormatMessageA",                    "KERNEL32.FormatMessageA"},
    {2066, "FormatMessageW",                    "KERNEL32.FormatMessageW"},
    {2067, "FreeEnvironmentStringsW",           "KERNEL32.FreeEnvironmentStringsW"},
    {2068, "FreeLibrary",                       "KERNEL32.FreeLibrary"},
    {2069, "FreeLibraryAndExitThread",          "KERNEL32.FreeLibraryAndExitThread"},
    {2070, "FreeResource",                      "KERNEL32.FreeResource"},
    {2071, "GetACP",                            "KERNEL32.GetACP"},
    {2072, "GetCPInfo",                         "KERNEL32.GetCPInfo"},

    /* 2075–2281  (207 entries) — ordinals 2073–2074 are overrides */
    {2075, "GetComputerNameExW",                "KERNEL32.GetComputerNameExW"},
    {2076, "GetComputerNameW",                  "KERNEL32.GetComputerNameW"},
    {2077, "GetConsoleMode",                    "KERNEL32.GetConsoleMode"},
    {2078, "GetConsoleOutputCP",                "KERNEL32.GetConsoleOutputCP"},
    {2079, "GetConsoleWindow",                  "KERNEL32.GetConsoleWindow"},
    {2080, "GetCurrentDirectoryW",              "KERNEL32.GetCurrentDirectoryW"},
    {2081, "GetCurrentProcess",                 "KERNEL32.GetCurrentProcess"},
    {2082, "GetCurrentProcessId",               "KERNEL32.GetCurrentProcessId"},
    {2083, "GetCurrentThread",                  "KERNEL32.GetCurrentThread"},
    {2084, "GetCurrentThreadId",                "KERNEL32.GetCurrentThreadId"},
    {2085, "GetDateFormatW",                    "KERNEL32.GetDateFormatW"},
    {2086, "GetDiskFreeSpaceW",                 "KERNEL32.GetDiskFreeSpaceW"},
    {2087, "GetDriveTypeW",                     "KERNEL32.GetDriveTypeW"},
    {2088, "GetEnvironmentStringsW",            "KERNEL32.GetEnvironmentStringsW"},
    {2089, "GetEnvironmentVariableA",           "KERNEL32.GetEnvironmentVariableA"},
    {2090, "GetEnvironmentVariableW",           "KERNEL32.GetEnvironmentVariableW"},
    {2091, "GetExitCodeProcess",                "KERNEL32.GetExitCodeProcess"},
    {2092, "GetFileAttributesExA",              "KERNEL32.GetFileAttributesExA"},
    {2093, "GetFileAttributesExW",              "KERNEL32.GetFileAttributesExW"},
    {2094, "GetFileAttributesW",                "KERNEL32.GetFileAttributesW"},
    {2095, "GetFileInformationByHandle",        "KERNEL32.GetFileInformationByHandle"},
    {2096, "GetFileInformationByHandleEx",      "KERNEL32.GetFileInformationByHandleEx"},
    {2097, "GetFileSize",                       "KERNEL32.GetFileSize"},
    {2098, "GetFileSizeEx",                     "KERNEL32.GetFileSizeEx"},
    {2099, "GetFileTime",                       "KERNEL32.GetFileTime"},
    {2100, "GetFileType",                       "KERNEL32.GetFileType"},
    {2101, "GetFullPathNameW",                  "KERNEL32.GetFullPathNameW"},
    {2102, "GetLastError",                      "KERNEL32.GetLastError"},
    {2103, "GetLocalTime",                      "KERNEL32.GetLocalTime"},
    {2104, "GetLocaleInfoA",                    "KERNEL32.GetLocaleInfoA"},
    {2105, "GetLocaleInfoEx",                   "KERNEL32.GetLocaleInfoEx"},
    {2106, "GetLocaleInfoW",                    "KERNEL32.GetLocaleInfoW"},
    {2107, "GetLogicalProcessorInformationEx",  "KERNEL32.GetLogicalProcessorInformationEx"},
    {2110, "GetModuleHandleA",                  "KERNEL32.GetModuleHandleA"},
    {2111, "GetModuleHandleExW",                "KERNEL32.GetModuleHandleExW"},
    {2112, "GetModuleHandleW",                  "KERNEL32.GetModuleHandleW"},
    {2113, "GetNativeSystemInfo",               "KERNEL32.GetNativeSystemInfo"},
    {2114, "GetOEMCP",                          "KERNEL32.GetOEMCP"},
    {2115, "GetOverlappedResult",               "KERNEL32.GetOverlappedResult"},
    {2116, "GetProcAddress",                    "KERNEL32.GetProcAddress"},
    {2117, "GetProcessAffinityMask",            "KERNEL32.GetProcessAffinityMask"},
    {2118, "GetProcessHeap",                    "KERNEL32.GetProcessHeap"},
    {2119, "GetProcessId",                      "KERNEL32.GetProcessId"},
    {2120, "GetProcessIdOfThread",              "KERNEL32.GetProcessIdOfThread"},
    {2121, "GetProcessTimes",                   "KERNEL32.GetProcessTimes"},
    {2122, "GetQueuedCompletionStatusEx",       "KERNEL32.GetQueuedCompletionStatusEx"},
    {2123, "GetStartupInfoW",                   "KERNEL32.GetStartupInfoW"},
    {2124, "GetStdHandle",                      "KERNEL32.GetStdHandle"},
    {2125, "GetStringTypeW",                    "KERNEL32.GetStringTypeW"},
    {2126, "GetSystemDefaultLangID",            "KERNEL32.GetSystemDefaultLangID"},
    {2127, "GetSystemDirectoryA",               "KERNEL32.GetSystemDirectoryA"},
    {2128, "GetSystemDirectoryW",               "KERNEL32.GetSystemDirectoryW"},
    {2129, "GetSystemInfo",                     "KERNEL32.GetSystemInfo"},
    {2130, "GetSystemPowerStatus",              "KERNEL32.GetSystemPowerStatus"},
    {2131, "GetSystemTimeAsFileTime",           "KERNEL32.GetSystemTimeAsFileTime"},
    {2132, "GetSystemTimes",                    "KERNEL32.GetSystemTimes"},
    {2133, "GetTempPathW",                      "KERNEL32.GetTempPathW"},
    {2134, "GetThreadContext",                  "KERNEL32.GetThreadContext"},
    {2135, "GetThreadDescription",              "KERNEL32.GetThreadDescription"},
    {2136, "GetThreadId",                       "KERNEL32.GetThreadId"},
    {2137, "GetThreadLocale",                   "KERNEL32.GetThreadLocale"},
    {2138, "GetThreadPriority",                 "KERNEL32.GetThreadPriority"},
    {2139, "GetTickCount",                      "KERNEL32.GetTickCount"},
    {2140, "GetTickCount64",                    "KERNEL32.GetTickCount64"},
    {2141, "GetTimeFormatW",                    "KERNEL32.GetTimeFormatW"},
    {2142, "GetTimeZoneInformation",            "KERNEL32.GetTimeZoneInformation"},
    {2143, "GetUserDefaultLCID",                "KERNEL32.GetUserDefaultLCID"},
    {2144, "GetUserDefaultLangID",              "KERNEL32.GetUserDefaultLangID"},
    {2145, "GetVersionExA",                     "KERNEL32.GetVersionExA"},
    {2146, "GetVersionExW",                     "KERNEL32.GetVersionExW"},
    {2147, "GetVolumeInformationW",             "KERNEL32.GetVolumeInformationW"},
    {2148, "GetVolumePathNameW",                "KERNEL32.GetVolumePathNameW"},
    {2149, "GlobalAlloc",                       "KERNEL32.GlobalAlloc"},
    {2150, "GlobalFree",                        "KERNEL32.GlobalFree"},
    {2151, "GlobalLock",                        "KERNEL32.GlobalLock"},
    {2152, "GlobalMemoryStatusEx",              "KERNEL32.GlobalMemoryStatusEx"},
    {2153, "GlobalUnlock",                      "KERNEL32.GlobalUnlock"},
    {2154, "HeapAlloc",                         "KERNEL32.HeapAlloc"},
    {2155, "HeapFree",                          "KERNEL32.HeapFree"},
    {2156, "HeapReAlloc",                       "KERNEL32.HeapReAlloc"},
    {2157, "HeapSize",                          "KERNEL32.HeapSize"},
    {2158, "InitOnceExecuteOnce",               "KERNEL32.InitOnceExecuteOnce"},
    {2159, "InitializeConditionVariable",       "KERNEL32.InitializeConditionVariable"},
    {2160, "InitializeCriticalSection",         "KERNEL32.InitializeCriticalSection"},
    {2161, "InitializeCriticalSectionAndSpinCount", "KERNEL32.InitializeCriticalSectionAndSpinCount"},
    {2162, "InitializeCriticalSectionEx",       "KERNEL32.InitializeCriticalSectionEx"},
    {2163, "InitializeSListHead",               "KERNEL32.InitializeSListHead"},
    {2164, "InitializeSRWLock",                 "KERNEL32.InitializeSRWLock"},
    {2165, "InterlockedPushEntrySList",         "KERNEL32.InterlockedPushEntrySList"},
    {2166, "IsBadReadPtr",                      "KERNEL32.IsBadReadPtr"},
    {2167, "IsDebuggerPresent",                 "KERNEL32.IsDebuggerPresent"},
    {2168, "IsProcessorFeaturePresent",         "KERNEL32.IsProcessorFeaturePresent"},
    {2169, "IsValidCodePage",                   "KERNEL32.IsValidCodePage"},
    {2170, "IsValidLocale",                     "KERNEL32.IsValidLocale"},
    {2171, "K32GetModuleFileNameExA",           "KERNEL32.K32GetModuleFileNameExA"},
    {2172, "K32GetProcessImageFileNameA",       "KERNEL32.K32GetProcessImageFileNameA"},
    {2173, "K32GetProcessImageFileNameW",       "KERNEL32.K32GetProcessImageFileNameW"},
    {2174, "K32GetProcessMemoryInfo",           "KERNEL32.K32GetProcessMemoryInfo"},
    {2175, "LCIDToLocaleName",                  "KERNEL32.LCIDToLocaleName"},
    {2176, "LCMapStringEx",                     "KERNEL32.LCMapStringEx"},
    {2177, "LCMapStringW",                      "KERNEL32.LCMapStringW"},
    {2178, "LeaveCriticalSection",              "KERNEL32.LeaveCriticalSection"},
    {2179, "LoadLibraryA",                      "KERNEL32.LoadLibraryA"},
    {2180, "LoadLibraryExW",                    "KERNEL32.LoadLibraryExW"},
    {2181, "LoadLibraryW",                      "KERNEL32.LoadLibraryW"},
    {2182, "LoadResource",                      "KERNEL32.LoadResource"},
    {2183, "LocalAlloc",                        "KERNEL32.LocalAlloc"},
    {2184, "LocalFree",                         "KERNEL32.LocalFree"},
    {2185, "LockResource",                      "KERNEL32.LockResource"},
    {2186, "MapViewOfFile",                     "KERNEL32.MapViewOfFile"},
    {2187, "Module32First",                     "KERNEL32.Module32First"},
    {2188, "Module32FirstW",                    "KERNEL32.Module32FirstW"},
    {2189, "Module32Next",                      "KERNEL32.Module32Next"},
    {2190, "Module32NextW",                     "KERNEL32.Module32NextW"},
    {2191, "MoveFileExA",                       "KERNEL32.MoveFileExA"},
    {2192, "MoveFileW",                         "KERNEL32.MoveFileW"},
    {2193, "MultiByteToWideChar",               "KERNEL32.MultiByteToWideChar"},
    {2194, "OpenFile",                          "KERNEL32.OpenFile"},
    {2195, "OpenMutexW",                        "KERNEL32.OpenMutexW"},
    {2196, "OpenProcess",                       "KERNEL32.OpenProcess"},
    {2197, "OpenThread",                        "KERNEL32.OpenThread"},
    {2198, "OutputDebugStringA",                "KERNEL32.OutputDebugStringA"},
    {2199, "OutputDebugStringW",                "KERNEL32.OutputDebugStringW"},
    {2200, "PeekNamedPipe",                     "KERNEL32.PeekNamedPipe"},
    {2201, "PostQueuedCompletionStatus",        "KERNEL32.PostQueuedCompletionStatus"},
    {2202, "Process32FirstW",                   "KERNEL32.Process32FirstW"},
    {2203, "Process32NextW",                    "KERNEL32.Process32NextW"},
    {2204, "QueryPerformanceCounter",           "KERNEL32.QueryPerformanceCounter"},
    {2205, "QueryPerformanceFrequency",         "KERNEL32.QueryPerformanceFrequency"},
    {2206, "RaiseException",                    "KERNEL32.RaiseException"},
    {2207, "ReadConsoleW",                      "KERNEL32.ReadConsoleW"},
    {2208, "ReadDirectoryChangesW",             "KERNEL32.ReadDirectoryChangesW"},
    {2209, "ReadFile",                          "KERNEL32.ReadFile"},
    {2210, "ReadProcessMemory",                 "KERNEL32.ReadProcessMemory"},
    {2211, "ReleaseMutex",                      "KERNEL32.ReleaseMutex"},
    {2212, "ReleaseSRWLockExclusive",           "KERNEL32.ReleaseSRWLockExclusive"},
    {2213, "ReleaseSRWLockShared",              "KERNEL32.ReleaseSRWLockShared"},
    {2214, "ReleaseSemaphore",                  "KERNEL32.ReleaseSemaphore"},
    {2215, "RemoveDirectoryW",                  "KERNEL32.RemoveDirectoryW"},
    {2216, "ResetEvent",                        "KERNEL32.ResetEvent"},
    {2217, "ResumeThread",                      "KERNEL32.ResumeThread"},
    {2218, "RtlCaptureContext",                 "KERNEL32.RtlCaptureContext"},
    {2219, "RtlCaptureStackBackTrace",          "KERNEL32.RtlCaptureStackBackTrace"},
    {2220, "RtlLookupFunctionEntry",            "KERNEL32.RtlLookupFunctionEntry"},
    {2221, "RtlPcToFileHeader",                 "KERNEL32.RtlPcToFileHeader"},
    {2222, "RtlUnwind",                         "KERNEL32.RtlUnwind"},
    {2223, "RtlUnwindEx",                       "KERNEL32.RtlUnwindEx"},
    {2224, "RtlVirtualUnwind",                  "KERNEL32.RtlVirtualUnwind"},
    {2225, "SetConsoleCtrlHandler",             "KERNEL32.SetConsoleCtrlHandler"},
    {2226, "SetConsoleTextAttribute",           "KERNEL32.SetConsoleTextAttribute"},
    {2227, "SetConsoleTitleA",                  "KERNEL32.SetConsoleTitleA"},
    {2228, "SetCurrentDirectoryW",              "KERNEL32.SetCurrentDirectoryW"},
    {2229, "SetDllDirectoryW",                  "KERNEL32.SetDllDirectoryW"},
    {2230, "SetEndOfFile",                      "KERNEL32.SetEndOfFile"},
    {2231, "SetEnvironmentVariableW",           "KERNEL32.SetEnvironmentVariableW"},
    {2232, "SetEvent",                          "KERNEL32.SetEvent"},
    {2233, "SetFileAttributesW",                "KERNEL32.SetFileAttributesW"},
    {2234, "SetFilePointer",                    "KERNEL32.SetFilePointer"},
    {2235, "SetFilePointerEx",                  "KERNEL32.SetFilePointerEx"},
    {2236, "SetLastError",                      "KERNEL32.SetLastError"},
    {2237, "SetStdHandle",                      "KERNEL32.SetStdHandle"},
    {2238, "SetThreadAffinityMask",             "KERNEL32.SetThreadAffinityMask"},
    {2239, "SetThreadDescription",              "KERNEL32.SetThreadDescription"},
    {2240, "SetThreadIdealProcessor",           "KERNEL32.SetThreadIdealProcessor"},
    {2241, "SetThreadPriority",                 "KERNEL32.SetThreadPriority"},
    {2242, "SetUnhandledExceptionFilter",       "KERNEL32.SetUnhandledExceptionFilter"},
    {2243, "SetWaitableTimer",                  "KERNEL32.SetWaitableTimer"},
    {2244, "SizeofResource",                    "KERNEL32.SizeofResource"},
    {2245, "Sleep",                             "KERNEL32.Sleep"},
    {2246, "SleepConditionVariableCS",          "KERNEL32.SleepConditionVariableCS"},
    {2247, "SleepConditionVariableSRW",         "KERNEL32.SleepConditionVariableSRW"},
    {2248, "SleepEx",                           "KERNEL32.SleepEx"},
    {2249, "SuspendThread",                     "KERNEL32.SuspendThread"},
    {2250, "SwitchToThread",                    "KERNEL32.SwitchToThread"},
    {2251, "SystemTimeToFileTime",              "KERNEL32.SystemTimeToFileTime"},
    {2252, "SystemTimeToTzSpecificLocalTime",   "KERNEL32.SystemTimeToTzSpecificLocalTime"},
    {2253, "TerminateProcess",                  "KERNEL32.TerminateProcess"},
    {2254, "TerminateThread",                   "KERNEL32.TerminateThread"},
    {2255, "Thread32First",                     "KERNEL32.Thread32First"},
    {2256, "Thread32Next",                      "KERNEL32.Thread32Next"},
    {2257, "TlsAlloc",                          "KERNEL32.TlsAlloc"},
    {2258, "TlsFree",                           "KERNEL32.TlsFree"},
    {2259, "TlsGetValue",                       "KERNEL32.TlsGetValue"},
    {2260, "TlsSetValue",                       "KERNEL32.TlsSetValue"},
    {2261, "TryAcquireSRWLockExclusive",        "KERNEL32.TryAcquireSRWLockExclusive"},
    {2262, "TryEnterCriticalSection",           "KERNEL32.TryEnterCriticalSection"},
    {2263, "UnhandledExceptionFilter",          "KERNEL32.UnhandledExceptionFilter"},
    {2264, "UnmapViewOfFile",                   "KERNEL32.UnmapViewOfFile"},
    {2265, "VerSetConditionMask",               "KERNEL32.VerSetConditionMask"},
    {2266, "VerifyVersionInfoA",                "KERNEL32.VerifyVersionInfoA"},
    {2267, "VerifyVersionInfoW",                "KERNEL32.VerifyVersionInfoW"},
    {2268, "VirtualAlloc",                      "KERNEL32.VirtualAlloc"},
    {2269, "VirtualFree",                       "KERNEL32.VirtualFree"},
    {2270, "VirtualProtect",                    "KERNEL32.VirtualProtect"},
    {2271, "VirtualQuery",                      "KERNEL32.VirtualQuery"},
    {2272, "WaitForSingleObject",               "KERNEL32.WaitForSingleObject"},
    {2273, "WaitForSingleObjectEx",             "KERNEL32.WaitForSingleObjectEx"},
    {2274, "WakeAllConditionVariable",          "KERNEL32.WakeAllConditionVariable"},
    {2275, "WakeConditionVariable",             "KERNEL32.WakeConditionVariable"},
    {2276, "WideCharToMultiByte",               "KERNEL32.WideCharToMultiByte"},
    {2277, "WriteConsoleA",                     "KERNEL32.WriteConsoleA"},
    {2278, "WriteConsoleW",                     "KERNEL32.WriteConsoleW"},
    {2279, "WriteFile",                         "KERNEL32.WriteFile"},
    {2280, "__C_specific_handler",              "KERNEL32.__C_specific_handler"},
    {2281, "lstrcmpA",                          "KERNEL32.lstrcmpA"},
};

static const size_t s_fwd_count =
    sizeof(s_fwd_table) / sizeof(s_fwd_table[0]);

size_t ol_cr_kernel32_fwd_count(void) {
    return s_fwd_count;
}

const ol_cr_k32_fwd_t *ol_cr_kernel32_fwd_table(void) {
    return s_fwd_table;
}

/* ── Platform command-line fallback ─────────────────────────────────── */

#ifdef _WIN32
static wchar_t *platform_GetCommandLineW(void) {
    return ::GetCommandLineW();
}
static char *platform_GetCommandLineA(void) {
    return ::GetCommandLineA();
}
#else
static wchar_t s_fallback_w[] = L"";
static char    s_fallback_a[] = "";
static wchar_t *platform_GetCommandLineW(void) { return s_fallback_w; }
static char    *platform_GetCommandLineA(void) { return s_fallback_a; }
#endif

/* ── Module state ───────────────────────────────────────────────────── */

static const ol_cr_bindings_t *s_bindings = nullptr;

/* ── Command-line overrides ─────────────────────────────────────────── */

wchar_t *ol_cr_k32_GetCommandLineW(void) {
    if (s_bindings) {
        auto *p = static_cast<wchar_t *>(
            ol_cr_bindings_get_var(s_bindings,
                                   "game.var.launch_command_line_w"));
        if (p) return p;
    }
    return platform_GetCommandLineW();
}

char *ol_cr_k32_GetCommandLineA(void) {
    if (s_bindings) {
        auto *p = static_cast<char *>(
            ol_cr_bindings_get_var(s_bindings,
                                   "game.var.launch_command_line_a"));
        if (p) return p;
    }
    return platform_GetCommandLineA();
}

/* ── Module-path overrides ──────────────────────────────────────────── */

// Copies src into buf with GetModuleFileName's truncation rules.
template <typename C>
static uint32_t copy_module_path(const C *src, C *buf, uint32_t size) {
    size_t len = 0;
    while (src[len]) ++len;
    if (!buf || size == 0) {
#ifdef _WIN32
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
#endif
        return 0;
    }
    if (len < size) {
        std::memcpy(buf, src, (len + 1) * sizeof(C));
        return static_cast<uint32_t>(len);
    }
    std::memcpy(buf, src, (size - 1) * sizeof(C));
    buf[size - 1] = 0;
#ifdef _WIN32
    SetLastError(ERROR_INSUFFICIENT_BUFFER);
#endif
    return size;
}

// The game's own module (null handle or the process image) reports the host's game module path.
static bool is_game_module(void *module) {
#ifdef _WIN32
    return !module || module == static_cast<void *>(GetModuleHandleW(nullptr));
#else
    return !module;
#endif
}

uint32_t ol_cr_k32_GetModuleFileNameW(void *module, wchar_t *buf, uint32_t size) {
    if (s_bindings && is_game_module(module)) {
        auto *p = static_cast<const wchar_t *>(
            ol_cr_bindings_get_var(s_bindings, "game.var.launch_module_path_w"));
        if (p) return copy_module_path(p, buf, size);
    }
#ifdef _WIN32
    return ::GetModuleFileNameW(static_cast<HMODULE>(module), buf, size);
#else
    return copy_module_path(L"", buf, size);
#endif
}

uint32_t ol_cr_k32_GetModuleFileNameA(void *module, char *buf, uint32_t size) {
    if (s_bindings && is_game_module(module)) {
        auto *p = static_cast<const char *>(
            ol_cr_bindings_get_var(s_bindings, "game.var.launch_module_path_a"));
        if (p) return copy_module_path(p, buf, size);
    }
#ifdef _WIN32
    return ::GetModuleFileNameA(static_cast<HMODULE>(module), buf, size);
#else
    return copy_module_path("", buf, size);
#endif
}

/* ── Forwarder stub for non-Windows export-table population ─────────── */

static void k32_fwd_stub(void) {}

/* ── Registration ───────────────────────────────────────────────────── */

void ol_cr_register_kernel32(ol_cr_export_table_t *exports,
                             const ol_cr_bindings_t *bindings) {
    if (!exports) return;
    s_bindings = bindings;

    for (size_t i = 0; i < s_fwd_count; ++i) {
        void (*fp)(void) = nullptr;
#ifdef _WIN32
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        if (k32)
            fp = reinterpret_cast<void (*)(void)>(
                GetProcAddress(k32, s_fwd_table[i].name));
#endif
        if (!fp) fp = &k32_fwd_stub;
        ol_cr_export_table_register(exports, s_fwd_table[i].ordinal,
                                    s_fwd_table[i].name, fp);
    }

    ol_cr_export_table_register(
        exports, 2073, "GetCommandLineA",
        reinterpret_cast<void (*)(void)>(&ol_cr_k32_GetCommandLineA));
    ol_cr_export_table_register(
        exports, 2074, "GetCommandLineW",
        reinterpret_cast<void (*)(void)>(&ol_cr_k32_GetCommandLineW));
    ol_cr_export_table_register(
        exports, 2108, "GetModuleFileNameA",
        reinterpret_cast<void (*)(void)>(&ol_cr_k32_GetModuleFileNameA));
    ol_cr_export_table_register(
        exports, 2109, "GetModuleFileNameW",
        reinterpret_cast<void (*)(void)>(&ol_cr_k32_GetModuleFileNameW));
}
