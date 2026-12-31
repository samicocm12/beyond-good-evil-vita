#ifndef ole32_H_
#define ole32_H_

#include <x86.h>
#include <winapi/types.h>

namespace win32 { class WinApplication; }

namespace win32 { namespace ole32
{

HRESULT CoCreateGuid(WinApplication* app, x86::CPU& cpu, GUID *pguid);
int StringFromGUID2(WinApplication* app, x86::CPU& cpu, const GUID* rguid, LPWSTR lpsz, int cchMax);

// Beyond Good & Evil
x86::reg32 CoInitialize(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 CoUninitialize(WinApplication* app, x86::CPU& cpu);

}}

#endif
