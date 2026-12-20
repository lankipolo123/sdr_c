/* One include for "the OS layer" in the code shared by the Windows and
 * Linux builds (protocol, channels, connection, transit_dll, serial
 * port, Modbus, sensor, sensor log, sensor shared memory).
 *
 * Windows: exactly <windows.h>, nothing else - the Windows build is
 * byte-for-byte what it was before the Linux port.
 * Linux: linux/core/win32_shim.h - the handful of Win32 names this code
 * uses (DWORD, GetTickCount, INI files, ...) done with POSIX calls. */
#pragma once
#ifdef _WIN32
#include <windows.h>
#define PATH_SEP '\\'
#else
#include "win32_shim.h"
#define PATH_SEP '/'
#endif
