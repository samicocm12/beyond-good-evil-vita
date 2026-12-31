/* The Windows types and COM macros that the Direct3D 9 headers beside this file need, for a build with no windows.h.
   The headers are MinGW-w64's (from Wine, LGPL 2.1 or later) with their Windows includes replaced by this one. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "../../platform/syscompat.h"

#define D3D_DISABLE_9EX
#define CINTERFACE
#define WINAPI
#define STDMETHODCALLTYPE
#define DECLSPEC_HIDDEN
#define CONST const
#define VOID void
#define FAR

typedef int32_t  HRESULT, INT;
typedef BOOL     WINBOOL;
typedef uint16_t WCHAR;
typedef uint32_t ULONG, COLORREF;
typedef uint16_t WORD;
typedef uint8_t  BYTE;
typedef int16_t  SHORT;
typedef float    FLOAT;
typedef uint32_t DWORD_PTR, UINT_PTR;
typedef int64_t  LONGLONG;
typedef void    *HDC, *HMONITOR;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID, IID;
#define REFIID  const GUID*
#define REFGUID const GUID*
typedef struct tagRECT { LONG left, top, right, bottom; } RECT;
typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct tagPALETTEENTRY { BYTE peRed, peGreen, peBlue, peFlags; } PALETTEENTRY;
typedef struct { DWORD LowPart; LONG HighPart; } LUID;
typedef struct RGNDATA RGNDATA;

#define S_OK          ((HRESULT)0)
#define E_FAIL        ((HRESULT)0x80004005)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define FAILED(hr)    ((HRESULT)(hr) < 0)
#define MAKE_HRESULT(sev, fac, code) ((HRESULT)(((uint32_t)(sev) << 31) | ((uint32_t)(fac) << 16) | (uint32_t)(code)))

#define E_INVALIDARG  ((HRESULT)0x80070057)
#define DUMMYSTRUCTNAME
#define DUMMYUNIONNAME
#define D3D9b_SDK_VERSION 31

#define __MSABI_LONG(x) x
#define LOWORD(l) ((WORD)((uint32_t)(l) & 0xffff))
#define HIWORD(l) ((WORD)(((uint32_t)(l) >> 16) & 0xffff))

#define PURE
#define THIS_ INTERFACE *This,
#define THIS  INTERFACE *This
#define STDMETHOD(m)     HRESULT (*m)
#define STDMETHOD_(t, m) t (*m)
#define DECLARE_INTERFACE_(iface, base) \
    typedef struct iface { struct iface##Vtbl* lpVtbl; } iface; \
    typedef struct iface##Vtbl iface##Vtbl; struct iface##Vtbl
#define DECLARE_INTERFACE_IID_(iface, base, iid) DECLARE_INTERFACE_(iface, base)
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) extern const GUID name
