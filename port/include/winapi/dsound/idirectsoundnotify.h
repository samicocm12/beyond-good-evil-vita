#ifndef DSOUND_IDIRECTSOUNDNOTIFY_H_
#define DSOUND_IDIRECTSOUNDNOTIFY_H_

#include <winapi/com.h>

namespace win32 { class AudioBuffer; }

namespace win32 { namespace dsound
{

// Play cursor notifications of a sound buffer (Beyond Good & Evil streams its music and voices with them).
class IDirectSoundNotify : public com::IUnknown
{
public:
    IDirectSoundNotify(x86::reg32 owner, AudioBuffer* buffer);

    static x86::reg32 init(WinApplication* app, x86::reg32 memblockIndex, x86::reg8* memBlock);

private:
    struct DSBPOSITIONNOTIFY
    {
        DWORD dwOffset;
        DWORD hEventNotify;
    };
    HRESULT SetNotificationPositions(WinApplication* app, x86::CPU& cpu, DWORD dwPositionNotifies,
                                     const DSBPOSITIONNOTIFY* pcPositionNotifies);

    static x86::reg32 s_vtable;
};

}}

#endif
