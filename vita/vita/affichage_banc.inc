// Included by affichage_d3d9.cpp, inside win32's unnamed namespace, on a 64-bit host only.

void* s_slots[1 << 16];             // function by slot address
x86::reg32 s_slotBase = 0;
void setSlot(x86::reg32 slot, void* function)
{
    if (!s_slotBase)
        s_slotBase = slot;
    const x86::reg32 i = (slot - s_slotBase) / 4;
    if (i >= 1 << 16)
        pf::fatal("banc: vtable slot 0x%08x out of range", unsigned(slot));
    s_slots[i] = function;
}

struct Proxy { void** vtable; x86::reg32 object; };
Proxy* s_proxies = nullptr;
x86::reg32 s_objectBase = 0;
enum { ProxyCount = 1 << 17 };

void* toHost(x86::reg32 object)
{
    if (!object)
        return nullptr;
    if (!s_proxies)
    {
        s_proxies = static_cast<Proxy*>(calloc(ProxyCount, sizeof(Proxy)));
        s_objectBase = object & ~0xFFFFFu;
    }
    const x86::reg32 i = (object - s_objectBase) / 8;
    if (i >= ProxyCount || (object & 7))
        pf::fatal("banc: object 0x%08x out of range", unsigned(object));
    s_proxies[i].vtable = s_slots + (*reinterpret_cast<x86::reg32*>(uintptr_t(object)) - s_slotBase) / 4;
    s_proxies[i].object = object;
    return &s_proxies[i];
}
bool isObject(x86::reg32 v)
{
    return v && !(v & 7) && d3d9::lookup(v) != nullptr;
}

template< typename T, bool Raw, typename = void > struct Arg { typedef T Type; T v; Arg(Type a) : v(a) {} operator T() { return v; } };
// An object: the proxy's.
template< typename T, bool Raw >
struct Arg<T*, Raw, typename std::enable_if<std::is_base_of<d3d9::Object, T>::value>::type>
{
    typedef Proxy* Type; Type p;
    Arg(Type a) : p(a) {}
    operator T*() { return p ? static_cast<T*>(d3d9::lookup(p->object)) : nullptr; }
};
// A pointer handed back: an object, or the data of Buffer::Lock.
template<> struct Arg<x86::reg32*, false>
{
    typedef void** Type; Type out; x86::reg32 v = 0;
    Arg(Type a) : out(a) {}
    operator x86::reg32*() { return out ? &v : nullptr; }
    ~Arg() { if (out) *out = reinterpret_cast<void*>(uintptr_t(v)); }
};
template<> struct Arg<d3d9::D3DLOCKED_RECT*, false>
{
    struct Wide { int pitch; void* bits; };
    typedef Wide* Type; Type out; d3d9::D3DLOCKED_RECT v = {};
    Arg(Type a) : out(a) {}
    operator d3d9::D3DLOCKED_RECT*() { return out ? &v : nullptr; }
    ~Arg() { if (out) { out->pitch = v.Pitch; out->bits = reinterpret_cast<void*>(uintptr_t(v.pBits)); } }
};
template<> struct Arg<d3d9::D3DPRESENT_PARAMETERS*, false>
{
    struct Wide { uint32_t a[7]; void* window; uint32_t b[6]; };
    typedef Wide* Type; Type p; d3d9::D3DPRESENT_PARAMETERS v;
    Arg(Type w) : p(w)
    {
        uint32_t n[14]; static_assert(sizeof(n) == sizeof(v), "layout");
        memcpy(n, w->a, 28); n[7] = uint32_t(uintptr_t(w->window)); memcpy(n + 8, w->b, 24); memcpy(&v, n, sizeof(v));
    }
    operator d3d9::D3DPRESENT_PARAMETERS*() { return &v; }
    ~Arg() { uint32_t n[14]; memcpy(n, &v, sizeof(v)); memcpy(p->a, n, 28); memcpy(p->b, n + 8, 24); }
};

template< typename F, F f, bool Raw > struct HostOf;
template< typename R, typename O, typename ...T, R (O::*F)(WinApplication*, x86::CPU&, T...), bool Raw >
struct HostOf<R (O::*)(WinApplication*, x86::CPU&, T...), F, Raw>
{
    static R call(Proxy* self, typename Arg<T, Raw>::Type... args)
    {
        return (static_cast<O*>(d3d9::lookup(self->object))->*F)(app(), cpu(), Arg<T, Raw>(args)...);
    }
};
template< typename F, F f > using RawHost = HostOf<F, f, true>;
template< typename F, F f > using Host = HostOf<F, f, false>;
