# D2RCore compatibility spec — group 03: KERNEL32 forwarders + command-line and module-path overrides

Scope: the 271 exports of the D2RCore 1.3.1-beta KERNEL32 group. OpenLoader implements them as 267
pure forwarders to the same-named KERNEL32 function, 2 command-line override exports and 2
module-path override exports.
Implementation directory: `compat/d2rcore/kernel32/` inside `OpenLoaderCompatCore.dll`.

## 0. Conventions

- **Interface facts.** Names, ordinals and forwarder targets come from the export table of
  D2RCore.dll 1.3.1-beta.
- **Normative text.** Every rule in this document is normative.
- **Game-side dependencies** are named only through the binding registry, using neutral names:
  `game.fn.<name>` for a game function, `game.var.<name>` for a game global, `game.field.<name>` for
  a field of a game object, and `game.const.<name>` for a game-defined constant. The host fills each
  binding from its own manifest. Section 4 lists every binding.
- **Platform**: x64 Windows only. On x64, `__cdecl` and `__fastcall` both mean the Microsoft x64
  calling convention.

### 0.1 Why these exports exist

The game image imports 271 KERNEL32 API names **from `D2RCore.dll`**, not from `kernel32.dll`
directly.  One of the game image's import descriptors names `D2RCore.dll` and lists 271 entries by
name.  When the launcher binds the game's imports, it resolves each name against D2RCore's export
table.  For 269 of them, the export table contains a PE forwarder string `KERNEL32.<Name>`, so the
OS loader resolves the forwarder to the real KERNEL32 function and writes that address into the
game's import address table.  For the remaining 2 (`GetCommandLineA` and `GetCommandLineW`), the
export table points at code inside D2RCore that returns the session's launch command line instead of
the process's real command line.  OpenLoader also overrides `GetModuleFileNameA` and
`GetModuleFileNameW` (section 2a), which D2RCore forwards: D2RCore's launcher sits in the game
directory, while OpenLoader's launcher does not.

### 0.2 Scope exclusions

- **Volume information.** `GetVolumeInformationW` (ordinal 2147) is a pure forward, unchanged.
  This spec does not describe what it returns, how the game uses its result, or any relationship to
  licences or volume serials.  Those topics are out of scope.
- **Licence and authentication.** This group does not touch any licence file, any authentication
  record, or any DRM mechanism.

---

## 1. KERNEL32 forwarders (267 exports)

Every export in this section is a **pure forward to the same-named KERNEL32 function, unchanged.**

A "pure forward" means:

1. The D2RCore export table entry is a PE forwarder string of the form `KERNEL32.<Name>`.
2. The OS loader resolves this to the KERNEL32 function at DLL load time.
3. No code in D2RCore runs when the game calls the forwarded function.
4. All arguments pass through to KERNEL32 unchanged.
5. The return value and any output parameters come from KERNEL32 unchanged.
6. `GetLastError` state is not affected by the forward itself.

An implementation of this group emits the same PE forwarder strings in its export table.  The
implementation does not wrap, intercept, log, filter or modify any forwarded call.

### 1.1 Complete forwarding table

267 entries.  Ordinals 2040–2042 are the launcher handoff group (group 01) and are not part of this
table.  Ordinals 2073–2074 are command-line overrides (section 2) and ordinals 2108–2109 are
module-path overrides (section 2a); neither pair is a forward.

