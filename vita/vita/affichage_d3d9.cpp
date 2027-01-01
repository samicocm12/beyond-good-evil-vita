// irisEng's Direct3D 9 renderer on the Vita: host vtables over the GXM Direct3D layer in ../../port (derived from
// NFSCVita). That layer was written for translated x86 code, with "guest" addresses and a CPU state. Here the guest
// address space is the host's own (base 0) and the C code calls the methods directly.

#include <winapi/d3d9_internal.h>
#include <winapi/d3d9_native.h>
#include <winapi/d3d9.h>
#include <lib/fpucontrol.h>
#include <platform/config.h>
#include <platform/cores.h>
#include <platform/gxm.h>
#include <platform/log.h>
#include <platform/perf.h>
#ifdef RELEVE
#include <platform/sampler.h>
#endif
#include <platform/shadercomp.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <malloc.h>
#include <sys/stat.h>
#include <cstring>
#include <type_traits>

namespace win32
{

// ---- Guest memory: the host's ---------------------------------------------------------------------------------------

x86::reg8* const g_guestBase = nullptr;

x86::reg32       MemMap::s_addressOffset = 0;
MemMap::Reclaim  MemMap::s_reclaim = nullptr;

void MemMap::setReclaim(Reclaim reclaim) { s_reclaim = reclaim; }

static void* pages(x86::reg32 size, MemMap::Reclaim reclaim)
{
    const x86::reg32 bytes = ((size ? size : 1) + 4095) & ~4095u;
    void* p = memalign(4096, bytes);
    while (!p && reclaim && reclaim())
        p = memalign(4096, bytes);
    if (p)
        memset(p, 0, bytes);
    return p;
}

MemMap::MemMap(x86::reg32 size, Placement, pf::perf::Alloc)
{
    void* p = pages(size, s_reclaim);
    if (!p)
        pf::fatal("out of memory: %u KB for the Direct3D layer", unsigned(size / 1024));
    m_block = reinterpret_cast<x86::reg32>(p) / 4096;
    m_blockCount = (size + 4095) / 4096;
}

MemMap* MemMap::tryCreate(x86::reg32 size, Placement placement, pf::perf::Alloc kind)
{
    void* p = pages(size, s_reclaim);
    if (!p)
        return nullptr;
    free(p);
    return new MemMap(size, placement, kind);
}

MemMap::~MemMap() { free(reinterpret_cast<void*>(m_block * 4096)); }

// ---- The application: one thread draws, there is no execution lock ----------------------------------------------------

void WinApplication::lockContext(const x86::CPU&) {}
void WinApplication::unlockContext(const x86::CPU&) {}
void WinApplication::yieldContext(const x86::CPU&) {}
void WinApplication::noteFrame() {}
void WinApplication::lockedCall(x86::reg32, x86::CPU&) {}
MethodPtr WinApplication::findMethod(x86::reg32) const { return nullptr; }
const char* WinApplication::getMethodName(x86::reg32) const { return nullptr; }
void addHostReport(HostReport) {}

namespace fpucontrol { void deviceCreated(x86::CPU&, x86::reg32) {} }

namespace
{

alignas(16) uint8_t s_appMemory[sizeof(WinApplication)] = {};
alignas(16) uint8_t s_cpuMemory[sizeof(x86::CPU)] = {};
inline WinApplication* app() { return reinterpret_cast<WinApplication*>(s_appMemory); }
inline x86::CPU& cpu() { return *reinterpret_cast<x86::CPU*>(s_cpuMemory); }

#if UINTPTR_MAX == 0xffffffffu

// A pointer to a Direct3D object is the address of its vtable block; the method wants the object.
template< typename T, bool = std::is_pointer<T>::value > struct Arg { typedef T Type; static T get(T v) { return v; } };
template< typename T > struct Arg<T, true>
{
    typedef typename std::remove_pointer<T>::type Pointee;
    template< typename U, bool = std::is_base_of<d3d9::Object, U>::value > struct Sel
    {
        typedef T Type;
        static T get(T v) { return v; }
    };
    template< typename U > struct Sel<U, true>
    {
        typedef x86::reg32 Type;
        static T get(x86::reg32 v) { return static_cast<T>(d3d9::lookup(v)); }
    };
    typedef typename Sel<Pointee>::Type Type;
    static T get(Type v) { return Sel<Pointee>::get(v); }
};

template< typename F, F f > struct Host;
template< typename R, typename O, typename ...T, R (O::*F)(WinApplication*, x86::CPU&, T...) >
struct Host<R (O::*)(WinApplication*, x86::CPU&, T...), F>
{
    static R call(x86::reg32 self, typename Arg<T>::Type... args)
    {
        return (static_cast<O*>(d3d9::lookup(self))->*F)(app(), cpu(), Arg<T>::get(args)...);
    }
};

template< typename F, F f > using RawHost = Host<F, f>;

void setSlot(x86::reg32 slot, void* function) { memcpy(reinterpret_cast<void*>(slot), &function, sizeof(function)); }
inline void* toHost(x86::reg32 object) { return reinterpret_cast<void*>(object); }

#else

// The PC bench is a 64-bit program kept below 2 GB: addresses fit the layer's 32 bits, but vtables, the pointers handed
// back and two structures are wider on the C side. The C code gets proxies of the layer's 8-byte objects.
#include "affichage_banc.inc"

#endif

struct HostMethod { const char* name; void* function; };
#define NAMED(iface, name, cls, fn) { iface "::" name, reinterpret_cast<void*>(&Host<decltype(&d3d9::cls::fn), &d3d9::cls::fn>::call) }
#define M(iface, cls, fn) NAMED(iface, #fn, cls, fn)
// DWORDs handed back, not pointers.
#define D_RAW(fn) { "IDirect3DDevice9::" #fn, reinterpret_cast<void*>(&RawHost<decltype(&d3d9::Device::fn), &d3d9::Device::fn>::call) }
#define UNKNOWN(iface) NAMED(iface, "QueryInterface", Object, QueryInterface), NAMED(iface, "AddRef", Object, AddRef), \
                       NAMED(iface, "Release", Object, Release)
#define RESOURCE(iface, cls) UNKNOWN(iface), M(iface, cls, GetDevice), M(iface, cls, SetPriority), \
                             M(iface, cls, GetPriority), M(iface, cls, PreLoad), M(iface, cls, GetType)
#define T9 "IDirect3DTexture9"
#define S9 "IDirect3DSurface9"
#define V9 "IDirect3DVertexBuffer9"
#define I9 "IDirect3DIndexBuffer9"
#define P9 "IDirect3D9"
#define N9 "IDirect3DVertexDeclaration9"
#define D(fn) M("IDirect3DDevice9", Device, fn)

const HostMethod s_methods[] = {
    // The most called first: only the time of the start depends on the order.
    UNKNOWN("IDirect3DDevice9"), D(TestCooperativeLevel), D(GetAvailableTextureMem), D(EvictManagedResources),
    D(GetDirect3D), D(GetDeviceCaps), D(GetDisplayMode), D(GetCreationParameters), D(Reset), D(Present),
    D(GetBackBuffer), D_RAW(GetRasterStatus), D(SetDialogBoxMode), D(SetGammaRamp), D(GetGammaRamp), D(CreateTexture),
    D(CreateCubeTexture), D(CreateVertexBuffer), D(CreateIndexBuffer), D(CreateRenderTarget),
    D(CreateDepthStencilSurface), D(UpdateSurface), D(UpdateTexture), D(GetRenderTargetData), D(StretchRect),
    D(ColorFill), D(CreateOffscreenPlainSurface), D(SetRenderTarget), D(GetRenderTarget), D(SetDepthStencilSurface),
    D(GetDepthStencilSurface), D(BeginScene), D(EndScene), D(Clear), D(SetTransform), D(GetTransform),
    D(MultiplyTransform), D(SetViewport), D(GetViewport), D(SetMaterial), D_RAW(GetMaterial), D(SetLight), D_RAW(GetLight),
    D(LightEnable), D(GetLightEnable), D(SetClipPlane), D(SetRenderState), D_RAW(GetRenderState), D(GetTexture),
    D(SetTexture), D_RAW(GetTextureStageState), D(SetTextureStageState), D_RAW(GetSamplerState), D(SetSamplerState),
    D_RAW(ValidateDevice), D(SetScissorRect), D(SetSoftwareVertexProcessing), D(GetSoftwareVertexProcessing),
    D(SetNPatchMode), D(DrawPrimitive), D(DrawIndexedPrimitive), D(DrawPrimitiveUP), D(DrawIndexedPrimitiveUP),
    D(CreateVertexDeclaration), D(SetVertexDeclaration), D(GetVertexDeclaration), D(SetFVF), D_RAW(GetFVF),
    D(SetVertexShader), D(GetVertexShader), D(SetStreamSource), D(GetStreamSource), D(SetStreamSourceFreq),
    D(SetIndices), D(GetIndices), D(SetPixelShader), D(GetPixelShader), D(CreateQuery),
    UNKNOWN(P9), M(P9, Direct3D, GetAdapterCount), M(P9, Direct3D, GetAdapterIdentifier),
    M(P9, Direct3D, GetAdapterModeCount), M(P9, Direct3D, EnumAdapterModes), M(P9, Direct3D, GetAdapterDisplayMode),
    M(P9, Direct3D, CheckDeviceType), M(P9, Direct3D, CheckDeviceFormat), M(P9, Direct3D, CheckDeviceMultiSampleType),
    M(P9, Direct3D, CheckDepthStencilMatch), M(P9, Direct3D, GetDeviceCaps), M(P9, Direct3D, CreateDevice),
    RESOURCE(T9, Texture), M(T9, Texture, SetLOD), M(T9, Texture, GetLOD), M(T9, Texture, GetLevelCount),
    M(T9, Texture, GetLevelDesc), M(T9, Texture, GetSurfaceLevel), M(T9, Texture, LockRect),
    M(T9, Texture, UnlockRect), M(T9, Texture, AddDirtyRect),
    RESOURCE(S9, Surface), M(S9, Surface, GetContainer), M(S9, Surface, GetDesc), M(S9, Surface, LockRect),
    M(S9, Surface, UnlockRect),
    RESOURCE(V9, Buffer), M(V9, Buffer, Lock), M(V9, Buffer, Unlock), NAMED(V9, "GetDesc", Buffer, GetVertexDesc),
    RESOURCE(I9, Buffer), M(I9, Buffer, Lock), M(I9, Buffer, Unlock), NAMED(I9, "GetDesc", Buffer, GetIndexDesc),
    UNKNOWN(N9), M(N9, VertexDeclaration, GetDevice), M(N9, VertexDeclaration, GetDeclaration),
};

// A slot no table entry fills: the caller's address is in the crash dump.
void missing()
{
    pf::fatal("Direct3D method without an implementation, called from 0x%08x",
              unsigned(reinterpret_cast<uintptr_t>(__builtin_return_address(0))));
}

}

// The layer publishes its vtables through this call, one slot at a time: the host function goes into the slot.
void WinApplication::registerMethod(x86::reg32 slot, Method method)
{
    if (method.name.compare(0, 8, "IDirect3") != 0)
        return;
    void* function = reinterpret_cast<void*>(&missing);
    for (const HostMethod& m : s_methods)
    {
        if (method.name == m.name)
        {
            function = m.function;
            break;
        }
    }
    setSlot(slot, function);
}

// ---- The D3DX effects of other games: not used ------------------------------------------------------------------------

namespace d3d9
{

const char* g_fxPassName = "";
const char* g_fxPassTechnique = "";
void syncEffectValues(Stream&) {}
void markEffectValuesDirty() {}
uint32_t effectBlockFloats() { return 0; }
void effectBinding(const EffectDraw&, const float*, const float*, bool, EffectBinding&) {}
void effectVertexConstants(const EffectDraw&, const float*, const float*, float*) {}
void effectFragmentConstants(const EffectDraw&, const float*, const float*, float*) {}
bool effectCarDiffuseAlpha(const EffectDraw&, const float*, const float*, float*) { return false; }
bool effectCarbonWorldAlpha(const float*, float*, float*) { return false; }
int effectSamplerStage(const EffectDraw&, uint32_t) { return -1; }
void initEffectInterfaces(WinApplication*) {}
void initFxInterfaces(WinApplication*) {}

namespace bridge { namespace effect
{

HRESULT setInt(WinApplication*, x86::CPU&, reg32, reg32, x86::sreg32) { return D3DERR_INVALIDCALL; }
HRESULT setFloat(WinApplication*, x86::CPU&, reg32, reg32, float) { return D3DERR_INVALIDCALL; }
HRESULT setVector(WinApplication*, x86::CPU&, reg32, reg32, const float*) { return D3DERR_INVALIDCALL; }
HRESULT setVectorArray(WinApplication*, x86::CPU&, reg32, reg32, const float*, UINT) { return D3DERR_INVALIDCALL; }
HRESULT setMatrix(WinApplication*, x86::CPU&, reg32, reg32, const float*) { return D3DERR_INVALIDCALL; }
HRESULT setMatrixArray(WinApplication*, x86::CPU&, reg32, reg32, const float*, UINT) { return D3DERR_INVALIDCALL; }
HRESULT setTexture(WinApplication*, x86::CPU&, reg32, reg32, reg32) { return D3DERR_INVALIDCALL; }
HRESULT setProduct(reg32, reg32, const float* const*, UINT, uint32_t) { return D3DERR_INVALIDCALL; }
UINT passCount(reg32) { return 0; }
const uint8_t* paramTypes(reg32) { return nullptr; }
HRESULT checkPass(reg32, UINT) { return D3DERR_INVALIDCALL; }
HRESULT begin(WinApplication*, x86::CPU&, reg32, UINT*, DWORD) { return D3DERR_INVALIDCALL; }
HRESULT pass(WinApplication*, x86::CPU&, reg32, UINT) { return D3DERR_INVALIDCALL; }
HRESULT end(WinApplication*, x86::CPU&, reg32) { return D3DERR_INVALIDCALL; }

}}

}

}

