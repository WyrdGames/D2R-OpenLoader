// openloader-dump.exe: writes the local crash dump of a faulting game process and ends that process. It is launched only
// by the core, with an inherited handle to the process; it sends nothing anywhere.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <openloader/core/crash_dump.h>

int wmain(int argc, wchar_t** argv) {
	const int code = openloader::core::DumpHelperMain(argc, argv);
	// Straight out: nothing still running here may keep this process alive.
	TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
	return code;
}