| Ord | Export name | Forwarder target |
|---|---|---|
| 2008 | `AcquireSRWLockExclusive` | `KERNEL32.AcquireSRWLockExclusive` |
| 2009 | `AcquireSRWLockShared` | `KERNEL32.AcquireSRWLockShared` |
| 2010 | `ActivateActCtx` | `KERNEL32.ActivateActCtx` |
| 2011 | `AddVectoredExceptionHandler` | `KERNEL32.AddVectoredExceptionHandler` |
| 2012 | `AllocConsole` | `KERNEL32.AllocConsole` |
| 2013 | `AttachConsole` | `KERNEL32.AttachConsole` |
| 2014 | `CancelIoEx` | `KERNEL32.CancelIoEx` |
| 2015 | `CloseHandle` | `KERNEL32.CloseHandle` |
| 2016 | `CompareStringEx` | `KERNEL32.CompareStringEx` |
| 2017 | `CompareStringW` | `KERNEL32.CompareStringW` |
| 2018 | `CopyFileW` | `KERNEL32.CopyFileW` |
| 2019 | `CreateActCtxW` | `KERNEL32.CreateActCtxW` |
| 2020 | `CreateDirectoryW` | `KERNEL32.CreateDirectoryW` |
| 2021 | `CreateEventA` | `KERNEL32.CreateEventA` |
| 2022 | `CreateEventW` | `KERNEL32.CreateEventW` |
| 2023 | `CreateFileA` | `KERNEL32.CreateFileA` |
| 2024 | `CreateFileMappingA` | `KERNEL32.CreateFileMappingA` |
| 2025 | `CreateFileMappingW` | `KERNEL32.CreateFileMappingW` |
| 2026 | `CreateFileW` | `KERNEL32.CreateFileW` |
| 2027 | `CreateIoCompletionPort` | `KERNEL32.CreateIoCompletionPort` |
| 2028 | `CreateMutexA` | `KERNEL32.CreateMutexA` |
| 2029 | `CreateMutexW` | `KERNEL32.CreateMutexW` |
| 2030 | `CreateProcessW` | `KERNEL32.CreateProcessW` |
| 2031 | `CreateSemaphoreA` | `KERNEL32.CreateSemaphoreA` |
| 2032 | `CreateSemaphoreExA` | `KERNEL32.CreateSemaphoreExA` |
| 2033 | `CreateSemaphoreExW` | `KERNEL32.CreateSemaphoreExW` |
| 2034 | `CreateSemaphoreW` | `KERNEL32.CreateSemaphoreW` |
| 2035 | `CreateThread` | `KERNEL32.CreateThread` |
| 2036 | `CreateTimerQueue` | `KERNEL32.CreateTimerQueue` |
| 2037 | `CreateTimerQueueTimer` | `KERNEL32.CreateTimerQueueTimer` |
| 2038 | `CreateToolhelp32Snapshot` | `KERNEL32.CreateToolhelp32Snapshot` |
| 2039 | `CreateWaitableTimerA` | `KERNEL32.CreateWaitableTimerA` |
| 2043 | `DeactivateActCtx` | `KERNEL32.DeactivateActCtx` |
| 2044 | `DebugBreak` | `KERNEL32.DebugBreak` |
| 2045 | `DecodePointer` | `KERNEL32.DecodePointer` |
| 2046 | `DeleteCriticalSection` | `KERNEL32.DeleteCriticalSection` |
| 2047 | `DeleteFileW` | `KERNEL32.DeleteFileW` |
| 2048 | `DeleteTimerQueueTimer` | `KERNEL32.DeleteTimerQueueTimer` |
| 2049 | `DuplicateHandle` | `KERNEL32.DuplicateHandle` |
| 2050 | `EncodePointer` | `KERNEL32.EncodePointer` |
| 2051 | `EnterCriticalSection` | `KERNEL32.EnterCriticalSection` |
| 2052 | `EnumSystemLocalesW` | `KERNEL32.EnumSystemLocalesW` |
| 2053 | `ExitProcess` | `KERNEL32.ExitProcess` |
| 2054 | `ExitThread` | `KERNEL32.ExitThread` |
| 2055 | `FileTimeToLocalFileTime` | `KERNEL32.FileTimeToLocalFileTime` |
| 2056 | `FileTimeToSystemTime` | `KERNEL32.FileTimeToSystemTime` |
| 2057 | `FindClose` | `KERNEL32.FindClose` |
| 2058 | `FindFirstFileExW` | `KERNEL32.FindFirstFileExW` |
| 2059 | `FindFirstFileW` | `KERNEL32.FindFirstFileW` |
| 2060 | `FindNextFileW` | `KERNEL32.FindNextFileW` |
| 2061 | `FindResourceW` | `KERNEL32.FindResourceW` |
| 2062 | `FlushFileBuffers` | `KERNEL32.FlushFileBuffers` |
| 2063 | `FlushInstructionCache` | `KERNEL32.FlushInstructionCache` |
| 2064 | `FlushViewOfFile` | `KERNEL32.FlushViewOfFile` |
| 2065 | `FormatMessageA` | `KERNEL32.FormatMessageA` |
| 2066 | `FormatMessageW` | `KERNEL32.FormatMessageW` |
| 2067 | `FreeEnvironmentStringsW` | `KERNEL32.FreeEnvironmentStringsW` |
| 2068 | `FreeLibrary` | `KERNEL32.FreeLibrary` |
| 2069 | `FreeLibraryAndExitThread` | `KERNEL32.FreeLibraryAndExitThread` |
| 2070 | `FreeResource` | `KERNEL32.FreeResource` |
| 2071 | `GetACP` | `KERNEL32.GetACP` |
| 2072 | `GetCPInfo` | `KERNEL32.GetCPInfo` |
| 2075 | `GetComputerNameExW` | `KERNEL32.GetComputerNameExW` |
| 2076 | `GetComputerNameW` | `KERNEL32.GetComputerNameW` |
| 2077 | `GetConsoleMode` | `KERNEL32.GetConsoleMode` |
| 2078 | `GetConsoleOutputCP` | `KERNEL32.GetConsoleOutputCP` |
| 2079 | `GetConsoleWindow` | `KERNEL32.GetConsoleWindow` |
| 2080 | `GetCurrentDirectoryW` | `KERNEL32.GetCurrentDirectoryW` |
| 2081 | `GetCurrentProcess` | `KERNEL32.GetCurrentProcess` |
| 2082 | `GetCurrentProcessId` | `KERNEL32.GetCurrentProcessId` |
| 2083 | `GetCurrentThread` | `KERNEL32.GetCurrentThread` |
| 2084 | `GetCurrentThreadId` | `KERNEL32.GetCurrentThreadId` |
| 2085 | `GetDateFormatW` | `KERNEL32.GetDateFormatW` |
| 2086 | `GetDiskFreeSpaceW` | `KERNEL32.GetDiskFreeSpaceW` |
| 2087 | `GetDriveTypeW` | `KERNEL32.GetDriveTypeW` |
| 2088 | `GetEnvironmentStringsW` | `KERNEL32.GetEnvironmentStringsW` |
| 2089 | `GetEnvironmentVariableA` | `KERNEL32.GetEnvironmentVariableA` |
| 2090 | `GetEnvironmentVariableW` | `KERNEL32.GetEnvironmentVariableW` |
| 2091 | `GetExitCodeProcess` | `KERNEL32.GetExitCodeProcess` |
| 2092 | `GetFileAttributesExA` | `KERNEL32.GetFileAttributesExA` |
| 2093 | `GetFileAttributesExW` | `KERNEL32.GetFileAttributesExW` |
| 2094 | `GetFileAttributesW` | `KERNEL32.GetFileAttributesW` |
| 2095 | `GetFileInformationByHandle` | `KERNEL32.GetFileInformationByHandle` |
| 2096 | `GetFileInformationByHandleEx` | `KERNEL32.GetFileInformationByHandleEx` |
| 2097 | `GetFileSize` | `KERNEL32.GetFileSize` |
| 2098 | `GetFileSizeEx` | `KERNEL32.GetFileSizeEx` |
| 2099 | `GetFileTime` | `KERNEL32.GetFileTime` |
| 2100 | `GetFileType` | `KERNEL32.GetFileType` |
| 2101 | `GetFullPathNameW` | `KERNEL32.GetFullPathNameW` |
| 2102 | `GetLastError` | `KERNEL32.GetLastError` |
| 2103 | `GetLocalTime` | `KERNEL32.GetLocalTime` |
| 2104 | `GetLocaleInfoA` | `KERNEL32.GetLocaleInfoA` |
| 2105 | `GetLocaleInfoEx` | `KERNEL32.GetLocaleInfoEx` |
| 2106 | `GetLocaleInfoW` | `KERNEL32.GetLocaleInfoW` |
| 2107 | `GetLogicalProcessorInformationEx` | `KERNEL32.GetLogicalProcessorInformationEx` |
| 2110 | `GetModuleHandleA` | `KERNEL32.GetModuleHandleA` |
| 2111 | `GetModuleHandleExW` | `KERNEL32.GetModuleHandleExW` |
| 2112 | `GetModuleHandleW` | `KERNEL32.GetModuleHandleW` |
| 2113 | `GetNativeSystemInfo` | `KERNEL32.GetNativeSystemInfo` |
| 2114 | `GetOEMCP` | `KERNEL32.GetOEMCP` |
| 2115 | `GetOverlappedResult` | `KERNEL32.GetOverlappedResult` |
| 2116 | `GetProcAddress` | `KERNEL32.GetProcAddress` |
| 2117 | `GetProcessAffinityMask` | `KERNEL32.GetProcessAffinityMask` |
| 2118 | `GetProcessHeap` | `KERNEL32.GetProcessHeap` |
| 2119 | `GetProcessId` | `KERNEL32.GetProcessId` |
| 2120 | `GetProcessIdOfThread` | `KERNEL32.GetProcessIdOfThread` |
| 2121 | `GetProcessTimes` | `KERNEL32.GetProcessTimes` |
| 2122 | `GetQueuedCompletionStatusEx` | `KERNEL32.GetQueuedCompletionStatusEx` |
| 2123 | `GetStartupInfoW` | `KERNEL32.GetStartupInfoW` |
| 2124 | `GetStdHandle` | `KERNEL32.GetStdHandle` |
| 2125 | `GetStringTypeW` | `KERNEL32.GetStringTypeW` |
| 2126 | `GetSystemDefaultLangID` | `KERNEL32.GetSystemDefaultLangID` |
| 2127 | `GetSystemDirectoryA` | `KERNEL32.GetSystemDirectoryA` |
| 2128 | `GetSystemDirectoryW` | `KERNEL32.GetSystemDirectoryW` |
| 2129 | `GetSystemInfo` | `KERNEL32.GetSystemInfo` |
| 2130 | `GetSystemPowerStatus` | `KERNEL32.GetSystemPowerStatus` |
| 2131 | `GetSystemTimeAsFileTime` | `KERNEL32.GetSystemTimeAsFileTime` |
| 2132 | `GetSystemTimes` | `KERNEL32.GetSystemTimes` |
| 2133 | `GetTempPathW` | `KERNEL32.GetTempPathW` |
| 2134 | `GetThreadContext` | `KERNEL32.GetThreadContext` |
| 2135 | `GetThreadDescription` | `KERNEL32.GetThreadDescription` |
| 2136 | `GetThreadId` | `KERNEL32.GetThreadId` |
| 2137 | `GetThreadLocale` | `KERNEL32.GetThreadLocale` |
| 2138 | `GetThreadPriority` | `KERNEL32.GetThreadPriority` |
| 2139 | `GetTickCount` | `KERNEL32.GetTickCount` |
| 2140 | `GetTickCount64` | `KERNEL32.GetTickCount64` |
| 2141 | `GetTimeFormatW` | `KERNEL32.GetTimeFormatW` |
| 2142 | `GetTimeZoneInformation` | `KERNEL32.GetTimeZoneInformation` |
| 2143 | `GetUserDefaultLCID` | `KERNEL32.GetUserDefaultLCID` |
| 2144 | `GetUserDefaultLangID` | `KERNEL32.GetUserDefaultLangID` |
| 2145 | `GetVersionExA` | `KERNEL32.GetVersionExA` |
| 2146 | `GetVersionExW` | `KERNEL32.GetVersionExW` |
| 2147 | `GetVolumeInformationW` | `KERNEL32.GetVolumeInformationW` |
| 2148 | `GetVolumePathNameW` | `KERNEL32.GetVolumePathNameW` |
| 2149 | `GlobalAlloc` | `KERNEL32.GlobalAlloc` |
| 2150 | `GlobalFree` | `KERNEL32.GlobalFree` |
| 2151 | `GlobalLock` | `KERNEL32.GlobalLock` |
| 2152 | `GlobalMemoryStatusEx` | `KERNEL32.GlobalMemoryStatusEx` |
| 2153 | `GlobalUnlock` | `KERNEL32.GlobalUnlock` |
| 2154 | `HeapAlloc` | `KERNEL32.HeapAlloc` |
| 2155 | `HeapFree` | `KERNEL32.HeapFree` |
| 2156 | `HeapReAlloc` | `KERNEL32.HeapReAlloc` |
| 2157 | `HeapSize` | `KERNEL32.HeapSize` |
| 2158 | `InitOnceExecuteOnce` | `KERNEL32.InitOnceExecuteOnce` |
| 2159 | `InitializeConditionVariable` | `KERNEL32.InitializeConditionVariable` |
| 2160 | `InitializeCriticalSection` | `KERNEL32.InitializeCriticalSection` |
| 2161 | `InitializeCriticalSectionAndSpinCount` | `KERNEL32.InitializeCriticalSectionAndSpinCount` |
| 2162 | `InitializeCriticalSectionEx` | `KERNEL32.InitializeCriticalSectionEx` |
| 2163 | `InitializeSListHead` | `KERNEL32.InitializeSListHead` |
| 2164 | `InitializeSRWLock` | `KERNEL32.InitializeSRWLock` |
| 2165 | `InterlockedPushEntrySList` | `KERNEL32.InterlockedPushEntrySList` |
| 2166 | `IsBadReadPtr` | `KERNEL32.IsBadReadPtr` |
| 2167 | `IsDebuggerPresent` | `KERNEL32.IsDebuggerPresent` |
| 2168 | `IsProcessorFeaturePresent` | `KERNEL32.IsProcessorFeaturePresent` |
| 2169 | `IsValidCodePage` | `KERNEL32.IsValidCodePage` |
| 2170 | `IsValidLocale` | `KERNEL32.IsValidLocale` |
| 2171 | `K32GetModuleFileNameExA` | `KERNEL32.K32GetModuleFileNameExA` |
| 2172 | `K32GetProcessImageFileNameA` | `KERNEL32.K32GetProcessImageFileNameA` |
| 2173 | `K32GetProcessImageFileNameW` | `KERNEL32.K32GetProcessImageFileNameW` |
| 2174 | `K32GetProcessMemoryInfo` | `KERNEL32.K32GetProcessMemoryInfo` |
| 2175 | `LCIDToLocaleName` | `KERNEL32.LCIDToLocaleName` |
| 2176 | `LCMapStringEx` | `KERNEL32.LCMapStringEx` |
| 2177 | `LCMapStringW` | `KERNEL32.LCMapStringW` |
| 2178 | `LeaveCriticalSection` | `KERNEL32.LeaveCriticalSection` |
| 2179 | `LoadLibraryA` | `KERNEL32.LoadLibraryA` |
| 2180 | `LoadLibraryExW` | `KERNEL32.LoadLibraryExW` |
| 2181 | `LoadLibraryW` | `KERNEL32.LoadLibraryW` |
| 2182 | `LoadResource` | `KERNEL32.LoadResource` |
| 2183 | `LocalAlloc` | `KERNEL32.LocalAlloc` |
| 2184 | `LocalFree` | `KERNEL32.LocalFree` |
| 2185 | `LockResource` | `KERNEL32.LockResource` |
| 2186 | `MapViewOfFile` | `KERNEL32.MapViewOfFile` |
| 2187 | `Module32First` | `KERNEL32.Module32First` |
| 2188 | `Module32FirstW` | `KERNEL32.Module32FirstW` |
| 2189 | `Module32Next` | `KERNEL32.Module32Next` |
| 2190 | `Module32NextW` | `KERNEL32.Module32NextW` |
| 2191 | `MoveFileExA` | `KERNEL32.MoveFileExA` |
| 2192 | `MoveFileW` | `KERNEL32.MoveFileW` |
| 2193 | `MultiByteToWideChar` | `KERNEL32.MultiByteToWideChar` |
| 2194 | `OpenFile` | `KERNEL32.OpenFile` |
| 2195 | `OpenMutexW` | `KERNEL32.OpenMutexW` |
| 2196 | `OpenProcess` | `KERNEL32.OpenProcess` |
| 2197 | `OpenThread` | `KERNEL32.OpenThread` |
| 2198 | `OutputDebugStringA` | `KERNEL32.OutputDebugStringA` |
| 2199 | `OutputDebugStringW` | `KERNEL32.OutputDebugStringW` |
| 2200 | `PeekNamedPipe` | `KERNEL32.PeekNamedPipe` |
| 2201 | `PostQueuedCompletionStatus` | `KERNEL32.PostQueuedCompletionStatus` |
| 2202 | `Process32FirstW` | `KERNEL32.Process32FirstW` |
| 2203 | `Process32NextW` | `KERNEL32.Process32NextW` |
| 2204 | `QueryPerformanceCounter` | `KERNEL32.QueryPerformanceCounter` |
| 2205 | `QueryPerformanceFrequency` | `KERNEL32.QueryPerformanceFrequency` |
| 2206 | `RaiseException` | `KERNEL32.RaiseException` |
| 2207 | `ReadConsoleW` | `KERNEL32.ReadConsoleW` |
| 2208 | `ReadDirectoryChangesW` | `KERNEL32.ReadDirectoryChangesW` |
| 2209 | `ReadFile` | `KERNEL32.ReadFile` |
| 2210 | `ReadProcessMemory` | `KERNEL32.ReadProcessMemory` |
| 2211 | `ReleaseMutex` | `KERNEL32.ReleaseMutex` |
| 2212 | `ReleaseSRWLockExclusive` | `KERNEL32.ReleaseSRWLockExclusive` |
| 2213 | `ReleaseSRWLockShared` | `KERNEL32.ReleaseSRWLockShared` |
| 2214 | `ReleaseSemaphore` | `KERNEL32.ReleaseSemaphore` |
| 2215 | `RemoveDirectoryW` | `KERNEL32.RemoveDirectoryW` |
| 2216 | `ResetEvent` | `KERNEL32.ResetEvent` |
| 2217 | `ResumeThread` | `KERNEL32.ResumeThread` |
| 2218 | `RtlCaptureContext` | `KERNEL32.RtlCaptureContext` |
| 2219 | `RtlCaptureStackBackTrace` | `KERNEL32.RtlCaptureStackBackTrace` |
| 2220 | `RtlLookupFunctionEntry` | `KERNEL32.RtlLookupFunctionEntry` |
| 2221 | `RtlPcToFileHeader` | `KERNEL32.RtlPcToFileHeader` |
| 2222 | `RtlUnwind` | `KERNEL32.RtlUnwind` |
| 2223 | `RtlUnwindEx` | `KERNEL32.RtlUnwindEx` |
| 2224 | `RtlVirtualUnwind` | `KERNEL32.RtlVirtualUnwind` |
| 2225 | `SetConsoleCtrlHandler` | `KERNEL32.SetConsoleCtrlHandler` |
| 2226 | `SetConsoleTextAttribute` | `KERNEL32.SetConsoleTextAttribute` |
| 2227 | `SetConsoleTitleA` | `KERNEL32.SetConsoleTitleA` |
| 2228 | `SetCurrentDirectoryW` | `KERNEL32.SetCurrentDirectoryW` |
| 2229 | `SetDllDirectoryW` | `KERNEL32.SetDllDirectoryW` |
| 2230 | `SetEndOfFile` | `KERNEL32.SetEndOfFile` |
| 2231 | `SetEnvironmentVariableW` | `KERNEL32.SetEnvironmentVariableW` |
| 2232 | `SetEvent` | `KERNEL32.SetEvent` |
| 2233 | `SetFileAttributesW` | `KERNEL32.SetFileAttributesW` |
| 2234 | `SetFilePointer` | `KERNEL32.SetFilePointer` |
| 2235 | `SetFilePointerEx` | `KERNEL32.SetFilePointerEx` |
| 2236 | `SetLastError` | `KERNEL32.SetLastError` |
| 2237 | `SetStdHandle` | `KERNEL32.SetStdHandle` |
| 2238 | `SetThreadAffinityMask` | `KERNEL32.SetThreadAffinityMask` |
| 2239 | `SetThreadDescription` | `KERNEL32.SetThreadDescription` |
| 2240 | `SetThreadIdealProcessor` | `KERNEL32.SetThreadIdealProcessor` |
| 2241 | `SetThreadPriority` | `KERNEL32.SetThreadPriority` |
| 2242 | `SetUnhandledExceptionFilter` | `KERNEL32.SetUnhandledExceptionFilter` |
| 2243 | `SetWaitableTimer` | `KERNEL32.SetWaitableTimer` |
| 2244 | `SizeofResource` | `KERNEL32.SizeofResource` |
| 2245 | `Sleep` | `KERNEL32.Sleep` |
| 2246 | `SleepConditionVariableCS` | `KERNEL32.SleepConditionVariableCS` |
| 2247 | `SleepConditionVariableSRW` | `KERNEL32.SleepConditionVariableSRW` |
| 2248 | `SleepEx` | `KERNEL32.SleepEx` |
| 2249 | `SuspendThread` | `KERNEL32.SuspendThread` |
| 2250 | `SwitchToThread` | `KERNEL32.SwitchToThread` |
| 2251 | `SystemTimeToFileTime` | `KERNEL32.SystemTimeToFileTime` |
| 2252 | `SystemTimeToTzSpecificLocalTime` | `KERNEL32.SystemTimeToTzSpecificLocalTime` |
| 2253 | `TerminateProcess` | `KERNEL32.TerminateProcess` |
| 2254 | `TerminateThread` | `KERNEL32.TerminateThread` |
| 2255 | `Thread32First` | `KERNEL32.Thread32First` |
| 2256 | `Thread32Next` | `KERNEL32.Thread32Next` |
| 2257 | `TlsAlloc` | `KERNEL32.TlsAlloc` |
| 2258 | `TlsFree` | `KERNEL32.TlsFree` |
| 2259 | `TlsGetValue` | `KERNEL32.TlsGetValue` |
| 2260 | `TlsSetValue` | `KERNEL32.TlsSetValue` |
| 2261 | `TryAcquireSRWLockExclusive` | `KERNEL32.TryAcquireSRWLockExclusive` |
| 2262 | `TryEnterCriticalSection` | `KERNEL32.TryEnterCriticalSection` |
| 2263 | `UnhandledExceptionFilter` | `KERNEL32.UnhandledExceptionFilter` |
| 2264 | `UnmapViewOfFile` | `KERNEL32.UnmapViewOfFile` |
| 2265 | `VerSetConditionMask` | `KERNEL32.VerSetConditionMask` |
| 2266 | `VerifyVersionInfoA` | `KERNEL32.VerifyVersionInfoA` |
| 2267 | `VerifyVersionInfoW` | `KERNEL32.VerifyVersionInfoW` |
| 2268 | `VirtualAlloc` | `KERNEL32.VirtualAlloc` |
| 2269 | `VirtualFree` | `KERNEL32.VirtualFree` |
| 2270 | `VirtualProtect` | `KERNEL32.VirtualProtect` |
| 2271 | `VirtualQuery` | `KERNEL32.VirtualQuery` |
| 2272 | `WaitForSingleObject` | `KERNEL32.WaitForSingleObject` |
| 2273 | `WaitForSingleObjectEx` | `KERNEL32.WaitForSingleObjectEx` |
| 2274 | `WakeAllConditionVariable` | `KERNEL32.WakeAllConditionVariable` |
| 2275 | `WakeConditionVariable` | `KERNEL32.WakeConditionVariable` |
| 2276 | `WideCharToMultiByte` | `KERNEL32.WideCharToMultiByte` |
| 2277 | `WriteConsoleA` | `KERNEL32.WriteConsoleA` |
| 2278 | `WriteConsoleW` | `KERNEL32.WriteConsoleW` |
| 2279 | `WriteFile` | `KERNEL32.WriteFile` |
| 2280 | `__C_specific_handler` | `KERNEL32.__C_specific_handler` |
| 2281 | `lstrcmpA` | `KERNEL32.lstrcmpA` |

