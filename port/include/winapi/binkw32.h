#ifndef binkw32_H_
#define binkw32_H_

#include <x86.h>
#include <winapi/types.h>

namespace win32 { class WinApplication; }

// Beyond Good & Evil plays one Bink file, the making-of. No player: BinkOpen fails.
namespace win32 { namespace binkw32
{

x86::reg32 BinkDoFrame(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkOpen(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 BinkClose(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkSetSoundSystem(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 BinkSetIO(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkWait(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkNextFrame(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkPause(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 BinkCopyToBuffer(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2, x86::reg32 a3, x86::reg32 a4, x86::reg32 a5, x86::reg32 a6, x86::reg32 a7);
x86::reg32 BinkOpenDirectSound(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);
x86::reg32 BinkSetSoundTrack(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 RADSetMemory(WinApplication* app, x86::CPU& cpu, x86::reg32 a1, x86::reg32 a2);
x86::reg32 BinkSetIOSize(WinApplication* app, x86::CPU& cpu, x86::reg32 a1);

}}

#endif
