#ifndef gdi32_H_
#define gdi32_H_

#include <x86.h>
#include <winapi/types.h>

namespace win32 { class WinApplication; }

namespace win32 { namespace gdi32
{

int GetDeviceCaps(WinApplication* app, x86::CPU& cpu, HDC hdc, int index);
HGDIOBJ GetStockObject(WinApplication* app, x86::CPU& cpu, int i);
BOOL DeleteObject(WinApplication* app, x86::CPU& cpu, HGDIOBJ ho);
struct TEXTMETRICA;
BOOL GetTextMetricsA(WinApplication* app, x86::CPU& cpu, HDC hdc, TEXTMETRICA* lptm);
HGDIOBJ SelectObject(WinApplication* app, x86::CPU& cpu, HDC hdc, HGDIOBJ h);
BOOL TextOutA(WinApplication* app, x86::CPU& cpu, HDC hdc, int x, int y, LPCSTR lpString, int c);

// Beyond Good & Evil
x86::reg32 CreateCompatibleDC(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 CreateDIBSection(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6);
x86::reg32 CreateFontIndirectA(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 CreateFontIndirectW(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 DeleteDC(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 ExtTextOutA(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6, x86::reg32 a7, x86::reg32 a8);
x86::reg32 ExtTextOutW(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6, x86::reg32 a7, x86::reg32 a8);
x86::reg32 GetCharacterPlacementA(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6);
x86::reg32 GetCharacterPlacementW(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6);
x86::reg32 GetFontLanguageInfo(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 GetObjectA(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3);
x86::reg32 GetObjectW(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3);
x86::reg32 GetTextMetricsW(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 MoveToEx(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4);
x86::reg32 SetBkColor(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 SetBkMode(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 SetMapMode(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 SetTextAlign(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 SetTextColor(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);

}}

#endif