---

## 2. Command-line overrides (2 exports)

These two exports are **not** PE forwarders.  They contain code that returns the session's launch
command line — a command line constructed by the host (the launcher or the handoff layer) — instead
of the process's real command line.

### 2.1 Launch command line

The **launch command line** is a string the host provides to the compat layer before the game entry
point runs.  It describes the game executable path followed by the launcher's arguments (for
example, `-mod <name>`, `-txt`, `-ns`, or any other switches the host passes through).  The game
uses `GetCommandLineA` and `GetCommandLineW` from D2RCore's exports to read this string, and
therefore sees the host-constructed arguments rather than the real process command line.

The launch command line is set once, during `D2RCore_PrepareGame` (group 01).  It does not change
for the lifetime of the process.

**Format.**  The string is a standard Windows command line: the game executable path, optionally
quoted, followed by a space and the launch arguments.  Example:

    "C:\Games\D2R\D2R.exe" -mod MyMod -txt

The compat layer stores both the wide and ANSI representations.  The ANSI form is a lossy
conversion of the wide form using the process's current code page (the same conversion
`WideCharToMultiByte` with `CP_ACP` would produce).

### 2.2 `GetCommandLineW` (ordinal 2074)

**Convention:** Microsoft x64.

**Signature:** `wchar_t*(void)` — identical to the KERNEL32 `GetCommandLineW`.

