#include <winapi/dsound/idirectsoundnotify.h>
#include <winapi/dsound/idirectsound.h>
#include <winapi/wrapper.h>
#include <lib/audio.h>
#include <vector>

namespace win32 { namespace dsound
{

x86::reg32 IDirectSoundNotify::s_vtable = 0;

DEFINE_GUID(IID_IDirectSoundNotify, 0xB0210783,0x89CD,0x11D0,0xAF,0x08,0x00,0xA0,0xC9,0x25,0xCD,0x16);

// m_resource is the buffer's resource. IUnknown never frees it (the application owns resources).
IDirectSoundNotify::IDirectSoundNotify(x86::reg32 owner, AudioBuffer* buffer)
    :   IUnknown(IID_IDirectSoundNotify)
{
    RC_USE(owner);
    m_vtable = s_vtable;
    m_resource = buffer;
}

HRESULT IDirectSoundNotify::SetNotificationPositions(WinApplication* app, x86::CPU& cpu, DWORD dwPositionNotifies,
                                                     const DSBPOSITIONNOTIFY* pcPositionNotifies)
{
    RC_USE(app);
    RC_USE(cpu);
    AudioBuffer* buffer = static_cast<AudioBuffer*>(m_resource);
    if (dwPositionNotifies && !pcPositionNotifies)
        return DSERR_INVALIDPARAM;
    if (buffer->playing())
        return DSERR_INVALIDCALL;
    std::vector<AudioBuffer::Notification> list;
    for (DWORD i = 0; i < dwPositionNotifies; ++i)
    {
        const DSBPOSITIONNOTIFY& n = pcPositionNotifies[i];
        if (n.dwOffset != AudioBuffer::StopOffset && n.dwOffset >= buffer->bufferSize())
            return DSERR_INVALIDPARAM;
        list.push_back({n.dwOffset, n.hEventNotify});
    }
    buffer->setNotifications(list.data(), x86::reg32(list.size()));
    return DS_OK;
}

x86::reg32 IDirectSoundNotify::init(WinApplication* app, x86::reg32 memblockIndex, x86::reg8* memBlock)
{
    x86::reg32* vtable = reinterpret_cast<x86::reg32*>(memBlock);
    app->registerMethod(0x400115, {"SetNotificationPositions", &Wrapper<decltype(&IDirectSoundNotify::SetNotificationPositions), &IDirectSoundNotify::SetNotificationPositions>::stdcall});
    s_vtable = memblockIndex;
    vtable[0] = 0x400000;    // IUnknown_QueryInterface
    vtable[1] = 0x400001;    // IUnknown_AddRef
    vtable[2] = 0x400002;    // IUnknown_Release
    vtable[3] = 0x400115;
    return 4 * sizeof(x86::reg32);
}

}}