namespace x86 { void guestTrap(reg32 address, const char* what) { pf::fatal("%s (0x%08x)", what, unsigned(address)); } }

// ---- The water's reflections (platform/d3drender.c) -------------------------------------------------------------------

#if UINTPTR_MAX == 0xffffffffu
static inline win32::d3d9::Device* deviceOf(void* device)
{
    return static_cast<win32::d3d9::Device*>(win32::d3d9::lookup(reinterpret_cast<x86::reg32>(device)));
}

extern "C" void RFL_Mark(void* device) { deviceOf(device)->markDraws(); }

extern "C" int RFL_Repeat(void* device, void* target, void* depth, const void* world, const void* view, int cull, int clip)
{
    using namespace win32::d3d9;
#ifdef REFLETS_FAUX      // the check's own test: one reflection in a thousand is wrong
    static unsigned s_wrong = 0;
    if (++s_wrong % 1000 == 0)
        cull ^= 1;
#endif
    const bool done = deviceOf(device)->repeatDraws(static_cast<Surface*>(lookup(reinterpret_cast<x86::reg32>(target))),
                                         static_cast<Surface*>(lookup(reinterpret_cast<x86::reg32>(depth))),
                                         *static_cast<const D3DMATRIX*>(world), *static_cast<const D3DMATRIX*>(view),
                                         win32::DWORD(cull), win32::DWORD(clip));
#ifdef REFLETS_VERIFIE
    static unsigned s_asked = 0, s_refused = 0;
    s_refused += done ? 0 : 1;
    if (++s_asked % 5000 == 1)
        pf::logInfo("reflets demandes: %u, refuses %u", s_asked, s_refused);
#endif
    return done;
}