**Behaviour.**

1. Returns a pointer to a NUL-terminated wide string containing the session's launch command line
   (section 2.1).
2. The returned pointer is valid for the entire lifetime of the process.
3. Every call returns the same pointer.
4. The caller must not modify the pointed-to buffer.  The buffer is in static or module-lifetime
   storage.

**Edge cases.**

- If `D2RCore_PrepareGame` has not been called (or the launch command line was not set), the export
  falls back to the real KERNEL32 `GetCommandLineW`.
- The returned string is never null.

### 2.3 `GetCommandLineA` (ordinal 2073)

**Convention:** Microsoft x64.

**Signature:** `char*(void)` — identical to the KERNEL32 `GetCommandLineA`.

**Behaviour.**

1. Returns a pointer to a NUL-terminated ANSI string containing the ANSI conversion of the
   session's launch command line (section 2.1).
2. The returned pointer is valid for the entire lifetime of the process.
3. Every call returns the same pointer.
4. The caller must not modify the pointed-to buffer.

**Edge cases.**

- If the launch command line was not set, the export falls back to the real KERNEL32
  `GetCommandLineA`.
- The returned string is never null.

---

## 2a. Module-path overrides (2 exports)

The game takes its install directory from the directory of its own module path
(`GetModuleFileNameW` with a null module handle), makes it the working directory, and resolves
`.build.info`, `mods/<name>/<name>.mpq` and its log file against it.  In D2RCore's layout the
process executable sits in the game directory, so the forwarded call gives the right directory.
OpenLoader's launcher executable sits in its own folder, so these two exports report the host's
**launch module path** for the game's own module instead.

**Launch module path.**  A path the host provides through the bindings in section 4, normally the
game executable in the game directory (for example `C:\Games\D2R\D2R.exe`).  It does not change
for the lifetime of the process.

### 2a.1 `GetModuleFileNameW` (ordinal 2109) and `GetModuleFileNameA` (ordinal 2108)

**Signature:** identical to the KERNEL32 functions.

**Behaviour.**

1. When the module handle is null or is the process executable's handle, and the host set the
   launch module path, the export copies that path into the buffer with KERNEL32's rules: it returns
   the length without the terminator; if the buffer is too small it copies `size - 1` characters,
   terminates the buffer, returns `size` and sets `ERROR_INSUFFICIENT_BUFFER`; a zero size returns 0.
2. Any other module handle, or no launch module path, calls the KERNEL32 function unchanged.

---

## 3. Ordinal summary

| Ordinal range | Count | Category |
|---|---|---|
| 2008–2039 | 32 | KERNEL32 forwarders |
| 2043–2072 | 30 | KERNEL32 forwarders |
| 2073 | 1 | command-line override (`GetCommandLineA`) |
| 2074 | 1 | command-line override (`GetCommandLineW`) |
| 2075–2107 | 33 | KERNEL32 forwarders |
| 2108 | 1 | module-path override (`GetModuleFileNameA`) |
| 2109 | 1 | module-path override (`GetModuleFileNameW`) |
| 2110–2281 | 172 | KERNEL32 forwarders |
| **Total** | **271** | 267 forwarders + 4 overrides |