#ifdef REFLETS_VERIFIE
extern "C" void RFL_CompareBegin(void* device) { deviceOf(device)->compareBegin(); }
extern "C" void RFL_CompareEnd(void* device) { deviceOf(device)->compareEnd(); }
#endif
#endif

// Whether CapUnlocker lets the program use the fourth core.
extern "C" int VIT_Core3(void) { return pf::cores::hasCore3(); }

#ifdef RELEVE
extern "C" void VIT_Mark(unsigned value) { pf::sampler::mark(value); }
#endif

// ---- Start ------------------------------------------------------------------------------------------------------------

#ifndef DATA
#define DATA "ux0:data/bgevita"
#endif

extern "C" __attribute__((used)) void* Direct3DCreate9(unsigned version)
{
    static bool ready = false;
    if (!ready)
    {
        mkdir(DATA "/user", 0777);
        pf::logInit(DATA "/user/affichage.log");
#ifdef RELEVE
        pf::Config::load(DATA "/releve.cfg");       // vita.cfg, and what the sampler wants
#else
        pf::Config::load(DATA "/vita.cfg");
#endif
        pf::logSetConsole(pf::Config::getBool("console_log", true));
        pf::cores::init();
        pf::perf::init(pf::Config::getBool("timing_log", false), pf::Config::getBool("hitch_log", false));
        // The package brings its programs compiled (paquet.sh); without them the console's compiler makes them.
        const char* const ready_programs = "app0:shaders/out";
        if (FILE* f = fopen("app0:shaders/out/sources.sha256", "r"))
        {
            fclose(f);
            pf::logInfo("shaders: the package's");
            pf::gxm::setShaderDirectory(ready_programs);
        }
        else
        {
            if (const int n = shadercomp::ensure(DATA "/shaders", "app0:shaders", "start9.ok"))
                pf::logInfo("shaders: %d programs not compiled, see shaders/start.log", n);
            pf::gxm::setShaderDirectory(DATA "/shaders/out");
        }
        if (!pf::gxm::Device::get().init())
            pf::fatal("graphics initialisation failed");
#ifdef RELEVE
        pf::sampler::start(DATA "/user/releve.bin");
#endif
        ready = true;
    }
    void* heap = malloc(16);
    pf::logInfo("start: thread %d, heap near %p, stack near %p", sceKernelGetThreadId(), heap, static_cast<void*>(&heap));
    free(heap);
    return win32::toHost(win32::d3d9::Direct3DCreate9(win32::app(), win32::cpu(), version));
}