Ordinals 2040–2042 belong to group 01 (launcher handoff) and are not part of this group.

All 271 exports are exported **by name at their listed ordinal**.  Every export is a game import:
the game image imports all 271 by name from `D2RCore.dll`.

---

## 4. Binding registry entries

| Name | Kind | Meaning |
|---|---|---|
| `game.var.launch_command_line_w` | variable | pointer to the wide launch command line string set by the host; null if not set |
| `game.var.launch_command_line_a` | variable | pointer to the ANSI launch command line string set by the host; null if not set |
| `game.var.launch_module_path_w` | variable | pointer to the wide launch module path set by the host; null if not set |
| `game.var.launch_module_path_a` | variable | pointer to the ANSI launch module path set by the host; null if not set |

The 267 forwarders use no bindings.  Only the four overrides read the bindings above.

---

## 5. Synthetic behaviour test vectors

The inputs are synthetic only: no game, archive or image bytes are used.

### 5.1 Forwarder verification

| ID | Scope | Input | Expected |
|---|---|---|---|
| V-03-FWD-1 | all 267 forwarders | inspect the built DLL's export directory | each of the 267 entries in section 1.1 is a PE forwarder string `KERNEL32.<Name>` at the listed ordinal |
| V-03-FWD-2 | all 267 forwarders | call each forwarded function through the core DLL with the same arguments as a direct KERNEL32 call | arguments and return value pass through unchanged (verified for a representative subset: `GetCurrentProcessId`, `GetLastError`, `SetLastError`, `GetTickCount64`, `Sleep`) |
| V-03-FWD-3 | ordinal gaps | ordinals 2040, 2041, 2042 | not present in this group's forwarder entries; belong to group 01 |
| V-03-FWD-4 | ordinal gaps | ordinals 2073, 2074, 2108, 2109 | not PE forwarders; point at code (sections 2 and 2a) |

### 5.2 Command-line override verification

| ID | Export | Input | Expected |
|---|---|---|---|
| V-03-CL-1 | `GetCommandLineW` | launch command line set to `"C:\\test\\game.exe" -mod TestMod` | returns a non-null pointer to `L"\"C:\\test\\game.exe\" -mod TestMod"`, NUL-terminated |
| V-03-CL-2 | `GetCommandLineW` | two successive calls after set | same pointer both times |
| V-03-CL-3 | `GetCommandLineA` | launch command line set to `"C:\\test\\game.exe" -mod TestMod` | returns a non-null pointer to the ANSI equivalent, NUL-terminated |
| V-03-CL-4 | `GetCommandLineA` | two successive calls after set | same pointer both times |
| V-03-CL-5 | `GetCommandLineW` | launch command line not set (PrepareGame not called) | returns the same value as KERNEL32 `GetCommandLineW` |
| V-03-CL-6 | `GetCommandLineA` | launch command line not set | returns the same value as KERNEL32 `GetCommandLineA` |
| V-03-CL-7 | `GetCommandLineW` | launch command line is empty string `L""` | returns a non-null pointer to `L""` |
| V-03-CL-8 | `GetCommandLineW` | launch command line contains non-ASCII: `L"game.exe -mod Tëst"` | returns the exact wide string; `GetCommandLineA` returns the ACP-converted ANSI form |

### 5.3 Module-path override verification

| ID | Export | Input | Expected |
|---|---|---|---|
| V-03-MP-1 | `GetModuleFileNameW` | module path set to `C:\Games\Game\Game.exe`, null module | copies the path, returns 22 |
| V-03-MP-2 | `GetModuleFileNameA` | the same path in ANSI, null module | copies the path, returns 22 |
| V-03-MP-3 | `GetModuleFileNameW` | buffer of 8 characters, then size 0 | `C:\Game`, returns 8, `ERROR_INSUFFICIENT_BUFFER`; size 0 returns 0 |
| V-03-MP-4 | `GetModuleFileNameW` | no module path set; or a set path with the kernel32 handle, then the process handle | the KERNEL32 result; the KERNEL32 result; the set path |
