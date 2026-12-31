#include "../profiler.h"
#include "../couleurs.h"
#include "../perfbars.h"
#include "../pngsave.h"
#include "../datapath.h"
#include "../flatlayer.h"
#include "../cinebands.h"
#include "../time.h"
#include "../memory.h"
#include "../textures.h"
#include "../dbg.h"
#include "../graphicsobjects/geo.h"
#include "../graphicsobjects/staticlod.h"
#include "../water.h"
#include "../watermesh.h"
#include "../waterreflect.h"
#include "../engine.h"
#include "inputbackend.h"
#include "../resource.h"
#include "d3drender.h"
#include "syscompat.h"
#include "../settings.h"
#include "../platform.h"
#include "../font.h"
#include "../matrixmath.h"
#include "d3dtex.h"
#include "../fog.h"
#include "../projection.h"
#include "../geovertex.h"
#include "../geosprite.h"
#ifdef __vita__
#include "../vita/calculs.h"
#include "../mesure.h"
#endif
#include "overlay.h"
#include "../editorcamera.h"
#include "../profiler.h"

D3DMATRIX d3dProjectionMtx = { 1.4616959f, 0.0, 0.0, 0.0,
                               0.0, -1.9489279f, 0.0, 0.0,
                               0.0, 0.0, 1.000002f, 1.0, 0.0,
                               0.0, -0.050000001f, 0.0 };

D3DMATRIX d3dTransformMatrix = { 1.0, 0.0, 0.0, 0.0,
                                 0.0, 1.0, 0.0, 0.0,
                                 0.0, 0.0, 1.0, 0.0,
                                 0.0, 0.0, 0.0, 1.0 };

D3DMATRIX d3dTransformMatrix2 = { 1.0, 0.0, 0.0, 0.0,
                                  0.0, 1.0, 0.0, 0.0,
                                  0.0, 0.0, 1.0, 0.0,
                                  0.0, 0.0, 0.0, 1.0 };

int engineFogTableModeToD3D[4] = { 3, 1, 2, 0 };

long long qword_990B48; // rasters

tWorld* worldPtrIfMultiStream = NULL; // TODO FIXME game doesn't set it explicitly to NULL

/* Each of these six is the file's one way of setting a piece of
   device state, so the check for a device belongs here rather than
   at every call site. It can only ever fire when this renderer was
   not the one chosen -- with a device the behaviour is unchanged,
   which is why the differential comparison cannot see it. */
static void D3D_RenderStateSet(int* current, DWORD state, int value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, state, (DWORD)(unsigned int)value);
    }
}

static void D3D_RenderStateSetF(float* current, DWORD state, float value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, state, *(DWORD*)current);
    }
}

static void D3D_StageStateSet(int stage, int* current, DWORD state, int value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, state, (DWORD)(unsigned int)value);
    }
}

static void D3D_StageStateSetF(int stage, float* current, DWORD state, float value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, state, *(DWORD*)current);
    }
}

static void D3D_SamplerStateSet(int sampler, int* current, DWORD state, int value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, sampler, state, (DWORD)(unsigned int)value);
    }
}

static void D3D_SamplerStateSetF(int sampler, float* current, DWORD state, float value)
{
    if (!D3DRenderParams.d3dDev)
        return;
    if (*current != value)
    {
        *current = value;
        D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, sampler, state, *(DWORD*)current);
    }
}

/* The drawing state the engine asks for by meaning, as the interface
   in tGdi_DisplayData carries it. Each one is the cached setter the
   rest of this file already uses, so a value that is already in
   force costs nothing and the device sees exactly the calls it saw
   when these were written out at the call sites. */
/* What this renderer can do. All four are worked out at device
   creation from d3dcaps and can be forced from the tweak console, so
   they are read out of the params each time rather than answered
   from anything cached here. */
/* The size the renderer is actually drawing at, taken from the rect
   it set up rather than from the window, because a device does not
   always get the size it asked for. */
/* The tweak console's way in: the same three flags, written. They
   are worked out from the device at startup and these let that be
   overridden from the console, which is the whole reason they are
   tweaks at all. */
void D3D_SetCanDiffuse2x(int on)
{
    D3DRenderParams.tweak_ae_d2x = on;
}

void D3D_SetWantsNoFlare(int on)
{
    D3DRenderParams.tweak_ae_noflare = on;
}

void D3D_SetNoZonAlpha(int on)
{
    D3DRenderParams.tweak_zonalpha = on;
}

void D3D_GetDrawingSize(int* width, int* height)
{
    if (width)
        *width = D3DRenderParams.Rect.right - D3DRenderParams.Rect.left;
    if (height)
        *height = D3DRenderParams.Rect.bottom - D3DRenderParams.Rect.top;
}

int D3D_b_CanDiffuse2x(void)
{
    return D3DRenderParams.tweak_ae_d2x != 0;
}

int D3D_b_WantsNoFlare(void)
{
    return D3DRenderParams.tweak_ae_noflare != 0;
}

int D3D_b_NoZonAlpha(void)
{
    return D3DRenderParams.tweak_zonalpha != 0;
}

int D3D_b_DepthBlurOn(void)
{
    return D3DRenderParams.isDepthBlurOn != 0;
}

void D3D_SetZEnable(int on)
{
    D3D_ResetNow();
    D3D_RenderStateSet(&renderStateConfig.d3d_zEnable, D3DRS_ZENABLE, on);
}

int D3D_i_ZEnable(void)
{
    D3D_ResetNow();
    return renderStateConfig.d3d_zEnable;
}

void D3D_SetZWriteEnable(int on)
{
    D3D_ResetNow();
    D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, D3DRS_ZWRITEENABLE,
                       on);
}

/* The engine's GDI_UVSRC_ and GDI_UVXF_ turned into Direct3D's own.
   The translation is here and not in the engine because Direct3D's
   numbers are not the same in a real d3d9.h as in the stub the tests
   build against. */
void D3D_SetTexCoordIndex(int stage, int source)
{
    int index = source == GDI_UVSRC_NORMAL   ? D3DTSS_TCI_CAMERASPACENORMAL
              : source == GDI_UVSRC_POSITION ? D3DTSS_TCI_CAMERASPACEPOSITION
              : 0;

    D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3dTexCoordIndex,
                      D3DTSS_TEXCOORDINDEX, index);
}

void D3D_SetTextureTransformFlags(int stage, int transform)
{
    D3D_StageStateSet(stage,
                      &textureStageTypeConfig[stage].d3dTextureTransformFlags,
                      D3DTSS_TEXTURETRANSFORMFLAGS,
                      transform == GDI_UVXF_2D ? D3DTTFF_COUNT2 : 0);
}

/* The transform itself. Uncached, as it always was: the engine only
   sets it when it has worked out a new one. */
void D3D_SetTexCoordMatrix(int stage, const Mtx4x4* matrix)
{
    (void)stage;
    if (matrix && D3DRenderParams.d3dDev)
        D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev,
                                                     D3DTS_TEXTURE0,
                                                     (D3DMATRIX*)matrix);
}

static void D3D_SetFixedFunctionFVF(int fvf)
{
    renderStateConfig.vertexShader = NULL;
    renderStateConfig.fvf = fvf;
    D3DRenderParams.d3dDev->lpVtbl->SetVertexShader(D3DRenderParams.d3dDev, NULL);
    D3DRenderParams.d3dDev->lpVtbl->SetFVF(D3DRenderParams.d3dDev, renderStateConfig.fvf);
}


// nearZ and farZ, not near and far: windef.h defines both of those as
// empty macros, so a parameter of either name vanishes
/* The arithmetic lives in projection.c now, shared with the camera
   fitting that uses the same projection; this is the renderer's half
   of it. */
void D3D_CalcAndSetProjection(float left, float right, float bottom, float top,
                              float nearZ, float farZ)
{
    Mtx4x4 mtx;

    PRJ_OffCentre(&mtx, left, right, bottom, top, nearZ, farZ);
    memcpy(&d3dProjectionMtx, &mtx, sizeof(D3DMATRIX));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev,
        D3DTS_PROJECTION, (D3DMATRIX*)&mtx);
}

void D3D_SetViewPort(int x, int y, int w, int h)
{
    int clampedX;
    int clampedY;
    int clampedW;
    int clampedH;

    if (D3DRenderParams.d3dDev)
    {
        clampedX = x;
        if (x < 0)
            clampedX = 0;
        clampedY = y;
        if (y < 0)
            clampedY = 0;
        clampedW = w;
        if (clampedX + w > (int)D3DRenderParams.presentParams.BackBufferWidth)
            clampedW = D3DRenderParams.presentParams.BackBufferWidth - clampedX;
        clampedH = h;
        if (clampedY + h > (int)D3DRenderParams.presentParams.BackBufferHeight)
            clampedH = D3DRenderParams.presentParams.BackBufferHeight - clampedY;
        D3DRenderParams.d3dViewPort.X = clampedX;
        D3DRenderParams.d3dViewPort.Y = clampedY;
        D3DRenderParams.d3dViewPort.Width = clampedW;
        D3DRenderParams.d3dViewPort.Height = clampedH;
        D3DRenderParams.d3dViewPort.MinZ = 0.0;
        D3DRenderParams.d3dViewPort.MaxZ = 1.0;
        D3DRenderParams.d3dDev->lpVtbl->SetViewport(D3DRenderParams.d3dDev, (&D3DRenderParams.d3dViewPort));
    }
}

int   D3D_gi_AspectTrace = 0;

float D3D_RealYoverX(void)
{
    // the drawing area as the projection sees it, falling back to
    // the back buffer before the window rectangle is known
    float w = (float)(D3DRenderParams.Rect.right - D3DRenderParams.Rect.left);
    float h = (float)(D3DRenderParams.Rect.bottom - D3DRenderParams.Rect.top);

    if (w <= 0.0f || h <= 0.0f)
    {
        w = (float)D3DRenderParams.presentParams.BackBufferWidth;
        h = (float)D3DRenderParams.presentParams.BackBufferHeight;
    }
    if (w <= 0.0f || h <= 0.0f)
        return GDI_gf_RefYoverX;
    return h / w;
}

void D3D_GetBandFractions(float* top, float* bottom)
{
    *top = CIN_gf_BandHeight;
    *bottom = 1.0f - CIN_gf_BandHeight;
}

void D3D_AspectTrace(const char* where, int viewX, int viewY, int viewW, int viewH)
{
    float t;
    float b;
    int   flat;

    if (!D3D_gi_AspectTrace)
        return;
    D3D_GetBandFractions(&t, &b);
    GDI_OutputDebugString(
        "[aspect] %s back %dx%d rect %dx%d view %d,%d %dx%d "
        "YoverX %.4f bands t%.4f b%.4f cin %d\n",
        where,
        (int)D3DRenderParams.presentParams.BackBufferWidth,
        (int)D3DRenderParams.presentParams.BackBufferHeight,
        (int)(D3DRenderParams.Rect.right - D3DRenderParams.Rect.left),
        (int)(D3DRenderParams.Rect.bottom - D3DRenderParams.Rect.top),
        viewX, viewY, viewW, viewH,
        D3D_RealYoverX(), t, b, CIN_Bands);
    if (gpst_DX_stDD)
    {
        /* across, the width the text is laid out across and not the
           window's, which is what the glyphs are scaled by -- the
           line said glyphscale and printed the window's, so at a
           wide window it reported a scale nothing uses */
        flat = FLY_i_Width((int)gpst_DX_stDD->ct.cam.width,
                           (int)gpst_DX_stDD->ct.cam.height);
        GDI_OutputDebugString(
            "[aspect] %s cam %.1fx%.1f centre %.1f,%.1f factor %.2f,%.2f "
            "flat %d glyphscale x%.4f y%.4f\n",
            where,
            gpst_DX_stDD->ct.cam.width, gpst_DX_stDD->ct.cam.height,
            gpst_DX_stDD->ct.cam.centerX, gpst_DX_stDD->ct.cam.centerY,
            gpst_DX_stDD->ct.cam.factorX, gpst_DX_stDD->ct.cam.factorY,
            flat,
            flat / 640.0f,
            gpst_DX_stDD->ct.cam.height / 480.0f);
    }
}

void D3D_SetProjectionMatrix(tDDCamStruct* cam)
{
    tPrj_Input  in;
    tPrj_Output out;

    D3DRenderParams.projectionMatrix = &cam->projectionMtx;

    in.surfaceWidth = D3DRenderParams.Rect.right - D3DRenderParams.Rect.left;
    in.surfaceHeight = D3DRenderParams.Rect.bottom - D3DRenderParams.Rect.top;
    in.selectedScreenRatio = gpst_DX_stDD->ddcs2.selectedScreenRatio;
    in.manualScreenRatio = gpst_DX_stDD->ddcs2.manualScreenRatio;
    in.pixelYoverX = gpst_DX_stDD->ddcs2.pixelYoverX;
    in.flags2 = gpst_DX_stDD->ddcs2.flags2;
    in.widescreen = GDI_gi_Widescreen;
    in.realYoverX = D3D_RealYoverX();
    in.refYoverX = GDI_gf_RefYoverX;

    /* This writes the camera's own matrix as well, which is where the
       renderer built it. */
    PRJ_Compute(cam, &in, &out);

    memcpy(&d3dProjectionMtx, &out.matrix, sizeof(D3DMATRIX));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev,
        D3DTS_PROJECTION, (D3DMATRIX*)&out.matrix);

    if (out.setViewport)
    {
        D3D_SetViewPort(out.viewX, out.viewY, out.viewWidth, out.viewHeight);
        D3D_AspectTrace("proj", out.viewX, out.viewY, out.viewWidth,
                        out.viewHeight);
    }
}


void D3D_GetSnapShot(tGdi_SnapshotRequest* req)
{
    D3D_ResetNow();
    unsigned char* rowStart;
    unsigned char* src;
    unsigned char* dest;
    int row;
    int col;
    IDirect3DSurface9* target;
    IDirect3DSurface9* copy;
    D3DLOCKED_RECT locked;
    RECT area;
    D3DSURFACE_DESC desc;

    if ((req->flags & 0xff) == 0 && ((req->flags >> 8) & 0xff) != 2)
    {
        area.left = req->cutSizeFromTopAndBottom;
        area.top = req->cutSizeFromSides;
        area.right = req->cutSizeFromTopAndBottom + req->width;
        area.bottom = req->cutSizeFromSides + req->height;
        if (D3DRenderParams.d3dNeedToCallEndScene)
        {
            D3DRenderParams.d3dDev->lpVtbl->EndScene(D3DRenderParams.d3dDev);
            D3DRenderParams.d3dNeedToCallEndScene = 0;
        }
        D3DRenderParams.d3dDev->lpVtbl->GetRenderTarget(D3DRenderParams.d3dDev, 0, &target);
        target->lpVtbl->GetDesc(target, &desc);

        D3DRenderParams.d3dDev->lpVtbl->CreateOffscreenPlainSurface(D3DRenderParams.d3dDev, desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, 0);

        D3DRenderParams.d3dDev->lpVtbl->GetRenderTargetData(D3DRenderParams.d3dDev, target, copy);
        copy->lpVtbl->LockRect(copy, &locked, &area, 0);
        rowStart = (unsigned char*)locked.pBits;
        dest = (unsigned char*)req->srcData;
        for (row = 0; row < req->height; row++)
        {
            src = rowStart;
            for (col = 0; col < req->width; col++)
            {
                dest[0] = src[0];
                dest[1] = src[1];
                dest[2] = src[2];
                dest += 3;
                src += 4;
            }
            rowStart += locked.Pitch;
        }
        copy->lpVtbl->UnlockRect(copy);
        copy->lpVtbl->Release(copy);
        target->lpVtbl->Release(target);
        if (!D3DRenderParams.d3dNeedToCallEndScene)
        {
            D3DRenderParams.d3dDev->lpVtbl->BeginScene(D3DRenderParams.d3dDev);
            D3DRenderParams.d3dNeedToCallEndScene = 1;
        }
    }
}

struct sGdi_D3DRenderParams* D3D_pst_CreateDevice()
{
    memset(&D3DRenderParams, 0, sizeof(D3DRenderParams));
    D3DRenderParams.d3d_if = Direct3DCreate9(D3D9b_SDK_VERSION);
    return &D3DRenderParams;
}

void D3D_DestroyDevice(struct sGdi_D3DRenderParams* renderParams)
{
    if (renderParams == &D3DRenderParams)
    {
        D3DRenderParams.d3d_if->lpVtbl->Release(D3DRenderParams.d3d_if);
        memset(&D3DRenderParams, 0, sizeof(D3DRenderParams));
    }
}

int D3D_SetViewMatrix(Mtx4x4* mtx)
{
    Mtx4x4 oglMtx;

    MATH_MakeOGLMatrix(&oglMtx, mtx);
    memcpy(&d3dTransformMatrix, &oglMtx, sizeof(d3dTransformMatrix));
#ifdef __vita__
    /* The camera on its own, which the layer needs for the picture it
       draws between two of the game's: mtx has the object in it. */
    {
        static Mtx4x4 sent;
        Mtx4x4 camera;
        if (gpst_DX_stDD && gpst_DX_stDD->matrixStack.elems
            && memcmp(&sent, gpst_DX_stDD->matrixStack.elems, sizeof(sent)))
        {
            memcpy(&sent, gpst_DX_stDD->matrixStack.elems, sizeof(sent));
            MATH_MakeOGLMatrix(&camera, &sent);
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, (D3DTRANSFORMSTATETYPE)511, (D3DMATRIX*)&camera);
        }
    }
#endif
    return D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_VIEW, (D3DMATRIX*)&oglMtx);
}

void D3D_TextureStore(tTexUploadRequest* req)
{
    int idx;
    tEngTexListElemStruct* texElem;
    IDirect3DTexture9* texture;
    IDirect3DSurface9* surface;
    RECT area;

    idx = req->idx;
    texElem = &TEX_gst_GlobalList.texElems[idx];
    texture = D3DRenderParams.d3dTextures[idx];
    if (!texture)
        D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, texElem->normalData.width, texElem->normalData.height, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &texture, 0);
    texture->lpVtbl->GetSurfaceLevel(texture, 0, &surface);
    area.top = 0;
    area.left = 0;
    area.right = texElem->normalData.width;
    area.bottom = texElem->normalData.height;
    /* Reported rather than discarded: a failure here leaves the
       texture showing whatever was in it, which on a video screen
       looks like the video simply not playing. */
    if (!D3D_b_SurfaceLoadFromMemory(surface, req->dataPtr,
                                     4 * texElem->normalData.width,
                                     area.right, area.bottom))
        GDI_OutputDebugString("texture %d: %dx%d upload refused\n", idx,
                              area.right, area.bottom);
    /* Kept because the texture may be one that already existed and
       carries levels; the one created just above has a single level,
       where this does nothing, exactly as the call it replaces did. */
    D3D_b_TextureBuildMipLevels(texture);
    surface->lpVtbl->Release(surface);
    D3DRenderParams.d3dTextures[req->idx] = texture;
}

void D3D_ReleaseTextures(struct sGdi_DisplayData* dd)
{
    int i;

    if (D3DRenderParams.d3dTextures)
    {
        for (i = 0; i < D3DRenderParams.d3dTextureNum; i++)
        {
            if (D3DRenderParams.d3dTextures[i])
            {
                D3DRenderParams.d3dTextures[i]->lpVtbl->Release(D3DRenderParams.d3dTextures[i]);
                D3DRenderParams.d3dTextures[i] = NULL;
            }
        }
    }
    // preserved: the source array is walked with no null test, unlike the one above
    for (i = 0; i < D3DRenderParams.d3dTextureNum; i++)
    {
        if (D3DRenderParams.d3dSourceTextures[i])
        {
            D3DRenderParams.d3dSourceTextures[i]->lpVtbl->Release(D3DRenderParams.d3dSourceTextures[i]);
            D3DRenderParams.d3dSourceTextures[i] = NULL;
        }
    }
    if (D3DRenderParams.d3dTextures)
    {
        MEM_Free(D3DRenderParams.d3dTextures);
        D3DRenderParams.d3dTextures = NULL;
    }
    if (D3DRenderParams.d3dSourceTextures)
    {
        MEM_Free(D3DRenderParams.d3dSourceTextures);
        D3DRenderParams.d3dSourceTextures = NULL;
    }
    D3DRenderParams.d3dTextureNum = 0;
}

void D3D_ReleaseShadowTextures()
{
    int i;

    for (i = 7; i >= 0; i--)
    {
        if (D3DRenderParams.d3dShadowTextures[i])
        {
            D3DRenderParams.d3dShadowTextures[i]->lpVtbl->Release(D3DRenderParams.d3dShadowTextures[i]);
            D3DRenderParams.d3dShadowTextures[i] = NULL;
        }
    }
}

void D3D_RelaseBlurRenderTargetsAndOthers()
{
    if (D3DRenderParams.blurRenderTarget)
    {
        D3DRenderParams.blurRenderTarget->lpVtbl->Release(D3DRenderParams.blurRenderTarget);
        D3DRenderParams.blurRenderTarget = NULL;
    }
    if (D3DRenderParams.blurRenderTarget2)
    {
        D3DRenderParams.blurRenderTarget2->lpVtbl->Release(D3DRenderParams.blurRenderTarget2);
        D3DRenderParams.blurRenderTarget2 = NULL;
    }
    if (D3DRenderParams.unktex1_dword_B31988)
    {
        D3DRenderParams.unktex1_dword_B31988->lpVtbl->Release(D3DRenderParams.unktex1_dword_B31988);
        D3DRenderParams.unktex1_dword_B31988 = NULL;
    }
    if (D3DRenderParams.unktex2_dword_B3198C)
    {
        D3DRenderParams.unktex2_dword_B3198C->lpVtbl->Release(D3DRenderParams.unktex2_dword_B3198C);
        D3DRenderParams.unktex2_dword_B3198C = NULL;
    }
    if (D3DRenderParams.tmpRenderTarget)
    {
        D3DRenderParams.tmpRenderTarget->lpVtbl->Release(D3DRenderParams.tmpRenderTarget);
        D3DRenderParams.tmpRenderTarget = NULL;
    }
}

void D3D_ReleaseBackBufferAndDSSurace1()
{
    int i;

    if (D3DRenderParams.pBackBuffers[0])
    {
        for (i = 0; i < 2; i++)
        {
            D3DRenderParams.pBackBuffers[i]->lpVtbl->Release(D3DRenderParams.pBackBuffers[i]);
            D3DRenderParams.pBackBuffers[i] = NULL;
        }
        D3DRenderParams.pDepthStencilSurface->lpVtbl->Release(D3DRenderParams.pDepthStencilSurface);
        D3DRenderParams.pDepthStencilSurface = NULL;
    }
}

void D3D_BlurTexRelease() // alloc @D3D_CreateFullScreenTextureAndGetDepthStencilSurface
{
    if (D3DRenderParams.blurTex)
    {
        D3DRenderParams.blurTex->lpVtbl->Release(D3DRenderParams.blurTex);
        D3DRenderParams.blurTex = NULL;
        D3DRenderParams.newZStencil->lpVtbl->Release(D3DRenderParams.newZStencil);
        D3DRenderParams.newZStencil = NULL;
    }
}

void D3D_ReleaseSourceAndDestTexture()
{
    if (D3DRenderParams.pDestTexture)
    {
        D3DRenderParams.pDestTexture->lpVtbl->Release(D3DRenderParams.pDestTexture);
        D3DRenderParams.pDestTexture = NULL;
    }
    if (D3DRenderParams.pSourceTexture)
    {
        D3DRenderParams.pSourceTexture->lpVtbl->Release(D3DRenderParams.pSourceTexture);
        D3DRenderParams.pSourceTexture = NULL;
    }
}

void D3D_ReleaseVBOs()
{
    if (D3DRenderParams.d3dXYZVB)
    {
        D3DRenderParams.d3dXYZVB->lpVtbl->Release(D3DRenderParams.d3dXYZVB);
        D3DRenderParams.d3dXYZVB = 0;
        D3DRenderParams.xyzFVF = 0;
        D3DRenderParams.stride2 = 0;
        D3DRenderParams.prevVertexElemIdx2 = 0;
        D3DRenderParams.startVertexElemIdx2 = 0;
        D3DRenderParams.currTargetGao = 0;
    }
    if (D3DRenderParams.d3dNormalsBuffer)
    {
        D3DRenderParams.d3dNormalsBuffer->lpVtbl->Release(D3DRenderParams.d3dNormalsBuffer);
        D3DRenderParams.d3dNormalsBuffer = 0;
        D3DRenderParams.normalsFVF = 0;
        D3DRenderParams.d3dStride = 0;
        D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle = 0;
        D3DRenderParams.currVertexStartOffset = 0;
        D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle = 0;
    }
    if (D3DRenderParams.d3dColorsVB)
    {
        COL_Finish();
        D3DRenderParams.d3dColorsVB->lpVtbl->Release(D3DRenderParams.d3dColorsVB);
        D3DRenderParams.d3dColorsVB = 0;
        D3DRenderParams.colorsFVF = 0;
        D3DRenderParams.stride = 0;
        D3DRenderParams.prevVertexElemIdx = 0;
        D3DRenderParams.startVertexElemIdx = 0;
        D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 = 0;
    }
    if (VBOs[0])
    {
        VBOs[0]->lpVtbl->Release(VBOs[0]);
        VBOs[1]->lpVtbl->Release(VBOs[1]);
        VBOs[2]->lpVtbl->Release(VBOs[2]);
        VBOs[0] = NULL;
        VBOs[1] = NULL;
        VBOs[2] = NULL;
        d3dStreamCurrentOffset = 0;
    }
}

void D3D_ReleaseEverything()
{
    D3D_ReleaseShadowTextures();
    D3D_RelaseBlurRenderTargetsAndOthers();
    D3D_ReleaseBackBufferAndDSSurace1();
    D3D_BlurTexRelease();
    D3D_ReleaseSourceAndDestTexture();
    D3D_ReleaseVBOs();
    if (D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull)
    {
        D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull->lpVtbl->Release(D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull);
        D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull = NULL;
    }
    if (D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull)
    {
        D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull->lpVtbl->Release(D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull);
        D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull = NULL;
    }
    if (d3dWaterRTtoSet)
    {
        d3dWaterRTtoSet->lpVtbl->Release(d3dWaterRTtoSet);
        d3dWaterRTtoSet = NULL;
    }
    if (waterTexture)
    {
        waterTexture->lpVtbl->Release(waterTexture);
        waterTexture = NULL;
    }
    if (d3dDSSurfaceToSet)
    {
        d3dDSSurfaceToSet->lpVtbl->Release(d3dDSSurfaceToSet);
        d3dDSSurfaceToSet = NULL;
    }
}

int D3D_l_Close()
{
    D3D_ReleaseEverything();
    //nullsub_32();
    if (D3DRenderParams.d3dDev)
    {
        D3DRenderParams.d3dDev->lpVtbl->Release(D3DRenderParams.d3dDev);
        D3DRenderParams.d3dDev->lpVtbl->Release(D3DRenderParams.d3dDev);
        D3DRenderParams.d3dDev = NULL;
    }
    return 0;
}

/* A Direct3D call that failed is the end of the run: every caller here
   passes a result it has no handling for, and the renderer cannot
   carry on without the device.

   The device goes first and the assertion last, which is the order it
   has to be in. DBG_assert does not return -- it logs, puts a box up
   and exits -- so anything after it would be unreachable, and a box
   cannot be seen over an exclusive-fullscreen device, so the device
   has to be gone before one is put up. The window is left for the
   process to take with it rather than destroyed here, because the box
   belongs to it.

   The line the log names is this one rather than the caller's, since
   the callers hand over a result and not a site. The result itself is
   in the message, which is the part worth having. */
void D3D_ExitIfFailed(int result)
{
    if (result < 0)
    {
        char code[32];

        snprintf(code, sizeof(code), "0x%08X", (unsigned int)result);
        D3D_l_Close();
        D3DRenderParams.d3d_if->lpVtbl->Release(D3DRenderParams.d3d_if);
        DBG_assert(0, __FILE__, __LINE__, "", "Direct3D call failed", code, 1);
    }
}

void D3D_SetVertexShader(IDirect3DVertexShader9* shader)
{
    if (renderStateConfig.vertexShader != shader)
    {
        renderStateConfig.vertexShader = shader;
        renderStateConfig.fvf = 0;
        D3DRenderParams.d3dDev->lpVtbl->SetVertexShader(D3DRenderParams.d3dDev, NULL);
        D3DRenderParams.d3dDev->lpVtbl->SetFVF(D3DRenderParams.d3dDev, renderStateConfig.fvf);
        D3DRenderParams.d3dDev->lpVtbl->SetVertexShader(D3DRenderParams.d3dDev, renderStateConfig.vertexShader);
    }
}

void D3D_SetInitialRenderStates()
{
    memset(&renderStateConfig, 0, sizeof(renderStateConfig));
    D3D_RenderStateSet(&renderStateConfig.d3d_zEnable, D3DRS_ZENABLE, D3DZB_TRUE);
    D3D_RenderStateSet(&renderStateConfig.d3d_zFunc, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, D3DRS_ZWRITEENABLE, TRUE);
    D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, FALSE);
    D3D_RenderStateSet(&renderStateConfig.d3dFogColor, D3DRS_FOGCOLOR, 0);
    if (renderStateConfig.d3dFogTableMode)
    {
        renderStateConfig.d3dFogTableMode = D3DFOG_NONE;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FOGTABLEMODE, D3DFOG_NONE);
    }
    if (renderStateConfig.d3dFogVertexMode)
    {
        renderStateConfig.d3dFogVertexMode = D3DFOG_NONE;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FOGVERTEXMODE, D3DFOG_NONE);
    }
    D3D_RenderStateSetF(&renderStateConfig.d3dFogDensity, D3DRS_FOGDENSITY, 1.0f);
    D3D_RenderStateSetF(&renderStateConfig.d3dFogStart, D3DRS_FOGSTART, 0.0f);
    D3D_RenderStateSetF(&renderStateConfig.d3dFogEnd, D3DRS_FOGEND, 1.0f);
    D3D_RenderStateSet(&renderStateConfig.d3dFillMode, D3DRS_FILLMODE, D3DFILL_SOLID);
    D3D_RenderStateSet(&renderStateConfig.d3dCullMode, D3DRS_CULLMODE, D3DCULL_CCW);
    D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, 0xf);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaTest, D3DRS_ALPHATESTENABLE, 0);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaFunc, D3DRS_ALPHAFUNC, D3DCMP_ALWAYS);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaRef, D3DRS_ALPHAREF, 0);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, FALSE);
    D3D_RenderStateSet(&renderStateConfig.d3d_BlendOp, D3DRS_BLENDOP, D3DBLENDOP_ADD);
    D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_ONE);
    D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_ZERO);
    D3D_RenderStateSet(&renderStateConfig.d3d_Lighting, D3DRS_LIGHTING, TRUE);
    D3D_RenderStateSet(&renderStateConfig.d3d_normalizeNormals, D3DRS_NORMALIZENORMALS, FALSE);
    D3D_RenderStateSet(&renderStateConfig.d3dTextureFactor, D3DRS_TEXTUREFACTOR, 0xffffffff);
    D3D_RenderStateSet(&renderStateConfig.d3dClipPlaneEnable, D3DRS_CLIPPLANEENABLE, 0);
    if (renderStateConfig.fvf)
    {
        renderStateConfig.fvf = 0;
        D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(D3DRenderParams.d3dDev, NULL);
    }
    D3D_SetVertexShader(0);
    renderStateConfig.vertexShader = 0;
    renderStateConfig.fvf = 0;
    D3DRenderParams.d3dDev->lpVtbl->SetVertexShader(D3DRenderParams.d3dDev, NULL);
    D3DRenderParams.d3dDev->lpVtbl->SetFVF(D3DRenderParams.d3dDev, renderStateConfig.fvf);
}

void D3D_SetInitialSamplerStates()
{
    unsigned int stage;

    for (stage = 0; stage < D3DRenderParams.d3dcaps.MaxTextureBlendStages; stage++)
    {
            D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_addressu, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
            D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_addressv, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP);
            if (samplerConfig[stage].d3d_minfilter)
            {
                samplerConfig[stage].d3d_minfilter = D3DTEXF_NONE;
                D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, stage, D3DSAMP_MINFILTER, D3DTEXF_NONE);
            }
            if (samplerConfig[stage].d3d_magfilter)
            {
                samplerConfig[stage].d3d_magfilter = D3DTEXF_NONE;
                D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, stage, D3DSAMP_MAGFILTER, D3DTEXF_NONE);
            }
            if (samplerConfig[stage].d3d_mipfilter)
            {
                samplerConfig[stage].d3d_mipfilter = D3DTEXF_NONE;
                D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, stage, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            }
        D3D_SamplerStateSetF(stage, &samplerConfig[stage].d3d_mipmaplodbias, D3DSAMP_MIPMAPLODBIAS, 0.0f);
    }
}

void D3D_SetInitialTextureStageStates()
{
    unsigned int stage;

    for (stage = 0; stage < D3DRenderParams.d3dcaps.MaxTextureBlendStages; stage++)
    {
        textureStageTypeConfig[stage].d3dTextureID = -1;
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorOp, D3DTSS_COLOROP, D3DTOP_DISABLE);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorarg1, D3DTSS_COLORARG1, D3DTA_CURRENT);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorarg2, D3DTSS_COLORARG2, D3DTA_CURRENT);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaOp, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg2, D3DTSS_ALPHAARG2, D3DTA_CURRENT);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat00, D3DTSS_BUMPENVMAT00, 0.0f);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat01, D3DTSS_BUMPENVMAT01, 0.0f);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat10, D3DTSS_BUMPENVMAT10, 0.0f);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat11, D3DTSS_BUMPENVMAT11, 0.0f);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3dTexCoordIndex, D3DTSS_TEXCOORDINDEX, stage);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpEnvLScale, D3DTSS_BUMPENVLSCALE, 0.0f);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpEnvLOffset, D3DTSS_BUMPENVLOFFSET, 0.0f);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3dTextureTransformFlags, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorArg0, D3DTSS_COLORARG0, D3DTA_CURRENT);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg0, D3DTSS_ALPHAARG0, D3DTA_CURRENT);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_resultArg0, D3DTSS_RESULTARG, D3DTA_CURRENT);
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_constant, D3DTSS_CONSTANT, 0);
    }
}

void D3D_RastersDrawUPStream()
{
    D3DRenderParams.d3dDev->lpVtbl->DrawPrimitiveUP(D3DRenderParams.d3dDev, D3DPT_TRIANGLELIST,
        (UINT)(((rastersDrawPrimitiveUPDataEnd - rastersDrawPrimitiveUPDataStart) >> 4) / 3),
        rastersDrawPrimitiveUPDataStart,
        16); // 16 = Vec3 + color (int), see D3DRenderParams.fvf
    rastersDrawPrimitiveUPDataEnd = rastersDrawPrimitiveUPDataStart;
}

void D3D_SaveSamplerState(tD3dSamplerConfigStruct* dest)
{
    D3D_ResetNow();
    memcpy(dest, samplerConfig, sizeof(samplerConfig));
}

void D3D_SaveTextureStage(tD3dTextureStageTypeStruct* dest)
{
    D3D_ResetNow();
    memcpy(dest, textureStageTypeConfig, sizeof(textureStageTypeConfig));
}

void D3D_SaveRenderState(tD3dRenderStateConfigStruct *dest)
{
    D3D_ResetNow();
    memcpy(dest, &renderStateConfig, sizeof(tD3dRenderStateConfigStruct));
}

void D3D_SaveEverythingToBackup(int saveType)
{
    if (saveType != 3)
    {
        D3D_SaveSamplerState(samplerStateBackup);
        D3D_SaveTextureStage(texturestageBackup);
    }
    if (saveType != 2)
        D3D_SaveRenderState(&renderstateBackup);
    d3dparamsSaveType = saveType;
}

void D3D_RenderStateRestore(tD3dRenderStateConfigStruct* cfg)
{
    D3D_RenderStateSet(&renderStateConfig.d3d_zEnable, D3DRS_ZENABLE, cfg->d3d_zEnable);
    D3D_RenderStateSet(&renderStateConfig.d3d_zFunc, D3DRS_ZFUNC, cfg->d3d_zFunc);
    D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, D3DRS_ZWRITEENABLE, cfg->d3d_zWriteEnable);
    D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, cfg->d3dFogEnable);
    D3D_RenderStateSet(&renderStateConfig.d3dFogColor, D3DRS_FOGCOLOR, cfg->d3dFogColor);
    D3D_RenderStateSet(&renderStateConfig.d3dFogTableMode, D3DRS_FOGTABLEMODE, cfg->d3dFogTableMode);
    D3D_RenderStateSet(&renderStateConfig.d3dFogVertexMode, D3DRS_FOGVERTEXMODE, cfg->d3dFogVertexMode);
    D3D_RenderStateSetF(&renderStateConfig.d3dFogDensity, D3DRS_FOGDENSITY, cfg->d3dFogDensity);
    D3D_RenderStateSetF(&renderStateConfig.d3dFogStart, D3DRS_FOGSTART, cfg->d3dFogStart);
    D3D_RenderStateSetF(&renderStateConfig.d3dFogEnd, D3DRS_FOGEND, cfg->d3dFogEnd);
    D3D_RenderStateSet(&renderStateConfig.d3dFillMode, D3DRS_FILLMODE, cfg->d3dFillMode);
    D3D_RenderStateSet(&renderStateConfig.d3dCullMode, D3DRS_CULLMODE, cfg->d3dCullMode);
    D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, cfg->d3dColorWriteEnable);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaTest, D3DRS_ALPHATESTENABLE, cfg->d3dAlphaTest);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaFunc, D3DRS_ALPHAFUNC, cfg->d3dAlphaFunc);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaRef, D3DRS_ALPHAREF, cfg->d3dAlphaRef);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, cfg->d3dAlphaBlendEnable);
    D3D_RenderStateSet(&renderStateConfig.d3d_BlendOp, D3DRS_BLENDOP, cfg->d3d_BlendOp);
    D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, cfg->d3dSrcBlend);
    D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, cfg->d3dDestBlend);
    D3D_RenderStateSet(&renderStateConfig.d3d_Lighting, D3DRS_LIGHTING, cfg->d3d_Lighting);
    D3D_RenderStateSet(&renderStateConfig.d3d_normalizeNormals, D3DRS_NORMALIZENORMALS, cfg->d3d_normalizeNormals);
    D3D_RenderStateSet(&renderStateConfig.d3dTextureFactor, D3DRS_TEXTUREFACTOR, cfg->d3dTextureFactor);
    D3D_RenderStateSet(&renderStateConfig.d3dClipPlaneEnable, D3DRS_CLIPPLANEENABLE, cfg->d3dClipPlaneEnable);
    if (cfg->vertexShader)
    {
        D3D_SetFixedFunctionFVF(0);
        if (renderStateConfig.fvf != cfg->fvf)
        {
            renderStateConfig.fvf = cfg->fvf;
            /* The value is a bitfield and not an address, so it is
               widened explicitly rather than cast from a narrower int.
               SetFVF is what D3D9 takes an FVF code through, and the
               seven other places that pass this same field pass it
               there -- but the call is left as the frozen copy has it,
               because this arm is unreachable in the engine and the
               differential's randomised configs do enter it, so
               changing the call changes what that compares and nothing
               that the game does. Reported rather than altered.

               Unreachable because nothing ever sets a vertex shader:
               every assignment to renderStateConfig.vertexShader, here
               and in d3daftereffects.c, is NULL or 0, and every
               D3D_SetVertexShader call outside this arm passes 0. */
            D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(D3DRenderParams.d3dDev, (IDirect3DVertexDeclaration9*)(uintptr_t)renderStateConfig.fvf);
        }
        D3D_SetVertexShader(cfg->vertexShader);
    }
    else
    {
        if (renderStateConfig.fvf)
        {
            renderStateConfig.fvf = 0;
            D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(D3DRenderParams.d3dDev, NULL);
        }
        D3D_SetVertexShader(0);
        D3D_SetFixedFunctionFVF(cfg->fvf);
    }
}

void D3D_SamplerStateRestore(tD3dSamplerConfigStruct* cfg)
{
    unsigned int stage;

    for (stage = 0; stage < D3DRenderParams.d3dcaps.MaxTextureBlendStages; stage++)
    {
        D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_addressu, D3DSAMP_ADDRESSU, cfg[stage].d3d_addressu);
        D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_addressv, D3DSAMP_ADDRESSV, cfg[stage].d3d_addressv);
        D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_minfilter, D3DSAMP_MINFILTER, cfg[stage].d3d_minfilter);
        D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_magfilter, D3DSAMP_MAGFILTER, cfg[stage].d3d_magfilter);
        D3D_SamplerStateSet(stage, &samplerConfig[stage].d3d_mipfilter, D3DSAMP_MIPFILTER, cfg[stage].d3d_mipfilter);
        D3D_SamplerStateSetF(stage, &samplerConfig[stage].d3d_mipmaplodbias, D3DSAMP_MIPMAPLODBIAS, cfg[stage].d3d_mipmaplodbias);
    }
}

void D3D_SetTexture(int textureState, int textureID)
{
    IDirect3DTexture9* texture;

    if (textureID == -2)
    {
        textureStageTypeConfig[textureState].d3dTextureID = -2;
        D3DRenderParams.d3dDev->lpVtbl->SetTexture(D3DRenderParams.d3dDev, textureState, (IDirect3DBaseTexture9*)D3DRenderParams.pDestTexture);
    }
    if (D3DRenderParams.d3dTextures)
    {
        if (textureID != textureStageTypeConfig[textureState].d3dTextureID)
        {
            if (textureID != -1 && textureID != -2)
            {
                if (textureID >= 0) {
                    texture = D3DRenderParams.d3dTextures[textureID];
                } 
                else {
                    texture = D3DRenderParams.d3dShadowTextures[(textureID & ~0x80000000)];
                }
                D3DRenderParams.d3dDev->lpVtbl->SetTexture(D3DRenderParams.d3dDev, textureState, (IDirect3DBaseTexture9*)texture);
            }
            textureStageTypeConfig[textureState].d3dTextureID = textureID;
        }
    }
}

void D3D_TextureStageStateRestore(tD3dTextureStageTypeStruct* cfg)
{
    unsigned int stage;

    for (stage = 0; stage < D3DRenderParams.d3dcaps.MaxTextureBlendStages; stage++)
    {
            textureStageTypeConfig[stage].d3dTextureID = cfg[stage].d3dTextureID;
            D3D_SetTexture(stage, cfg[stage].d3dTextureID);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorOp, 1, cfg[stage].d3d_colorOp);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorarg1, D3DTSS_COLORARG1, cfg[stage].d3d_colorarg1);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorarg2, D3DTSS_COLORARG2, cfg[stage].d3d_colorarg2);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaOp, D3DTSS_ALPHAOP, cfg[stage].d3d_alphaOp);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg1, D3DTSS_ALPHAARG1, cfg[stage].d3d_alphaArg1);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg2, D3DTSS_ALPHAARG2, cfg[stage].d3d_alphaArg2);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat00, D3DTSS_BUMPENVMAT00, cfg[stage].d3d_bumpenvmat00);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat01, D3DTSS_BUMPENVMAT01, cfg[stage].d3d_bumpenvmat01);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat10, D3DTSS_BUMPENVMAT10, cfg[stage].d3d_bumpenvmat10);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpenvmat11, D3DTSS_BUMPENVMAT11, cfg[stage].d3d_bumpenvmat11);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3dTexCoordIndex, D3DTSS_TEXCOORDINDEX, cfg[stage].d3dTexCoordIndex);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpEnvLScale, D3DTSS_BUMPENVLSCALE, cfg[stage].d3d_bumpEnvLScale);
            D3D_StageStateSetF(stage, &textureStageTypeConfig[stage].d3d_bumpEnvLOffset, D3DTSS_BUMPENVLOFFSET, cfg[stage].d3d_bumpEnvLOffset);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3dTextureTransformFlags, D3DTSS_TEXTURETRANSFORMFLAGS, cfg[stage].d3dTextureTransformFlags);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorArg0, D3DTSS_COLORARG0, cfg[stage].d3d_colorArg0);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg0, D3DTSS_ALPHAARG0, cfg[stage].d3d_alphaArg0);
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_resultArg0, D3DTSS_RESULTARG, cfg[stage].d3d_resultArg0);
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_constant, D3DTSS_CONSTANT, cfg[stage].d3d_constant);
    }
}

void D3D_RestoreEverythingFromBackup()
{
    D3D_ResetNow();
    if (d3dparamsSaveType != 3)
    {
        D3D_SamplerStateRestore(samplerStateBackup);
        D3D_TextureStageStateRestore(texturestageBackup);
    }
    if (d3dparamsSaveType != 2)
        D3D_RenderStateRestore(&renderstateBackup);
}

// The overlay's screen-space pass. The render states live here
// because two of the setters are file-local; the overlay itself only
// builds geometry and strings.
void D3D_OverlayBegin(void)
{
    D3D_ResetNow();
    D3DMATRIX mtx;
    float viewWidth;
    float viewHeight;

    viewWidth = (float)D3DRenderParams.d3dViewPort.Width;
    viewHeight = (float)D3DRenderParams.d3dViewPort.Height;

    D3D_SaveEverythingToBackup(1);

    memset(&mtx, 0, sizeof(mtx));
    mtx._11 = 1.0f;
    mtx._22 = 1.0f;
    mtx._33 = 1.0f;
    mtx._44 = 1.0f;
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_VIEW, &mtx);
    MTX_p_OrthoOffCenterRH((Mtx4x4WithoutAdditionalData*)&mtx,
                               0.0, viewWidth, viewHeight, 0.0, -1.0, 1.0);
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_PROJECTION, &mtx);

    D3D_SetVertexShader(0);
    D3D_SetFixedFunctionFVF(D3DFVF_DIFFUSE | D3DFVF_XYZ);
    if (renderStateConfig.d3d_zEnable)
    {
        renderStateConfig.d3d_zEnable = D3DZB_FALSE;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ZENABLE, D3DZB_FALSE);
    }
    D3D_RenderStateSet(&renderStateConfig.d3dCullMode, D3DRS_CULLMODE, D3DCULL_NONE);
    D3D_RenderStateSet(&renderStateConfig.d3d_Lighting, D3DRS_LIGHTING, FALSE);
    D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, 0xf);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
    D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    D3D_SetTexture(0, -1);
    D3D_SetTexture(1, -1);
    D3D_SetTexture(2, -1);
    D3D_SetTexture(3, -1);
}

/* A glyph atlas. The coverage arrives as one byte per pixel; this
   becomes an A8R8G8B8 texture with white where the glyph is and the
   coverage in alpha, so a MODULATE stage takes the colour from the
   vertex and the shape from here. A8 would be half the memory and is
   a format a card may decline, which is not worth finding out about
   on somebody else's machine. */
void* D3D_p_CreateAlphaTexture(int width, int height, const uint8_t* coverage)
{
    IDirect3DTexture9* tex = NULL;
    D3DLOCKED_RECT     locked;
    int                row, col;

    if (!D3DRenderParams.d3dDev || width <= 0 || height <= 0 || !coverage)
        return NULL;
    if (FAILED(D3DRenderParams.d3dDev->lpVtbl->CreateTexture(
            D3DRenderParams.d3dDev, (UINT)width, (UINT)height, 1, 0,
            D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)))
        return NULL;
    if (FAILED(tex->lpVtbl->LockRect(tex, 0, &locked, NULL, 0)))
    {
        tex->lpVtbl->Release(tex);
        return NULL;
    }
    for (row = 0; row < height; row++)
    {
        uint32_t*      out = (uint32_t*)((char*)locked.pBits + (size_t)row * locked.Pitch);
        const uint8_t* in  = coverage + (size_t)row * width;

        for (col = 0; col < width; col++)
            out[col] = ((uint32_t)in[col] << 24) | 0x00FFFFFF;
    }
    tex->lpVtbl->UnlockRect(tex, 0);
    return tex;
}

void D3D_DestroyAlphaTexture(void* texture)
{
    IDirect3DTexture9* tex = (IDirect3DTexture9*)texture;

    if (tex)
        tex->lpVtbl->Release(tex);
}

/* Textured quads inside the overlay pass. The atlas is not one of the
   engine's textures, so it is bound straight to stage 0 and the cached
   id is left saying nothing is bound -- which is true when this
   returns, and is what makes the next D3D_SetTexture bind again
   rather than trusting the cache. */
void D3D_OverlayDrawTexturedQuads(void* texture, const void* vertices,
                                  int triangleCount)
{
    IDirect3DTexture9* tex = (IDirect3DTexture9*)texture;

    if (!tex || !vertices || triangleCount <= 0)
        return;

    D3D_SetFixedFunctionFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    D3DRenderParams.d3dDev->lpVtbl->SetTexture(D3DRenderParams.d3dDev, 0,
                                               (IDirect3DBaseTexture9*)tex);

    /* Colour from the vertex, shape from the atlas: the texture is
       white, so modulating leaves the colour alone, and the alphas
       multiply so a translucent request stays translucent. */
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorOp,
                      D3DTSS_COLOROP, D3DTOP_MODULATE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg1,
                      D3DTSS_COLORARG1, D3DTA_TEXTURE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg2,
                      D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaOp,
                      D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaArg1,
                      D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaArg2,
                      D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTextureTransformFlags,
                      D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);

    D3DRenderParams.d3dDev->lpVtbl->DrawPrimitiveUP(
        D3DRenderParams.d3dDev, D3DPT_TRIANGLELIST, triangleCount,
        vertices, sizeof(tGdi_TexturedVertex));

    D3DRenderParams.d3dDev->lpVtbl->SetTexture(D3DRenderParams.d3dDev, 0, NULL);
    textureStageTypeConfig[0].d3dTextureID = -1;
}

void D3D_OverlayDrawQuads(const void* verts, int triangleCount)
{
    if (triangleCount <= 0)
        return;
    D3DRenderParams.d3dDev->lpVtbl->DrawPrimitiveUP(
        D3DRenderParams.d3dDev, D3DPT_TRIANGLELIST, triangleCount,
        verts, sizeof(tGdi_Vertex));
}

/* Whether this renderer has a device to draw through. The overlay
   runs from the message loop and can be asked to draw before one
   exists or after one has gone. */
int D3D_b_Ready(void)
{
    return D3DRenderParams.d3dDev != NULL;
}

const char* D3D_sz_Name(void)
{
    return "Direct3D 9";
}

void D3D_OverlayEnd(void)
{
    D3D_RestoreEverythingFromBackup();
}

void D3D_RastersSetAndDrawAQuad(int color, float x, float y, float w, float h, int flush)
{
    tVertexAndColor* quad;
    char* buffer;
    double right;
    double bottom;

    quad = (tVertexAndColor*)rastersDrawPrimitiveUPDataEnd;
    if (!rastersDrawPrimitiveUPDataEnd)
    {
        buffer = (char*)MEM_p_Alloc(16384u);
        memset(buffer, 0, 16384u);
        rastersDrawPrimitiveUPDataStart = buffer;
        quad = (tVertexAndColor*)buffer;
    }

    right = x + w;
    bottom = y + h;

    quad[0].v.x = x;
    quad[0].v.y = y;
    quad[0].color = color;

    quad[1].v.x = (float)right;
    quad[1].v.y = y;
    quad[1].color = color;    
    
    quad[2].v.x = x;
    quad[2].v.y = (float)bottom;
    quad[2].color = color;

    quad[3].v.x = x;
    quad[3].v.y = (float)bottom;
    quad[3].color = color;

    quad[4].v.x = (float)right;
    quad[4].v.y = y;
    quad[4].color = color;

    quad[5].v.x = (float)right;
    quad[5].v.y = (float)bottom;
    quad[5].color = color;
    //rastersDrawPrimitiveUPDataEnd += sizeof(tVertexAndColor) * 6;
    rastersDrawPrimitiveUPDataEnd = (char *)(quad + 6); // a vége az 6 db tVertexAndColor elemet fog tartalmazni, mivel a v6 az egy tVertexAndColor típusra mutató pointer
    if (flush)
        D3D_RastersDrawUPStream();
}

void D3D_DrawARaster(int color, char* name, float value, float y, float width)
{
    char text[32];

    tPfb_Quad quads[8];
    int       n;
    int       i;

    sprintf(text, "%5.3f", value);
    FNT_DrawText(FNT_RASTERS, name, 20, (unsigned int)y, 0xFFFFFFFF);
    FNT_DrawText(FNT_RASTERS, text, (unsigned int)(width - 50.0),
                 (unsigned int)y, 0xFFFFFFFF);
    /* The segments from perfbars.c, which the other renderer's display
       takes them from too. */
    n = PFB_i_BarQuads(quads, 8, (unsigned int)color, value, y, width);
    for (i = 0; i < n; i++)
        D3D_RastersSetAndDrawAQuad((int)quads[i].color, quads[i].x,
                                   quads[i].y, quads[i].w, quads[i].h, 0);
}

void Rasters_Update()
{
    D3D_ResetNow();
    double elapsed;
    int shown;
    int row;
    int raster;
    int kind;
    int barColor;
    double nextY;
    float y;
    float value;
    float scale;
    float viewHeight;
    float viewWidth;
    float fps;
    float barHeight;
    LARGE_INTEGER after;
    LARGE_INTEGER Frequency;
    LARGE_INTEGER PerformanceCount;
    D3DMATRIX mtx;
    int order[54];

    viewWidth = (float)D3DRenderParams.d3dViewPort.Width;
    viewHeight = (float)D3DRenderParams.d3dViewPort.Height;

    if (tweak_perf)
    {
        PRO_QPC_RecordTimeDecRef(53);
        PRO_QPC_RecordTimeDecRef(19);
        QueryPerformanceCounter(&PerfCounterStruct[47]);
        QueryPerformanceFrequency(&Frequency);
        QueryPerformanceCounter(&PerformanceCount);
        elapsed = (double)(PerformanceCount.QuadPart - qword_990B48);
        qword_990B48 = PerformanceCount.QuadPart;
        fps = PFB_f_Fps((int64_t)elapsed, Frequency.QuadPart);
        if (PFB_b_On(tweak_perf, fps, tweak_perf_fps_min))
        {
            D3D_SaveEverythingToBackup(1);
            mtx._43 = 0.0;
            mtx._42 = 0.0;
            mtx._41 = 0.0;
            mtx._34 = 0.0;
            mtx._32 = 0.0;
            mtx._31 = 0.0;
            mtx._24 = 0.0;
            mtx._23 = 0.0;
            mtx._21 = 0.0;
            mtx._14 = 0.0;
            mtx._13 = 0.0;
            mtx._12 = 0.0;
            mtx._44 = 1.0;
            mtx._33 = 1.0;
            mtx._22 = 1.0;
            mtx._11 = 1.0;
            memcpy(&d3dTransformMatrix, &mtx, sizeof(d3dTransformMatrix));
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, 2, &mtx);
            MTX_p_OrthoOffCenterRH((Mtx4x4WithoutAdditionalData*)&mtx,
                               0.0, viewWidth, viewHeight, 0.0, -1.0, 1.0);
            memcpy(&d3dProjectionMtx, &mtx, sizeof(d3dProjectionMtx));
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, 3, &mtx);
            D3D_SetVertexShader(0);
            D3D_SetFixedFunctionFVF(D3DFVF_DIFFUSE | D3DFVF_XYZ);
            if (renderStateConfig.d3d_zEnable)
            {
                renderStateConfig.d3d_zEnable = D3DZB_FALSE;
                D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ZENABLE, D3DZB_FALSE);
            }
            D3D_RenderStateSet(&renderStateConfig.d3dCullMode, D3DRS_CULLMODE, D3DCULL_NONE);
            D3D_RenderStateSet(&renderStateConfig.d3d_Lighting, D3DRS_LIGHTING, FALSE);
            D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, 0xf);
            D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            D3D_SetTexture(0, -1);
            D3D_SetTexture(1, -1);
            D3D_SetTexture(2, -1);
            D3D_SetTexture(3, -1);
            if (PFB_b_Band(fps, tweak_perf_fps_min))
                D3D_RastersSetAndDrawAQuad(0xFFFF0000, 0.0, 0.0, viewWidth,
                                           PFB_BAND_H, 0);
            if (PFB_b_Rows(tweak_perf))
            {
                PFB_Smooth(PRO_rasterSmoothedTicks,
                           PerfCountertimeSumArray, PFB_RASTERS);
                PFB_Order(order, PRO_rasterSmoothedTicks,
                          PFB_RASTERS);
                /* Narrowed on purpose, and the other display does
                   the same: the bars are measured from this number and
                   the two have to measure them from the same one. */
                scale = (float)PFB_d_Scale(tweak_perf_fps_target,
                                           Frequency.QuadPart);
                shown = PFB_i_Rows(tweak_perf,
                                   PFB_i_Fitting(PerfCountertimeSumArray,
                                                 rasterNames, order,
                                                 PFB_RASTERS, scale,
                                                 viewHeight));
                barHeight = (float)((double)shown * (double)PFB_ROW_H);
                D3D_RastersSetAndDrawAQuad(0x80000000, 0.0, PFB_FPS_Y,
                                           viewWidth, barHeight, 1);
                //nullsub_32();
                row = 0;
                for (y = PFB_FIRST_Y; row < shown; ++row)
                {
                    raster = order[row];
                    kind = rasterNames[raster].category;
                    value = PFB_f_Value(PerfCountertimeSumArray[raster],
                                        scale);
                    if (kind && value > 0.01)
                    {
                        barColor = (int)PFB_u_RowColour(raster);
                        D3D_DrawARaster(barColor, rasterNames[raster].name, value, y, viewWidth);
                        nextY = y + (double)PFB_ROW_H;
                        y = (float)nextY;
                        if (nextY > viewHeight)
                            break;
                    }
                }
                D3D_DrawARaster(0xFFFFFF, "Frame Rate", fps, PFB_FPS_Y,
                                viewWidth);
                //nullsub_32();
            }
            D3D_RastersDrawUPStream();
            D3D_RestoreEverythingFromBackup();
        }
        memset(PerfCountertimeSumArray, 0, sizeof(PerfCountertimeSumArray));
        QueryPerformanceCounter(&after);
        if (PerfCounterStruct[47].QuadPart)
            PerfCountertimeSumArray[47] += after.QuadPart - PerfCounterStruct[47].QuadPart;
        PerfCounterStruct[47].QuadPart = 0LL;
        QueryPerformanceCounter(&PerfCounterStruct[19]);
        QueryPerformanceCounter(&PerfCounterStruct[53]);
    }
}

void D3D_CycleThroughVBOs()
{
    d3dStreamCurrentOffset = 0;
    currentVBOSelected = (currentVBOSelected + 1) % 3u;
}

/* Whether this renderer has anything cached for a piece of geometry.
   The test is the index buffer alone, which is what the one caller
   that asks has always tested -- and is narrower than what gets
   freed: PC_FreeABackCache below also releases the vertex buffers and
   the UV buffer array. A geometry holding those but no index buffer
   would therefore be left holding them. Kept as it was. */
int D3D_b_GeometryHasCache(struct sGEOGRO* gro)
{
    return gro && gro->indexBuffer != NULL;
}

void D3D_DiscardGeometryCache(struct sGEOGRO* gro)
{
    if (gro)
        PC_FreeABackCache(gro);
}

void PC_FreeABackCache(struct sGEOGRO* geogro)
{
    //int v3;
    int i;

    if (geogro->vertexBuffer)
    {
        D3D_GEO_VB(geogro)->lpVtbl->Release(D3D_GEO_VB(geogro));
        geogro->vertexBuffer = NULL;
    }
    if (geogro->vertexBuffer2)
    {
        D3D_GEO_VB2(geogro)->lpVtbl->Release(D3D_GEO_VB2(geogro));
        geogro->vertexBuffer2 = NULL;
    }
    /* TODO FIXME
    v3 = *(_DWORD*)a1->gap4b;
    if (v3)
    {
        (*(void(__stdcall**)(_DWORD))(*(_DWORD*)v3 + 8))(*(_DWORD*)a1->gap4b);
        *(_DWORD*)a1->gap4b = 0;
    }
    */
    if (geogro->uvBuffers)
    {
        for (i = 0; i < geogro->uvBufferNum; ++i)
        {
            if (geogro->uvBuffers[i])
            {
                D3D_GEO_UVVB(geogro)[i]->lpVtbl->Release(D3D_GEO_UVVB(geogro)[i]);
                geogro->uvBuffers[i] = NULL;
            }
        }
        MEM_Free(geogro->uvBuffers);
        geogro->uvBuffers = NULL;
    }
    if (geogro->indexBuffer)
    {
        D3D_GEO_IB(geogro)->lpVtbl->Release(D3D_GEO_IB(geogro));
        geogro->indexBuffer = NULL;
    }
    COL_Finish();
    if (geogro->splitFrom)
        MEM_Free(geogro->splitFrom);
    geogro->splitFrom = NULL;
    geogro->splitNum = 0;
    if (geogro->around)
        MEM_Free(geogro->around);
    geogro->around = NULL;
}

void D3D_ReleaseMeshSpecificData(tGameObjectMain* gao)
{
    tGameObjectVisualObject* visual;
    tGEOGRO* geogro;
    tGEOSTATICLOD* lod;
    int i;

    if ((gao->flags & 0x4000) != 0)
    {
        visual = gao->basic->actorObjectOrVisualObject;
        geogro = (tGEOGRO*)visual->GROGEOOrSomethingElse;
        lod = (tGEOSTATICLOD*)visual->GROGEOOrSomethingElse;
        if (visual->GROGEOOrSomethingElse)
        {
            if (geogro->intf->id == 1)
            {
                if (geogro->triangleChunkCount && geogro->triangleChunks && geogro->vertexNum)
                    PC_FreeABackCache(geogro);
            }
            else if (lod->intf->id == 8)
            {
                for (i = 0; i < lod->lodNum; i++)
                {
                    if (lod->geo[i]->triangleChunkCount && lod->geo[i]->triangleChunks
                        && lod->geo[i]->vertexNum)
                        PC_FreeABackCache(lod->geo[i]);
                }
            }
        }
    }
}

void D3D_ReleaseMeshSpecificDataOfAWorld(tWorld* world)
{
    tableElemStructPF* elem;
    tableElemStructPF* last;
    tGameObjectMain* gao;
    tGroup* skeleton;
    tableDescStruct* table;
    tableElemStructPF* bone;
    tableElemStructPF* lastBone;

    if (world && world->objectTablePF.actElemNum)
    {
        last = ((tableElemStructPF*)(world->objectTablePF.nextElemPtr)) - 1;
        for (elem = world->objectTablePF.firstElemPtr; elem <= last; ++elem)
        {
            gao = (tGameObjectMain*)elem->objectPtr;
            if (!gao || ((uint8_t)(size_t)gao & 3) == 1)
                continue;
            D3D_ReleaseMeshSpecificData(gao);
            if ((gao->flags & 2) == 0)
                continue;
            skeleton = ((tGameObjectActorObject*)(gao->basic->actorObjectOrVisualObject))->skeletonGroup;
            if (!skeleton)
                continue;
            table = skeleton->tablePF;
            lastBone = ((tableElemStructPF*)(table->nextElemPtr)) - 1;
            for (bone = table->firstElemPtr; bone <= lastBone; ++bone)
            {
                if (bone->objectPtr && ((uint8_t)(size_t)bone->objectPtr & 3) != 1)
                    D3D_ReleaseMeshSpecificData((tGameObjectMain*)bone->objectPtr);
            }
        }
    }
}

void D3D_ReleaseWaterIndices()
{
    if (waterStreamData)
    {
        waterStreamData->lpVtbl->Release(waterStreamData);
        waterStreamData = NULL;
        waterIndexData->lpVtbl->Release(waterIndexData);
        waterIndexData = NULL;
    }
}

void D3D_ReleaseSunRenderTargetAndTexture(struct sGfxSunD3DSpecificData* sun)
{
    if (sun->d3dTexture)
    {
        sun->d3dRenderTarget->lpVtbl->Release(sun->d3dRenderTarget);
        sun->d3dRenderTarget = NULL;
        sun->d3dTexture->lpVtbl->Release(sun->d3dTexture);
        sun->d3dTexture = NULL;
    }
}

void D3D_ReleaseSunSurfaces()
{
    int i;

    for (i = 0; i < 16; i++)
    {
        if (gD3dSunSurfaces[i])
            D3D_ReleaseSunRenderTargetAndTexture(gD3dSunSurfaces[i]);
    }
}

void D3D_ReleaseEveryCache()
{
    int i;

    D3D_ReleaseWaterIndices();
    D3D_ReleaseSunSurfaces();
    D3D_ReleaseEverything();
    D3D_ReleaseMeshSpecificDataOfAWorld(WOR_gpst_CurrentWorld);
    if (D3DRenderParams.d3dTextures)
    {
        for (i = 0; i < D3DRenderParams.d3dTextureNum; i++)
        {
            if (D3DRenderParams.d3dTextures[i])
                D3DRenderParams.d3dTextures[i]->lpVtbl->Release(D3DRenderParams.d3dTextures[i]);
        }
        MEM_Free(D3DRenderParams.d3dTextures);
        D3DRenderParams.d3dTextures = NULL;
    }
}

int D3D_CalculateStride(unsigned int fvf)
{
    int stride;
    unsigned int texCount;
    unsigned int texSizes;

    stride = 0;
    switch (fvf & 0x400E)
    {
    case 2u:
        stride = 12;
        break;
    case 4u:
    case 6u:
        stride = 16;
        break;
    case 8u:
        stride = 20;
        break;
    case 0xAu:
        stride = 24;
        break;
    case 0xCu:
        stride = 28;
        break;
    case 0xEu:
        stride = 32;
        break;
    default:
        break;
    }
    if ((fvf & 0x10) != 0)
        stride += 12;
    if ((fvf & 0x20) != 0)
        stride += 4;
    if ((fvf & 0x40) != 0)
        stride += 4;
    if ((fvf & 0x80u) != 0)
        stride += 4;
    texCount = (fvf >> 8) & 0xF;
    texSizes = (fvf >> 16) & 0xffff;
    if (texSizes)
    {
        for (; texCount; --texCount)
        {
            switch (texSizes & 3)
            {
            case 0u:
                stride += 8;
                break;
            case 1u:
                stride += 12;
                break;
            case 2u:
                stride += 16;
                break;
            case 3u:
                stride += 4;
                break;
            }
            texSizes >>= 2;
        }
    }
    else
    {
        stride += 8 * texCount;
    }
    return stride;
}

void D3D_CreateThreeVbos()
{
    int i;
    int result;

    for (i = 0; i < 3; i++)
    {
        result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
            D3DRenderParams.d3dDev,
            2097152,
            D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
            D3DFVF_TEX1 | D3DFVF_DIFFUSE | D3DFVF_XYZ,
            D3DPOOL_DEFAULT,
            &VBOs[i],
            NULL);
        D3D_ExitIfFailed(result);
    }
}

void D3D_CreateVBOs()
{
    int result;

    D3D_CreateThreeVbos();
    D3DRenderParams.prevVertexElemIdx2 = 0;
    D3DRenderParams.startVertexElemIdx2 = 0;
    D3DRenderParams.currTargetGao = 0;
    D3DRenderParams.xyzFVF = D3DFVF_XYZ;
    D3DRenderParams.stride2 = D3D_CalculateStride(D3DFVF_XYZ);
    result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
        D3DRenderParams.d3dDev,
        65535 * D3DRenderParams.stride2,
        D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
        D3DRenderParams.xyzFVF,
        D3DPOOL_DEFAULT,
        &D3DRenderParams.d3dXYZVB,
        NULL);
    D3D_ExitIfFailed(result);
    D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle = 0;
    D3DRenderParams.currVertexStartOffset = 0;
    D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle = 0;
    D3DRenderParams.normalsFVF = D3DFVF_NORMAL;
    D3DRenderParams.d3dStride = D3D_CalculateStride(D3DFVF_NORMAL);
    result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
        D3DRenderParams.d3dDev,
        65535 * D3DRenderParams.d3dStride,
        D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
        D3DRenderParams.normalsFVF,
        D3DPOOL_DEFAULT,
        &D3DRenderParams.d3dNormalsBuffer,
        NULL);
    D3D_ExitIfFailed(result);
    D3DRenderParams.prevVertexElemIdx = 0;
    D3DRenderParams.startVertexElemIdx = 0;
    D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 = 0;
    D3DRenderParams.colorsFVF = D3DFVF_DIFFUSE;
    D3DRenderParams.stride = D3D_CalculateStride(D3DFVF_DIFFUSE);
    result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
        D3DRenderParams.d3dDev,
        262143 * D3DRenderParams.stride,
        D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
        D3DRenderParams.colorsFVF,
        D3DPOOL_DEFAULT,
        &D3DRenderParams.d3dColorsVB,
        NULL);
    D3D_ExitIfFailed(result);
}

void D3D_SetColorWriteEnable(char flags)
{
    int mask;

    mask = 0;
    if ((flags & 0x20) == 0)
        mask = D3DCOLORWRITEENABLE_ALPHA;
    if ((flags & 0x40) == 0)
        mask |= (D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, mask);
}

void D3D_SetCullingParams()
{
    int drawMask;
    int cullMode;

    drawMask = gpst_DX_stDD->drawMaskAllowedStuffCurrent;
    if ((drawMask & 0x800) != 0)
    {
        if ((drawMask & 0x2000) == 0)
            cullMode = D3DCULL_CCW;
        else
            cullMode = D3DCULL_CW;
    }
    else
    {
        cullMode = 1;
    }
    D3D_RenderStateSet(&renderStateConfig.d3dCullMode, D3DRS_CULLMODE, cullMode);
}

void D3D_SetTextureStageStates(int stage, int textureID)
{
    if (textureID == -1)
    {
        if (textureStageTypeConfig[stage].d3d_colorarg1)
        { 
            textureStageTypeConfig[stage].d3d_colorarg1 = D3DTA_DIFFUSE;
            D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        }
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorOp, 1, D3DTOP_SELECTARG1);
        if (textureStageTypeConfig[stage].d3d_alphaArg1)
        {
            textureStageTypeConfig[stage].d3d_alphaArg1 = D3DTA_DIFFUSE;
            D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        }
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaOp, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    }
    else if (textureID != -2)
    {
        if (D3DRenderParams.tweak_ae_d2x && GDI_gi_Diffuse2x && textureID >= 0)
        {
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorOp, D3DTSS_COLOROP, D3DTOP_MODULATE2X);
        }
        else
        {
            D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorOp, D3DTSS_COLOROP, D3DTOP_MODULATE);
        }
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaOp, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_colorarg1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        if (textureStageTypeConfig[stage].d3d_colorarg2)
        {
            textureStageTypeConfig[stage].d3d_colorarg2 = D3DTA_DIFFUSE;
            D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        }
        D3D_StageStateSet(stage, &textureStageTypeConfig[stage].d3d_alphaArg1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        if (textureStageTypeConfig[stage].d3d_alphaArg2)
        {
            textureStageTypeConfig[stage].d3d_alphaArg2 = D3DTA_DIFFUSE;
            D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, stage, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        }
    }
}

void D3D_SetAlphaTestParams(unsigned int mask, int16_t flags)
{
    int compare;

    if ((flags & 0x10) != 0)
    {
        if (renderStateConfig.d3dAlphaTest != 1)
        {
            renderStateConfig.d3dAlphaTest = 1;
            D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ALPHATESTENABLE, TRUE);
        }
        compare = D3DCMP_LESS;
        if ((flags & 0x80u) == 0)
            compare = D3DCMP_GREATER;
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaFunc, D3DRS_ALPHAFUNC, compare);
        if (renderStateConfig.d3dAlphaRef != ((mask >> 22) & 0xFC))
        {
            renderStateConfig.d3dAlphaRef = (mask >> 22) & 0xFC;
            D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ALPHAREF, (mask >> 22) & 0xFC);
        }
    }
    else if (renderStateConfig.d3dAlphaTest)
    {
        renderStateConfig.d3dAlphaTest = 0;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ALPHATESTENABLE, FALSE);
    }
    D3DRenderParams.colorMaskAlpha = (flags & 0x400) != 0 ? 0xFF000000 : 0;
}

void D3D_SetAlphaBlendingOptions(unsigned int mask, char flags)
{
    int destBlend;

    d3d_alphablendIsCase3 = 0;
    switch (((mask >> 16) & 0xffff) & 0xF)
    {
    case 0:
    case 7:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, FALSE);
        D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_ONE);
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_ZERO);
        return;
    case 1:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        if (flags >= 0)
        {
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            destBlend = 6;
        }
        else
        {
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_INVSRCALPHA);
            destBlend = 5;
        }
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, destBlend);
        return;
    case 2:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_ONE);
        if (flags >= 0)
            destBlend = D3DBLEND_INVSRCALPHA;
        else
            destBlend = D3DBLEND_SRCALPHA;
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, destBlend);
        return;
    case 3:
        d3d_alphablendIsCase3 = 1;
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        if (flags >= 0)
        {
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_DESTALPHA);
            D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_INVDESTALPHA);
        }
        else
        {
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_INVDESTALPHA);
            D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, 7);
        }
        return;
    case 4:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        if (flags >= 0)
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_DESTALPHA);
        else
            D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_INVDESTALPHA);
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_ONE);
        return;
    case 5:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_ONE);
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_ONE);
        return;
    case 6:
    case 8:
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, TRUE);
        D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, D3DRS_SRCBLEND, D3DBLEND_ZERO);
        D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, D3DRS_DESTBLEND, D3DBLEND_INVSRCCOLOR);
        return;
    default:
        return;
    }
}

void D3D_SetFogParams(unsigned int mask)
{
    int mode;
    int enable;
    int color;

    mode = D3DRenderParams.d3dFogModeProbably;
    enable = (gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x4000) != 0 && D3DRenderParams.d3dFogModeProbably;
    if (renderStateConfig.d3dFogEnable != enable)
    {
        renderStateConfig.d3dFogEnable = enable;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FOGENABLE, enable);
        mode = D3DRenderParams.d3dFogModeProbably;
    }
    if (!mode)
        return;
    switch (HIWORD(mask) & 0xF)
    {
    case 0:
    case 1:
    case 3:
    case 7:
        if (mode == 1)
            return;
        color = D3DRenderParams.d3dFogColor;
        D3DRenderParams.d3dFogModeProbably = 1;
        break;
    case 2:
    case 4:
        if (mode == 5)
            return;
        color = D3DRenderParams.d3dFogColor;
        D3DRenderParams.d3dFogModeProbably = 5;
        break;
    case 5:
    case 6:
        if (mode == 3)
            return;
        color = D3DRenderParams.d3dFogColor2Case5and6;
        D3DRenderParams.d3dFogModeProbably = 3;
        break;
    default:
        return;
    }
    D3D_RenderStateSet(&renderStateConfig.d3dFogColor, D3DRS_FOGCOLOR, color);
}

/* A shadow takes light away by what its texture holds: nothing beside the shape. The fog mixed its own colour into that,
   and every triangle the shadow touched went dark from edge to edge, the more the further, on and off as somebody walked.
   So the shadow fades into black there, that is, away. Kind 8 leaves the fog as it finds it: given back afterwards. */
void D3D_ShadowFog(int on)
{
#ifdef __vita__
    extern int pf_gpu_old;      /* gxm_render.cpp; 2147483648: as before */
    static int was, black;

    if (on ? black || (pf_gpu_old & (int)0x80000000) != 0 || !renderStateConfig.d3dFogEnable : !black)
        return;
    if (on)
        was = renderStateConfig.d3dFogColor;
    black = on;
    D3D_RenderStateSet(&renderStateConfig.d3dFogColor, D3DRS_FOGCOLOR, on ? 0 : was);
#else
    (void)on;
#endif
}

#ifdef __vita__
static void D3D_l_SetStates(int textureID, int flags, char mode);
extern int VIT_gi_Ab;       /* vita/essai.c */

/* Every material ends on Texture_Init(-1, 39, 0), which puts back some ten states, and the next begins by setting all
   of these again. So that last call is only noted down. The next one makes it useless when it sets everything it
   would have set; in every other case D3D_ResetNow does it first. What it leaves in the caches of this file is
   written at once: a texture bound behind the cache is still bound again, as before. */
static int resetPending, resetMask;

#if defined(ETATS_VERIFIE) || defined(OMBRES_VERIFIE)
/* Both ways, the old one on a device that does nothing, and the two caches compared */
typedef struct
{
    tD3dRenderStateConfigStruct render;
    tD3dTextureStageTypeStruct stage;
    tD3dSamplerConfigStruct sampler;
    int fog, alpha, case3;
} tStates;

static tStates statesThen, statesWanted;
static unsigned statesNum[4];   /* put off, made useless, differences, changed meanwhile */
static HRESULT D3D_l_QuietRender(IDirect3DDevice9* d, D3DRENDERSTATETYPE s, DWORD v) { return 0; }
static HRESULT D3D_l_QuietStage(IDirect3DDevice9* d, DWORD n, D3DTEXTURESTAGESTATETYPE s, DWORD v) { return 0; }
static HRESULT D3D_l_QuietSampler(IDirect3DDevice9* d, DWORD n, D3DSAMPLERSTATETYPE s, DWORD v) { return 0; }
static HRESULT D3D_l_QuietTexture(IDirect3DDevice9* d, DWORD n, IDirect3DBaseTexture9* t) { return 0; }

static void D3D_l_StatesTake(tStates* to)
{
    memset(to, 0, sizeof(*to));
    to->render = renderStateConfig; to->stage = textureStageTypeConfig[0]; to->sampler = samplerConfig[0];
    to->fog = D3DRenderParams.d3dFogModeProbably; to->alpha = D3DRenderParams.colorMaskAlpha; to->case3 = d3d_alphablendIsCase3;
}

static void D3D_l_StatesPut(const tStates* from)
{
    renderStateConfig = from->render; textureStageTypeConfig[0] = from->stage; samplerConfig[0] = from->sampler;
    D3DRenderParams.d3dFogModeProbably = from->fog; D3DRenderParams.colorMaskAlpha = from->alpha; d3d_alphablendIsCase3 = from->case3;
}

/* the old way, from `from`: its result in `to`; nothing else moves */
static void D3D_l_StatesOldWay(const tStates* from, tStates* to, int textureID, int flags, char mode)
{
    static IDirect3DDevice9Vtbl table = { .SetRenderState = D3D_l_QuietRender, .SetTextureStageState = D3D_l_QuietStage,
                                          .SetSamplerState = D3D_l_QuietSampler, .SetTexture = D3D_l_QuietTexture };
    static IDirect3DDevice9 quiet = { &table };
    IDirect3DDevice9* const device = D3DRenderParams.d3dDev;
    const int kind2 = gpst_DX_stDD->rasters[2].kind, kind3 = gpst_DX_stDD->rasters[3].kind;
    tStates now;

    D3D_l_StatesTake(&now);
    D3D_l_StatesPut(from);
    D3DRenderParams.d3dDev = &quiet;
    D3D_l_SetStates(textureID, flags, mode);
    D3DRenderParams.d3dDev = device;
    D3D_l_StatesTake(to);
    D3D_l_StatesPut(&now);
    gpst_DX_stDD->rasters[2].kind = kind2; gpst_DX_stDD->rasters[3].kind = kind3;
}

/* the texture coordinates are not the reset's: set in between, they stay */
static int D3D_l_b_StatesDiffer(tStates* a, const tStates* b)
{
    a->stage.d3dTexCoordIndex = b->stage.d3dTexCoordIndex;
    a->stage.d3dTextureTransformFlags = b->stage.d3dTextureTransformFlags;
    return memcmp(a, b, sizeof(*a)) != 0;
}

static void D3D_l_StatesCompare(tStates* wanted, const char* when, int flags)
{
    tStates have;
    int i;

    D3D_l_StatesTake(&have);
    if (!D3D_l_b_StatesDiffer(wanted, &have))
        return;
    if (statesNum[2]++ < 20)
        for (i = 0; i < (int)(sizeof(have) / 4); i++)
            if (((int*)wanted)[i] != ((int*)&have)[i])
                GDI_OutputDebugString("REGLAGES %s (%x) : case %d, %x au lieu de %x\n", when, flags, i, ((int*)&have)[i], ((int*)wanted)[i]);
}

static void D3D_l_StatesMeanwhile(void)
{
    tStates have;

    D3D_l_StatesTake(&have);
    statesNum[3] += D3D_l_b_StatesDiffer(&statesThen, &have);
}
#endif

#ifdef OMBRES_VERIFIE
/* Check build, for the shadows left out (graphicsobjects/shadow.c): the settings as they would be had each been made.
   0 starts from those in force; 1 makes one more on paper; 2 also, then compares, the texture coordinates left out, as
   the shadow sets them next; 3 compares everything. */
int D3D_i_CheckStates(int what, int texture, int flags)
{
    static tStates paper;
    static int uvMode;
    tStates have, next;

    D3D_ResetNow();
    if (what == 0)
    {
        D3D_l_StatesTake(&paper);
        uvMode = GDI_gi_TextureUVMode;
        return 0;
    }
    if (what != 3)
    {
        D3D_l_StatesOldWay(&paper, &next, texture, flags, 0);
        paper = next;
        if (what == 1)
        {
            paper.stage.d3dTexCoordIndex = 0; paper.stage.d3dTextureTransformFlags = 0;
            uvMode = 0;
            return 0;
        }
    }
    D3D_l_StatesTake(&have);
    if (what == 2)
        return D3D_l_b_StatesDiffer(&paper, &have);
    return memcmp(&paper, &have, sizeof(have)) != 0 || uvMode != GDI_gi_TextureUVMode;
}
#endif

void D3D_ResetNow(void)
{
    int mask, kind2, kind3;

    if (!resetPending)
        return;
    resetPending = 0;
    mask = gpst_DX_stDD->drawMaskAllowedStuffCurrent;
    kind2 = gpst_DX_stDD->rasters[2].kind;
    kind3 = gpst_DX_stDD->rasters[3].kind;
#ifdef ETATS_VERIFIE
    D3D_l_StatesMeanwhile();
#endif
    gpst_DX_stDD->drawMaskAllowedStuffCurrent = resetMask;
    D3D_l_SetStates(-1, 39, 0);
    gpst_DX_stDD->drawMaskAllowedStuffCurrent = mask;
    gpst_DX_stDD->rasters[2].kind = kind2;
    gpst_DX_stDD->rasters[3].kind = kind3;
#ifdef ETATS_VERIFIE
    D3D_l_StatesCompare(&statesWanted, "remis", 39);
#endif
}

void D3D_l_Texture_Init(int textureID, int flags, char mode)
{
    if (resetPending && (mode & 3) != 2)
    {
        /* 8 to 15 leave the blending or the fog's colour alone, and texture -2 its stage */
        if ((mode & 3) == 0 && ((flags >> 16) & 0xF) < 8 && textureID != -2)
        {
            resetPending = 0;
#ifdef ETATS_VERIFIE
            {
                tStates wanted;

                D3D_l_StatesMeanwhile();
                statesNum[1]++;
                D3D_l_StatesOldWay(&statesWanted, &wanted, textureID, flags, mode);
                D3D_l_SetStates(textureID, flags, mode);
                D3D_l_StatesCompare(&wanted, "suivant", flags);
                return;
            }
#endif
        }
        else
            D3D_ResetNow();
    }
    if (VIT_gi_Ab && textureID == -1 && flags == 39 && (mode & 3) == 0)
    {
#ifdef ETATS_VERIFIE
        tStates now;

        D3D_l_StatesTake(&now);
        D3D_l_StatesOldWay(&now, &statesWanted, textureID, flags, mode);
        statesNum[0]++;
#endif
        D3D_SetTexture(0, -1);
        D3DRenderParams.colorMaskAlpha = 0;
        d3d_alphablendIsCase3 = 0;
        gpst_DX_stDD->rasters[2].kind = textureID;
        gpst_DX_stDD->rasters[3].kind = flags;
        resetMask = gpst_DX_stDD->drawMaskAllowedStuffCurrent;
        resetPending = 1;
#ifdef ETATS_VERIFIE
        D3D_l_StatesTake(&statesThen);
#endif
        return;
    }
    D3D_l_SetStates(textureID, flags, mode);
}

static void D3D_l_SetStates(int textureID, int flags, char mode)
#else
void D3D_l_Texture_Init(int textureID, int flags, char mode)
#endif
{
    int filter;

    if ((mode & 1) != 0)
    {
        if (D3DRenderParams.textureUVIsProjected)
        {
            GDI_gi_TextureUVMode = 4;
            memcpy(d3dTransformationMatrix, &D3DRenderParams.transformationMatrix, sizeof(D3DMATRIX));
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_TEXTURE0, (D3DMATRIX*)&D3DRenderParams.transformationMatrix);
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTexCoordIndex, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
            if (textureStageTypeConfig[0].d3dTextureTransformFlags != (D3DTTFF_PROJECTED | D3DTTFF_COUNT3))
            {
                textureStageTypeConfig[0].d3dTextureTransformFlags = D3DTTFF_PROJECTED | D3DTTFF_COUNT3;
                D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, 0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_PROJECTED | D3DTTFF_COUNT3);
            }
        }
        else
        {
            GDI_gi_TextureUVMode = 5;
            memcpy(d3dTransformationMatrix, &D3DRenderParams.transformationMatrix, sizeof(D3DMATRIX));
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_TEXTURE0, (D3DMATRIX*)&D3DRenderParams.transformationMatrix);
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTexCoordIndex, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTextureTransformFlags, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
        }
        D3D_SamplerStateSet(0, &samplerConfig[0].d3d_addressu, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        D3D_SamplerStateSet(0, &samplerConfig[0].d3d_addressv, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        D3D_SamplerStateSet(0, &samplerConfig[0].d3d_minfilter, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        D3D_SamplerStateSet(0, &samplerConfig[0].d3d_magfilter, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorOp, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        if (textureStageTypeConfig[0].d3d_colorarg1)
        {
            textureStageTypeConfig[0].d3d_colorarg1 = D3DTA_DIFFUSE;
            D3DRenderParams.d3dDev->lpVtbl->SetTextureStageState(D3DRenderParams.d3dDev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        }
        D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaOp, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaArg1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        D3D_SetTexture(0, -2);
        D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaTest, D3DRS_ALPHATESTENABLE, FALSE);
        D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, D3DRS_ZWRITEENABLE, FALSE);
        D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, D3DRS_ALPHABLENDENABLE, FALSE);
    }
    else if ((mode & 2) == 0)
    {
        if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x10) != 0)
        {
            D3D_RenderStateSet(&renderStateConfig.d3dFillMode, D3DRS_FILLMODE, D3DFILL_SOLID);
        }
        else if (renderStateConfig.d3dFillMode != D3DFILL_WIREFRAME)
        {
            renderStateConfig.d3dFillMode = D3DFILL_WIREFRAME;
            D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FILLMODE, D3DFILL_WIREFRAME);
        }
        if (renderStateConfig.d3d_zEnable != ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x1000000) != 0 ? D3DRenderParams.d3d_defaultZEnable : 0))
        {
            renderStateConfig.d3d_zEnable = (gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x1000000) != 0 ? D3DRenderParams.d3d_defaultZEnable : 0;
            D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ZENABLE, renderStateConfig.d3d_zEnable);
        }
        D3D_RenderStateSet(&renderStateConfig.d3d_zFunc, D3DRS_ZFUNC, 4 - ((flags & 0x100) != 0));
        if (renderStateConfig.d3d_zWriteEnable != ((flags & 0x200) == 0))
        {
            renderStateConfig.d3d_zWriteEnable = (flags & 0x200) == 0;
            D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_ZWRITEENABLE, renderStateConfig.d3d_zWriteEnable);
        }
        D3D_SetCullingParams();
        D3D_SetTexture(0, textureID);
        D3D_SetTextureStageStates(0, textureID);
        if (samplerConfig[0].d3d_addressu != (~(2 * (uint8_t)flags) & 2 | 1))
        {
            samplerConfig[0].d3d_addressu = ~(2 * (uint8_t)flags) & 2 | 1;
            D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, 0, D3DSAMP_ADDRESSU, samplerConfig[0].d3d_addressu);
        }
        if (samplerConfig[0].d3d_addressv != (~(uint8_t)flags & 2 | 1))
        {
            samplerConfig[0].d3d_addressv = ~(uint8_t)flags & 2 | 1;
            D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, 0, D3DSAMP_ADDRESSV, samplerConfig[0].d3d_addressv);
        }
        filter = ((flags & 4) != 0) + 1;
        if (samplerConfig[0].d3d_minfilter != filter)
        {
            samplerConfig[0].d3d_minfilter = ((flags & 4) != 0) + 1;
            D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, 0, D3DSAMP_MINFILTER, samplerConfig[0].d3d_minfilter);
        }
        if (samplerConfig[0].d3d_magfilter != filter)
        {
            samplerConfig[0].d3d_magfilter = ((flags & 4) != 0) + 1;
            D3DRenderParams.d3dDev->lpVtbl->SetSamplerState(D3DRenderParams.d3dDev, 0, D3DSAMP_MAGFILTER, samplerConfig[0].d3d_magfilter);
        }
        D3D_SamplerStateSet(0, &samplerConfig[0].d3d_mipfilter, D3DSAMP_MIPFILTER, ((flags & 8) != 0) + 1);
        D3D_SamplerStateSetF(0, &samplerConfig[0].d3d_mipmaplodbias, D3DSAMP_MIPMAPLODBIAS, tweak_mipmaplodbias);
        D3D_SetColorWriteEnable(flags);
        D3D_SetAlphaTestParams(flags, flags & 0xFFF);
        D3D_SetAlphaBlendingOptions(flags, flags);
        D3D_SetFogParams(flags);
        gpst_DX_stDD->rasters[2].kind = textureID; // TODO FIXME, itt nem volt az IDAban kind, jó ez így?
        gpst_DX_stDD->rasters[3].kind = flags; // TODO FIXME, itt nem volt az IDAban kind, jó ez így?
    }
}

BOOL D3D_CheckDeviceFormatSupported(int usage, int resourceType, int format)
{
    return D3DRenderParams.d3d_if->lpVtbl->CheckDeviceFormat(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DDEVTYPE_HAL, D3DRenderParams.d3d_AdapterFormat, usage, resourceType, format) >= 0;
}

BOOL D3D_CheckDepthStencilMatch(int renderFormat, int depthFormat)
{
    return D3DRenderParams.d3d_if->lpVtbl->CheckDepthStencilMatch(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DDEVTYPE_HAL, D3DRenderParams.d3d_AdapterFormat, renderFormat, depthFormat) >= 0;
}

int D3D_SelectSupportedDeviceFormat(int format)
{
    if (D3D_CheckDeviceFormatSupported(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D32) && D3D_CheckDepthStencilMatch(format, D3DFMT_D32))
        return D3DFMT_D32;
    if (D3D_CheckDeviceFormatSupported(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D24X8) && D3D_CheckDepthStencilMatch(format, D3DFMT_D24X8))
        return D3DFMT_D24X8;
    if (D3D_CheckDeviceFormatSupported(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D16) && D3D_CheckDepthStencilMatch(format, D3DFMT_D16))
        return D3DFMT_D16;
    if (D3D_CheckDeviceFormatSupported(D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, D3DFMT_D16_LOCKABLE) && D3D_CheckDepthStencilMatch(format, D3DFMT_D16_LOCKABLE))
        return D3DFMT_D16_LOCKABLE;
    return D3DFMT_UNKNOWN;
}

void D3D_CreateWaterTexture()
{
    int result;
    int format;

    result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev,
        512,
        512,
        1,
        D3DUSAGE_RENDERTARGET,
        D3DFMT_A8R8G8B8,
        D3DPOOL_DEFAULT,
        &waterTexture,
        NULL);
    D3D_ExitIfFailed(result);
    waterTexture->lpVtbl->GetSurfaceLevel(waterTexture, 0, &d3dWaterRTtoSet);
    format = D3D_SelectSupportedDeviceFormat(D3DFMT_A8R8G8B8);
    result = D3DRenderParams.d3dDev->lpVtbl->CreateDepthStencilSurface(D3DRenderParams.d3dDev,
        512,
        512,
        format,
        D3DMULTISAMPLE_NONE,
        0,
        FALSE,
        &d3dDSSurfaceToSet,
        NULL);
    D3D_ExitIfFailed(result);
}

void D3D_CreateFullScreenTextureAndGetDepthStencilSurface()
{
    int result;

    result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev,
        D3DRenderParams.presentParams.BackBufferWidth,
        D3DRenderParams.presentParams.BackBufferHeight,
        1,
        D3DUSAGE_RENDERTARGET,
        D3DRenderParams.presentParams.BackBufferFormat,
        D3DPOOL_DEFAULT,
        &D3DRenderParams.blurTex,
        NULL);
    D3D_ExitIfFailed(result);
    D3DRenderParams.d3dDev->lpVtbl->GetDepthStencilSurface(D3DRenderParams.d3dDev, &D3DRenderParams.newZStencil);
}

void D3D_PresentAndClear()
{
    D3DRenderParams.d3dDev->lpVtbl->GetDepthStencilSurface(D3DRenderParams.d3dDev, &D3DRenderParams.pDepthStencilSurface);
    D3DRenderParams.d3dDev->lpVtbl->GetBackBuffer(D3DRenderParams.d3dDev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &(D3DRenderParams.pBackBuffers[0]));
    D3DRenderParams.d3dDev->lpVtbl->Present(D3DRenderParams.d3dDev, NULL, NULL, NULL, NULL);
    D3DRenderParams.d3dDev->lpVtbl->GetBackBuffer(D3DRenderParams.d3dDev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &(D3DRenderParams.pBackBuffers[1]));
    D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    D3DRenderParams.d3dDev->lpVtbl->Present(D3DRenderParams.d3dDev, NULL, NULL, NULL, NULL);
    D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
}



void D3D_InitEverything(tGdi_DisplayData* dd)
{
    int i;
    int result;
    D3DVERTEXELEMENT9 decl[4];
    IDirect3DSurface9* surf;

    D3D_CreateVBOs();
    decl[0].Stream = 0;
    decl[0].Offset = 0;
    decl[0].Type = 2;
    decl[0].Method = 0;
    decl[0].Usage = 0;
    decl[0].UsageIndex = 0;
    decl[1].Stream = 1;
    decl[1].Offset = 0;
    decl[1].Type = 4;
    decl[1].Method = 0;
    decl[1].Usage = 10;
    decl[1].UsageIndex = 0;
    decl[2].Stream = 255;
    decl[2].Offset = 0;
    decl[2].Type = 17;
    decl[2].Method = 0;
    decl[2].Usage = 0;
    decl[2].UsageIndex = 0;
    D3DRenderParams.d3dDev->lpVtbl->CreateVertexDeclaration(D3DRenderParams.d3dDev, decl, &D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull);
    decl[0].Stream = 0;
    decl[0].Offset = 0;
    decl[0].Type = 2;
    decl[0].Method = 0;
    decl[0].Usage = 0;
    decl[0].UsageIndex = 0;
    decl[1].Stream = 1;
    decl[1].Offset = 0;
    decl[1].Type = 4;
    decl[1].Method = 0;
    decl[1].Usage = 10;
    decl[1].UsageIndex = 0;
    decl[2].Stream = 2;
    decl[2].Offset = 0;
    decl[2].Type = 2;
    decl[2].Method = 0;
    decl[2].Usage = 3;
    decl[2].UsageIndex = 0;
    decl[3].Stream = 255;
    decl[3].Offset = 0;
    decl[3].Type = 17;
    decl[3].Method = 0;
    decl[3].Usage = 0;
    decl[3].UsageIndex = 0;
    D3DRenderParams.d3dDev->lpVtbl->CreateVertexDeclaration(D3DRenderParams.d3dDev, decl, &D3DRenderParams.d3dVertexDeclaration);
    decl[0].Stream = 0;
    decl[0].Offset = 0;
    decl[0].Type = 2;
    decl[0].Method = 0;
    decl[0].Usage = 0;
    decl[0].UsageIndex = 0;
    decl[1].Stream = 1;
    decl[1].Offset = 0;
    decl[1].Type = 4;
    decl[1].Method = 0;
    decl[1].Usage = 10;
    decl[1].UsageIndex = 0;
    decl[2].Stream = 2;
    decl[2].Offset = 0;
    decl[2].Type = 1;
    decl[2].Method = 0;
    decl[2].Usage = 5;
    decl[2].UsageIndex = 0;
    decl[3].Stream = 255;
    decl[3].Offset = 0;
    decl[3].Type = 17;
    decl[3].Method = 0;
    decl[3].Usage = 0;
    decl[3].UsageIndex = 0;
    D3DRenderParams.d3dDev->lpVtbl->CreateVertexDeclaration(D3DRenderParams.d3dDev, decl, &D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull);
    gpst_DX_stDD = dd;
#ifdef __vita__
    resetPending = 0;   /* everything is set again below */
#endif
    dd->rasters[3].kind = 0; // TODO FIXME ez biztos jó így ???? megnézni. az idaban csak siman a1->rasters[3] = 0 van de az nem jó
    D3D_SetViewPort(0,
        (D3DRenderParams.Rect.bottom - (D3DRenderParams.Rect.right - D3DRenderParams.Rect.left) - D3DRenderParams.Rect.top) / 2,
        D3DRenderParams.Rect.right - D3DRenderParams.Rect.left, D3DRenderParams.Rect.right - D3DRenderParams.Rect.left);
    
    if ((D3DRenderParams.d3dcaps.Caps2 & D3DCAPS2_CANAUTOGENMIPMAP) != 0
        && !D3DRenderParams.argbIsSupportedForTextures
        && D3DRenderParams.d3d_if->lpVtbl->CheckDeviceFormat(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, 1, D3DRenderParams.d3d_AdapterFormat,
            D3DUSAGE_AUTOGENMIPMAP, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8) >= 0) 
    {
        D3DRenderParams.argbIsSupportedForTextures = 1;
    }
    D3D_SetInitialRenderStates();
    D3D_SetInitialSamplerStates();
    D3D_SetInitialTextureStageStates();
    D3D_l_Texture_Init(-1, -1, 0);
    D3D_SetProjectionMatrix(&dd->ct.cam);
    D3D_CreateWaterTexture();
    D3D_RenderStateSet(&renderStateConfig.d3d_zEnable, D3DRS_ZENABLE, D3DRenderParams.d3d_defaultZEnable);
    D3DRenderParams.tweak_ae_d2x = D3DRenderParams.d3dcaps.TextureOpCaps & D3DTEXOPCAPS_MODULATE2X;
    GDI_gi_TextureUVMode = 0;
    GDI_gi_Diffuse2x = 0;
    memset(&D3DRenderParams.transformationMatrix, 0, 64u);
    D3DRenderParams.textureUVIsProjected = 1;
    D3DRenderParams.isDepthBlurOn = 0;
    D3DRenderParams.tweak_zonalpha = 0;
    D3DRenderParams.sunEffectIsOn = 0;
    D3DRenderParams.tweak_ae_noflare = D3DRenderParams.d3dcaps.MaxSimultaneousTextures < 4u;
    D3D_CreateFullScreenTextureAndGetDepthStencilSurface();
    D3D_PresentAndClear();
    D3D_CreateBlurTextures();
    D3D_AETexturesInit();
    //*(_DWORD*)&v5[3].Stream = v4; / ????
    for (i = 7; i >= 0; i--)
    {
        result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, 128, 128, 1, 1, 21, 0, &D3DRenderParams.d3dShadowTextures[i], 0);
        D3D_ExitIfFailed(result);
        D3DRenderParams.d3dShadowTextures[i]->lpVtbl->GetSurfaceLevel(D3DRenderParams.d3dShadowTextures[i], 0, &surf);
        D3DRenderParams.d3dDev->lpVtbl->ColorFill(D3DRenderParams.d3dDev, surf, NULL, 0xffffffff);
        surf->lpVtbl->Release(surf);
    }
}

void D3D_CreateAndCopySourceTexturesToThem()
{
    unsigned int bytes;
    int i;
    int levels;
    int result;
    IDirect3DTexture9* copy;
    D3DSURFACE_DESC desc;

    bytes = MEM_PTR_BYTES * (D3DRenderParams.d3dTextureNum + 1);
    D3DRenderParams.d3dTextures = (IDirect3DTexture9**)MEM_p_Alloc(bytes);
    memset(D3DRenderParams.d3dTextures, 0, bytes);
    for (i = 0; i < D3DRenderParams.d3dTextureNum; i++)
    {
        copy = 0;
        if (D3DRenderParams.d3dSourceTextures[i])
        {
            D3DRenderParams.d3dSourceTextures[i]->lpVtbl->GetLevelDesc(D3DRenderParams.d3dSourceTextures[i], 0, &desc);
            levels = D3DRenderParams.d3dSourceTextures[i]->lpVtbl->GetLevelCount(D3DRenderParams.d3dSourceTextures[i]);
            result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev,
                desc.Width,
                desc.Height,
                levels,
                0,
                desc.Format,
                D3DPOOL_DEFAULT,
                &copy,
                NULL);
            D3D_ExitIfFailed(result);
            D3DRenderParams.d3dSourceTextures[i]->lpVtbl->AddDirtyRect(D3DRenderParams.d3dSourceTextures[i], NULL);
            if (copy)
                D3DRenderParams.d3dDev->lpVtbl->UpdateTexture(D3DRenderParams.d3dDev, (IDirect3DBaseTexture9*)D3DRenderParams.d3dSourceTextures[i], (IDirect3DBaseTexture9*)copy);
        }
        D3DRenderParams.d3dTextures[i] = copy;
    }
}

/* A vertex that carries two texture coordinates -- every seam has them --
   cannot be one entry of one buffer, so the strips are spread over as many
   buffers as it takes, and each buffer is a draw of its own: up to six for
   one piece of scenery, 2975 draws a frame in the city's canal for 516
   pieces. Here the vertex is doubled instead: the copies go after the
   geometry's own vertices, everything fits one buffer and one draw, and the
   triangles come out in the order they had. */
typedef struct
{
    tGeoUVElem* uv;     /* by vertex, copies included */
    int*        next;   /* the next copy of the same vertex, or -1 */
    int         num;
} tSplit;

static tSplit d3d_split;

static int D3D_l_SplitVertex(const tGEOGRO* geogro, const tGeoTriangleStripElem* elem)
{
    const tGeoUVElem* const want = &geogro->UVs[elem->uvIdx];
    int v = elem->triangleIdx;

    if (!d3d_split.uv)
        return v;
    for (;;)
    {
        tGeoUVElem* const have = &d3d_split.uv[v];

        if (have->u == FLT_MAX && have->v == FLT_MAX)
            *have = *want;
        if (have->u == want->u && have->v == want->v)
            return v;
        if (d3d_split.next[v] < 0)
            break;
        v = d3d_split.next[v];
    }
    d3d_split.next[v] = d3d_split.num;
    d3d_split.uv[d3d_split.num] = *want;
    d3d_split.next[d3d_split.num] = -1;
    geogro->splitFrom[d3d_split.num - geogro->vertexNum] = elem->triangleIdx;
    return d3d_split.num++;
}

static void D3D_l_SplitDone(void)
{
    if (d3d_split.uv)
        MEM_Free(d3d_split.uv);
    if (d3d_split.next)
        MEM_Free(d3d_split.next);
    memset(&d3d_split, 0, sizeof(d3d_split));
}

/* Needs the strips already given their buffer: that is the drawing order. */
static void D3D_b_OneBufferForUVs(tGEOGRO* geogro)
{
    IDirect3DVertexBuffer9* one = NULL;
    void* locked;
    unsigned int chunk, strip, i;
    unsigned int most = geogro->vertexNum;

    if (geogro->uvBufferNum < 2 || geogro->mrm || geogro->indexBuffer)
        return;
    for (chunk = 0; chunk < geogro->triangleChunkCount; chunk++)
    {
        const tGeoWholeTriangleStripBlock* const block = geogro->triangleChunks[chunk].triangleStripBlock;

        for (strip = 0; block && strip < block->triangleStripNum; strip++)
            most += block->triangleStrips[strip].triangleStripElemNum;
    }
    COL_Finish();
    if (geogro->splitFrom)
        MEM_Free(geogro->splitFrom);
    geogro->splitNum = 0;
    geogro->splitAt = geogro->vertexNum;
    geogro->splitFrom = (uint16_t*)MEM_p_Alloc(sizeof(uint16_t) * (most - geogro->vertexNum + 1));
    d3d_split.uv = (tGeoUVElem*)MEM_p_Alloc(sizeof(tGeoUVElem) * most);
    d3d_split.next = (int*)MEM_p_Alloc(sizeof(int) * most);
    d3d_split.num = geogro->vertexNum;
    for (i = 0; i < geogro->vertexNum; i++)
    {
        d3d_split.uv[i].u = d3d_split.uv[i].v = FLT_MAX;
        d3d_split.next[i] = -1;
    }
    for (chunk = 0; chunk < geogro->triangleChunkCount; chunk++)
    {
        const tGeoWholeTriangleStripBlock* const block = geogro->triangleChunks[chunk].triangleStripBlock;

        for (strip = 0; block && strip < block->triangleStripNum; strip++)
            for (i = 0; i < (unsigned int)block->triangleStrips[strip].triangleStripElemNum; i++)
                D3D_l_SplitVertex(geogro, &block->triangleStrips[strip].triangleStripElems[i]);
    }
    if (d3d_split.num <= 0xFFFF
        && D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
               D3DRenderParams.d3dDev, sizeof(tGeoUVElem) * d3d_split.num, D3DUSAGE_WRITEONLY,
               D3DFVF_TEX1, D3DPOOL_DEFAULT, &one, NULL) >= 0 && one)
    {
        one->lpVtbl->Lock(one, 0, 0, &locked, 0);
        memcpy(locked, d3d_split.uv, sizeof(tGeoUVElem) * d3d_split.num);
        one->lpVtbl->Unlock(one);
        for (i = 0; i < (unsigned int)geogro->uvBufferNum; i++)
            D3D_GEO_UVVB(geogro)[i]->lpVtbl->Release(D3D_GEO_UVVB(geogro)[i]);
        geogro->uvBuffers[0] = one;
        geogro->uvBufferNum = 1;
        geogro->splitNum = d3d_split.num - geogro->vertexNum;
        return;
    }
    MEM_Free(geogro->splitFrom);
    geogro->splitFrom = NULL;
    D3D_l_SplitDone();
}

/* A vector for each vertex, the added ones after them. */
static void D3D_l_CopyVectors(Vec3* out, const Vec3* from, const tGEOGRO* geogro)
{
    uint32_t i;

    memcpy(out, from, sizeof(Vec3) * geogro->vertexNum);
    out += geogro->vertexNum;
    for (i = 0; i < geogro->splitNum; i++)
        out[i] = from[geogro->splitFrom[i]];
}

static void D3D_l_StaticVectors(void** buffer, const Vec3* from, unsigned int fvf, const tGEOGRO* geogro)
{
    IDirect3DVertexBuffer9* made = NULL;
    void* locked;

    D3D_ExitIfFailed(D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
        D3DRenderParams.d3dDev, sizeof(Vec3) * (geogro->vertexNum + geogro->splitNum),
        D3DUSAGE_WRITEONLY, fvf, D3DPOOL_DEFAULT, &made, NULL));
    *buffer = made;
    made->lpVtbl->Lock(made, 0, 0, &locked, 0);
    D3D_l_CopyVectors((Vec3*)locked, from, geogro);
    made->lpVtbl->Unlock(made);
}

/* Check build: the strips of a chunk hold the triangles of its list, each turned the same way, and no other. A shadow
   is drawn from them, and not from the list, only because of that. */
#ifdef OMBRES_VERIFIE
static int D3D_l_ByKey(const void* a, const void* b)
{
    const unsigned long long x = *(const unsigned long long*)a, y = *(const unsigned long long*)b;

    return x < y ? -1 : x > y;
}

/* 0 for a triangle with no area. */
static unsigned long long D3D_l_Key(unsigned long long a, unsigned long long b, unsigned long long c)
{
    if (a == b || b == c || a == c)
        return 0;
    if (a < b && a < c)
        return a << 32 | b << 16 | c;
    if (b < a && b < c)
        return b << 32 | c << 16 | a;
    return c << 32 | a << 16 | b;
}

static void D3D_l_CheckStrips(const tGEOGRO* geogro, const uint16_t* indices)
{
    static unsigned chunks, triangles, wrong;
    int chunk, i, n, pos;

    for (chunk = 0; chunk < (int)geogro->triangleChunkCount; chunk++)
    {
        const tGeoTriangleChunks* const tc = &geogro->triangleChunks[chunk];
        const tGeoWholeTriangleStripBlock* const block = tc->triangleStripBlock;
        unsigned long long *list, *strips;
        int listNum = 0, stripNum = 0, most = 0;

        if (!block)
            continue;
        for (n = 0; n < (int)block->streamsNum; n++)
            most += block->d3dStreamInfoElems[n].primitiveCount;
        list = malloc(8 * (tc->triangleNum + 1)); strips = malloc(8 * (most + 1));
        for (i = 0; i < (int)tc->triangleNum; i++)
        {
            const tGeoTriangleChunkElem* const t = &tc->triangleChunkElems[i];

            if ((list[listNum] = D3D_l_Key(t->v1, t->v2, t->v3)) != 0)
                listNum++;
        }
        for (n = 0; n < (int)block->streamsNum; n++)
            for (pos = 0; pos + 2 < (int)block->d3dStreamInfoElems[n].primitiveCount; pos++)
            {
                const uint16_t* const at = &indices[block->d3dStreamInfoElems[n].startIndex + pos];
                int v[3];

                for (i = 0; i < 3; i++)
                    v[i] = at[i] < geogro->vertexNum ? at[i] : geogro->splitFrom[at[i] - geogro->vertexNum];
                if ((strips[stripNum] = pos & 1 ? D3D_l_Key(v[1], v[0], v[2]) : D3D_l_Key(v[0], v[1], v[2])) != 0)
                    stripNum++;
            }
        qsort(list, listNum, 8, D3D_l_ByKey);
        qsort(strips, stripNum, 8, D3D_l_ByKey);
        if ((listNum != stripNum || memcmp(list, strips, 8 * listNum)) && wrong++ < 30)
            GDI_OutputDebugString("SILHOUETTES difference : %d triangles dans la liste, %d dans les bandes\n", listNum, stripNum);
        triangles += listNum;
        if (++chunks % 500 == 1)
            GDI_OutputDebugString("SILHOUETTES %u listes comparees (%u triangles), %u differences\n", chunks, triangles, wrong);
        free(list); free(strips);
    }
}
#endif

void D3D_CreateIndexAndVertexBuffForElemsIfSuitable(tGameObjectMain* gao, tGEOGRO* geogro)
{
#ifdef OMBRES_VERIFIE
    uint16_t* first;
#endif
    int stride;
    int result;
    int chunk;
    int strip;
    int elem;
    int i;
    int buf;
    int found;
    int fits;
    int newBuf;
    int bufNum = 0;     /* as the strips were spread, before they were put together */
    int total;
    int pos;
    int streamStart;
    int streams;
    unsigned int word;
    tGeoWholeTriangleStripBlock* block;
    tGeoTriangleStrip* strips;
    tGeoTriangleStripElem* elems;
    tGeoUVElem* uv;
    tGeoUVElem* src;
    tD3dStreamInfoElem* info;
    void* locked;
    unsigned short* out;
    tGeoUVElem* uvBufs[50];

    if (worldPtrIfMultiStream) // TODO FIXME, Ennek a függvénynek az elsõ hívásánál ez biztos hogy 0 lesz, szóal csak a másodiknál lesznek ezek a pufferek létrehozva.
    {
        GEO_UseNormals(geogro);
        if (!geogro->uvBuffers && geogro->uvNum)
        {
            geogro->uvBufferNum = 1;
            geogro->uvBuffers = (void**)MEM_p_Alloc(MEM_PTR_BYTES);
            stride = D3D_CalculateStride(D3DFVF_TEX1);
            result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
                D3DRenderParams.d3dDev,
                stride * geogro->vertexNum,
                D3DUSAGE_WRITEONLY,
                D3DFVF_TEX1,
                D3DPOOL_DEFAULT,
                &(D3D_GEO_UVVB(geogro)[0]),
                NULL);
            D3D_ExitIfFailed(result);

            D3D_GEO_UVVB(geogro)[0]->lpVtbl->Lock(D3D_GEO_UVVB(geogro)[0], 0, 0, (void**)&uvBufs[0], 0);

            if (geogro->vertexNum)
            {
                for (i = 0; i < (int)((sizeof(tGeoUVElem) * geogro->vertexNum - 1) >> 2) + 1; i++) {
                    ((float*)uvBufs[0])[i] = FLT_MAX;
     //               *((int*)(&(v88[0][i]))) = 0x7F7FFFFF; // ez FLOAT_MAX, TODO FIXME
                }
            }
            for (chunk = 0; chunk < (int)geogro->triangleChunkCount; chunk++)
            {
                block = geogro->triangleChunks[chunk].triangleStripBlock;
                if (!block)
                    continue;
                for (strip = 0; strip < (int)block->triangleStripNum; strip++)
                {
                    strips = &block->triangleStrips[strip];
                    found = -1;
                    for (buf = 0; buf < geogro->uvBufferNum; buf++)
                    {
                        uv = uvBufs[buf];
                        if (strips->triangleStripElemNum == 0)
                        {
                            found = buf;
                            break;
                        }
                        fits = 1;
                        for (elem = 0; elem < strips->triangleStripElemNum; elem++)
                        {
                            i = strips->triangleStripElems[elem].triangleIdx;
                            src = &geogro->UVs[strips->triangleStripElems[elem].uvIdx];
                            if (uv[i].u != FLT_MAX && uv[i].u != src->u)
                            {
                                fits = 0;
                                break;
                            }
                            if (uv[i].v != FLT_MAX && uv[i].v != src->v)
                            {
                                fits = 0;
                                break;
                            }
                        }
                        if (fits)
                        {
                            found = buf;
                            break;
                        }
                    }
                    if (found >= 0)
                    {
                        uv = uvBufs[found];
                        for (elem = 0; elem < strips->triangleStripElemNum; elem++)
                        {
                            elems = strips->triangleStripElems;
                            i = elems[elem].triangleIdx;
                            src = &geogro->UVs[elems[elem].uvIdx];
                            uv[i].u = src->u;
                            uv[i].v = src->v;
                        }
                        strips->vbIdx = found;
                        continue;
                    }
                    newBuf = geogro->uvBufferNum;
                    geogro->uvBufferNum = newBuf + 1;
                    geogro->uvBuffers = (void**)MEM_p_Realloc(
        geogro->uvBuffers, MEM_PTR_BYTES * (newBuf + 1));
                    stride = D3D_CalculateStride(D3DFVF_TEX1);
                    result = D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(
                        D3DRenderParams.d3dDev,
                        stride * geogro->vertexNum,
                        D3DUSAGE_WRITEONLY,
                        D3DFVF_TEX1,
                        D3DPOOL_DEFAULT,
                        &D3D_GEO_UVVB(geogro)[newBuf],
                        NULL);
                    D3D_ExitIfFailed(result);
                    D3D_GEO_UVVB(geogro)[newBuf]->lpVtbl->Lock(D3D_GEO_UVVB(geogro)[newBuf], 0, 0, (void**)&uvBufs[newBuf], 0);
                    uv = uvBufs[newBuf];
                    if (geogro->vertexNum)
                    {
                        for (i = 0; i < (int)((sizeof(tGeoUVElem) * geogro->vertexNum - 1) >> 2) + 1; i++) {
                            ((float*)uv)[i] = FLT_MAX;
                                            //*((int*)(&(v40[i]))) = 0x7F7FFFFF; // ez FLOAT_MAX, TODO FIXME
                        }
                    }
                    for (elem = 0; elem < strips->triangleStripElemNum; elem++)
                    {
                        elems = strips->triangleStripElems;
                        i = elems[elem].triangleIdx;
                        src = &geogro->UVs[elems[elem].uvIdx];
                        uv[i].u = src->u;
                        uv[i].v = src->v;
                    }
                    strips->vbIdx = newBuf;
                }
            }
            for (i = 0; i < geogro->uvBufferNum; ++i)
                D3D_GEO_UVVB(geogro)[i]->lpVtbl->Unlock(D3D_GEO_UVVB(geogro)[i]);
            bufNum = geogro->uvBufferNum;
            D3D_b_OneBufferForUVs(geogro);
        }
        if ((gao->flags & 2) == 0 || !((tGameObjectActorObject*)(gao->basic->actorObjectOrVisualObject))->skeletonGroup)
        {
            if (!geogro->vertexBuffer)
                D3D_l_StaticVectors(&geogro->vertexBuffer, geogro->vertices, D3DFVF_XYZ, geogro);
            if (!geogro->vertexBuffer2)
                D3D_l_StaticVectors(&geogro->vertexBuffer2, geogro->normals, D3DFVF_NORMAL, geogro);
        }
        if (geogro->indexBuffer || (int)geogro->triangleChunkCount <= 0)
        {
            D3D_l_SplitDone();
            return;
        }
        if (!bufNum)
            bufNum = geogro->uvBufferNum;
        total = 0;
        for (chunk = 0; chunk < (int)geogro->triangleChunkCount; chunk++)
        {
            block = geogro->triangleChunks[chunk].triangleStripBlock;
            if (!block)
                continue;
            streams = 0;
            streamStart = total;
            for (buf = 0; buf < bufNum; buf++)
            {
                if (geogro->uvBufferNum > 1)
                    streamStart = total;
                for (strip = 0; strip < (int)block->triangleStripNum; strip++)
                {
                    strips = &block->triangleStrips[strip];
                    if (strips->vbIdx != buf)
                        continue;
                    if (streamStart != total)
                    {
                        total += 2;
                        if ((((uint8_t)total - (uint8_t)streamStart) & 1) != 0) // ez nembiztos hogy jó így TODO IFXME
                            ++total;
                    }
                    total += strips->triangleStripElemNum;
                }
                if (geogro->uvBufferNum > 1 && total != streamStart)
                    ++streams;
            }
            if (geogro->uvBufferNum <= 1 && total != streamStart)
                ++streams;
            block->streamsNum = streams;
        }
        if (!total)
        {
            D3D_l_SplitDone();
            return;
        }
        pos = 0;
        result = D3DRenderParams.d3dDev->lpVtbl->CreateIndexBuffer(
            D3DRenderParams.d3dDev,
            2 * total,
            D3DUSAGE_WRITEONLY,
            D3DFMT_INDEX16,
            D3DPOOL_DEFAULT,
            (IDirect3DIndexBuffer9**)&geogro->indexBuffer,
            NULL);
        D3D_ExitIfFailed(result);
        D3D_GEO_IB(geogro)->lpVtbl->Lock(D3D_GEO_IB(geogro), 0, 0, (void**)&out, 0);
#ifdef OMBRES_VERIFIE
        first = out;
#endif
        // ide uj v75 kéne
        for (chunk = 0; chunk < (int)geogro->triangleChunkCount; chunk++)
        {
            block = geogro->triangleChunks[chunk].triangleStripBlock;
            if (!block)
                continue;
            word = sizeof(tD3dStreamInfoElem) * block->streamsNum;
            streams = 0;
            block->d3dStreamInfoElems = (tD3dStreamInfoElem*)MEM_p_Alloc(word);
            for (buf = 0; buf < bufNum; buf++)
            {
                if ((unsigned int)streams >= block->streamsNum)
                    break;
                if (buf == 0 || geogro->uvBufferNum > 1)
                    block->d3dStreamInfoElems[streams].startIndex = pos;
                for (strip = 0; strip < (int)block->triangleStripNum; strip++)
                {
                    //v68 = v63[v77].triangleStrips;
                    strips = &block->triangleStrips[strip];
                    if (strips->vbIdx != buf)
                        continue;
                    info = &block->d3dStreamInfoElems[streams];
                    if (info->startIndex == pos)
                    {
                        info->vbIdx = geogro->uvBufferNum > 1 ? buf : 0;
                    }
                    else
                    {
                        *out = *(out - 1);
                        *++out = D3D_l_SplitVertex(geogro, strips->triangleStripElems);
                        pos += 2;
                        ++out;
                        if ((((uint8_t)pos - (uint8_t)block->d3dStreamInfoElems[streams].startIndex) & 1) != 0)
                        {
                            *out++ = D3D_l_SplitVertex(geogro, strips->triangleStripElems);
                            ++pos;
                        }
                    }
                    for (elem = 0; elem < strips->triangleStripElemNum; elem++)
                        *out++ = D3D_l_SplitVertex(geogro, &strips->triangleStripElems[elem]);
                    pos += strips->triangleStripElemNum;
                }
                info = &block->d3dStreamInfoElems[streams];
                if (pos != info->startIndex)
                {
                    info->primitiveCount = pos - info->startIndex;
                    if (geogro->uvBufferNum > 1)
                        streams++;
                }
            }
        }
#ifdef OMBRES_VERIFIE
        D3D_l_CheckStrips(geogro, first);
#endif
        D3D_GEO_IB(geogro)->lpVtbl->Unlock(D3D_GEO_IB(geogro));
        D3D_l_SplitDone();
    }
}

void D3D_CreateIndexAndVertexBuffForGameObject(tGameObjectMain* gao)
{
    tGameObjectVisualObject* visual;
    tGEOGRO* geogro;
    tGEOSTATICLOD* lod;
    int i;

    if ((gao->flags & 0x4000) != 0)
    {
        visual = (tGameObjectVisualObject*)gao->basic->actorObjectOrVisualObject;
        geogro = (tGEOGRO*)visual->GROGEOOrSomethingElse;
        lod = (tGEOSTATICLOD*)visual->GROGEOOrSomethingElse;
        if (visual->GROGEOOrSomethingElse)
        {
            if (geogro->intf->id == 1)
            {
                if (geogro->triangleChunkCount && geogro->triangleChunks && geogro->vertexNum)
                    D3D_CreateIndexAndVertexBuffForElemsIfSuitable(gao, geogro);
            }
            else if (lod->intf->id == 8)
            {
                for (i = 0; i < lod->lodNum; i++)
                {
                    if (lod->geo[i]->triangleChunkCount && lod->geo[i]->triangleChunks
                        && lod->geo[i]->vertexNum)
                        D3D_CreateIndexAndVertexBuffForElemsIfSuitable(gao, lod->geo[i]);
                }
            }
        }
    }
}

void D3D_CreateGameObjectsD3DStuffForMultiStream(struct sWorld* world)
{
    tableElemStructPF* elem;
    tableElemStructPF* last;
    tGameObjectMain* gao;
    tGroup* skeleton;
    tableDescStruct* table;
    tableElemStructPF* bone;
    tableElemStructPF* lastBone;

    /* Without a device this renderer was not the one chosen. The
       engine calls in here directly rather than through the
       interface, so this runs whichever renderer is in force, and
       the only right answer is to do nothing. */
    if (!D3DRenderParams.d3dDev)
        return;

    if (ENG_IsSingleStream)
        return;
    if (world && world->objectTablePF.actElemNum)
    {
        last = ((tableElemStructPF*)(world->objectTablePF.nextElemPtr)) - 1;
        for (elem = world->objectTablePF.firstElemPtr; elem <= last; ++elem)
        {
            gao = (tGameObjectMain*)elem->objectPtr;
            if (!gao || ((uint8_t)(size_t)gao & 3) == 1)
                continue;
            D3D_CreateIndexAndVertexBuffForGameObject(gao);
            if ((gao->flags & 2) == 0)
                continue;
            skeleton = ((tGameObjectActorObject*)(gao->basic->actorObjectOrVisualObject))->skeletonGroup;
            if (!skeleton)
                continue;
            table = skeleton->tablePF;
            lastBone = ((tableElemStructPF*)(table->nextElemPtr)) - 1;
            for (bone = table->firstElemPtr; bone <= lastBone; ++bone)
            {
                if (bone->objectPtr && ((int)(size_t)bone->objectPtr & 3) != 1)
                    D3D_CreateIndexAndVertexBuffForGameObject((tGameObjectMain*)bone->objectPtr);
            }
        }
    }
    if (!worldPtrIfMultiStream)
        worldPtrIfMultiStream = world;
}

void D3D_CreateSunTextures(tGfxSunD3DSpecificData* sun)
{
    int result;

    if (!sun->d3dTexture)
    {
        result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev,
            16,
            1,
            1,
            D3DUSAGE_RENDERTARGET,
            D3DFMT_A8R8G8B8,
            D3DPOOL_DEFAULT,
            &sun->d3dTexture,
            NULL);
        D3D_ExitIfFailed(result);
        sun->d3dTexture->lpVtbl->GetSurfaceLevel(sun->d3dTexture, 0, &sun->d3dRenderTarget);
    }
}

void D3D_CreateSunTexturesForSunSurfaces()
{
    int i;

    for (i = 0; i < 16; i++)
    {
        if (gD3dSunSurfaces[i])
            D3D_CreateSunTextures(gD3dSunSurfaces[i]);
    }
}

void D3D_WaterBuffersInit()
{
    short* indices;

    if (wtr_NumA && wtr_NumB && !waterStreamData)
    {
        wtr_primitiveCount = WMS_i_PrimitiveCount((unsigned int)wtr_NumA,
                                                  wtr_NumB);
        D3DRenderParams.d3dDev->lpVtbl->CreateVertexBuffer(D3DRenderParams.d3dDev,
            32 * wtr_NumA * wtr_NumB + 16,
            D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
            D3DFVF_SPECULAR | D3DFVF_DIFFUSE | D3DFVF_NORMAL | D3DFVF_XYZ,
            D3DPOOL_DEFAULT,
            &waterStreamData,
            NULL);
        D3DRenderParams.d3dDev->lpVtbl->CreateIndexBuffer(D3DRenderParams.d3dDev,
            2 * wtr_primitiveCount + 4,
            D3DUSAGE_WRITEONLY,
            D3DFMT_INDEX16,
            D3DPOOL_DEFAULT,
            &waterIndexData,
            NULL);
        waterIndexData->lpVtbl->Lock(waterIndexData, 0, 0, (void **)&indices, 0);
        /* The strip itself has no device in it, so it is built by the
           shared mesh code that the other renderer also draws from. */
        WMS_i_StripIndices((unsigned int)wtr_NumA, wtr_NumB,
                           (unsigned short*)indices,
                           WMS_i_IndexCount((unsigned int)wtr_NumA, wtr_NumB));
        waterIndexData->lpVtbl->Unlock(waterIndexData);
    }
}

void D3D_ReinitD3DAppBackCache()
{
    D3D_InitEverything(gpst_DX_stDD);
    D3D_CreateAndCopySourceTexturesToThem();
    D3D_CreateGameObjectsD3DStuffForMultiStream(WOR_gpst_CurrentWorld);
    D3D_CreateSunTexturesForSunSurfaces();
    D3D_WaterBuffersInit();
}

void D3D_Flip()
{
#ifdef ETATS_VERIFIE
    static int frames;

    if (++frames % 600 == 0)
        GDI_OutputDebugString("REGLAGES %u remises differees, %u evitees, %u differences, %u changes entre-temps\n", statesNum[0], statesNum[1], statesNum[2], statesNum[3]);
#endif
    D3D_ResetNow();
    int result;
    int status;
    int resetResult;
#ifndef __vita__
    struct tagMSG Msg;
#endif

    Rasters_Update();
    OVL_Draw();           // the overlay goes last, on top of everything
    if (D3DRenderParams.d3dNeedToCallEndScene)
    {
        D3DRenderParams.d3dDev->lpVtbl->EndScene(D3DRenderParams.d3dDev);
        D3DRenderParams.d3dNeedToCallEndScene = 0;
    }
#if defined(__vita__) || defined(IRIS_BANC)
    { void VIT_BeforePresent(void); VIT_BeforePresent(); }
#endif
    result = D3DRenderParams.d3dDev->lpVtbl->Present(D3DRenderParams.d3dDev, NULL, NULL, NULL, NULL); 

    /* The frame limiter, which matters here for the same reason it
       matters in the other renderer: presenting on the vertical blank
       is what used to hold a frame to the rate the game was written
       for, and a window -- borderless fullscreen included -- presents
       on the desktop's blank, which may be far faster. The engine's
       clock floors a frame at 10 ms, so that runs the game fast
       rather than drawing it smoothly. In an exclusive mode the rate
       is the one the player chose and this never fires.

       After the present and before the lost-device handling, so a
       frame that is being recovered rather than drawn is not paced. */
    PLT_FramePaceWait();
#if defined(__vita__) || defined(IRIS_BANC)
    { void VIT_AfterPresent(void); VIT_AfterPresent(); }
#endif

    status = result;
    if (!ENG_gb_ExitApplication && !ENG_gb_ForceEndEngine)
    {
        if (result == D3DERR_DEVICELOST) //0x88760868
        {
            do
            {
                D3DRenderParams.dword_B317A0 = 1;
                while (status != D3DERR_DEVICENOTRESET) //0x88760869
                {
#ifndef __vita__
                    if (PeekMessageA(&Msg, 0, 0, 0, 1u))
                    {
                        TranslateMessage(&Msg);
                        DispatchMessageA(&Msg);
                        if (ENG_gb_ExitApplication || ENG_gb_ForceEndEngine)
                            return;
                    }
                    else
#endif
                    {
                        status = D3DRenderParams.d3dDev->lpVtbl->TestCooperativeLevel(D3DRenderParams.d3dDev);
                    }
                }
                D3D_ReleaseEveryCache();
                resetResult = D3DRenderParams.d3dDev->lpVtbl->Reset(D3DRenderParams.d3dDev, &D3DRenderParams.presentParams); 
                status = resetResult;
            } while (resetResult == D3DERR_DEVICELOST);
            if (resetResult >= 0)
                D3D_ReinitD3DAppBackCache();
            else
                ENG_gb_ExitApplication = 1;
        }
        D3D_CycleThroughVBOs();
        D3DRenderParams.currTargetGao = 0;
        D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 = 0;
        D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle = 0;
    }
}

void D3D_Clear(int flags, int color) 
{
    D3D_ResetNow();
    if (flags == 2)
        D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    else
        D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL,
            (flags & D3DCLEAR_ZBUFFER) | D3DCLEAR_TARGET,
            color & 0xFF00FF00 | ((uint8_t)color << 16) | ((color >> 16) & 0xff), 1.0f, 0);
}

void D3D_SunSurfacesClear()
{
    memset(gD3dSunSurfaces, 0, sizeof(gD3dSunSurfaces));
}

/* What the driver says it is: the same line the other renderer logs
   when its context comes up, which is the first question about a
   renderer that draws nothing.
 *
   Once per device, not once per run -- this sits where the card's
   presets are chosen, which is itself part of making a device, and a
   device made a second time has a driver worth naming again. The
   identifier is the caller's, already fetched: asking for it again
   would be a second call for something it is holding. */
static void D3D_l_SayWhatThisIs(const D3DADAPTER_IDENTIFIER9* adapter)
{
    if (!adapter)
        return;
    GDI_OutputDebugString("D3D: %s, %s %d.%d.%d.%d\n",
                          adapter->Description, adapter->Driver,
                          HIWORD(adapter->DriverVersion.HighPart),
                          LOWORD(adapter->DriverVersion.HighPart),
                          HIWORD(adapter->DriverVersion.LowPart),
                          LOWORD(adapter->DriverVersion.LowPart));
}

void D3D_ApplyRenderingPreesetsForVariousGraphicsCards()
{
    D3DADAPTER_IDENTIFIER9 adapter;
    DWORD device;

    D3DRenderParams.d3d_if->lpVtbl->GetAdapterIdentifier(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, 0, &adapter);
    D3D_l_SayWhatThisIs(&adapter);
    device = adapter.DeviceId;
    if (adapter.VendorId == 0x1002)
    {
        ENG_IsDLBFEnabled = 1;
        if (device >= 0x4144 && device <= 0x4146
            || device == 16740
            || device >= 0x4E44 && device <= 0x4E45
            || device >= 0x4E64 && device <= 0x4E65)
        {
            D3DRenderParams.argbIsSupportedForTextures = -1;
        }
        else if (device == 0x4C57
                 || device >= 0x4C59 && device <= 0x4C5A
                 || device >= 0x5144 && device <= 0x5147
                 || device == 0x5157
                 || device >= 0x5159 && device <= 0x515A)
        {
            ENG_IsSingleStream = 1;
        }
        return;
    }
    if (adapter.VendorId != 4318)
        return;
    switch (device)
    {
    case 0x110u:
    case 0x111u:
    case 0x112u:
    case 0x113u:
    case 0x174u:
    case 0x175u:
    case 0x176u:
    case 0x179u:
        ENG_IsDLBFEnabled = 1;
        ENG_IsSingleStream = 1;
        break;
    case 0x170u:
    case 0x171u:
    case 0x172u:
    case 0x173u:
    case 0x177u:
        ENG_IsSingleStream = 1;
        break;
    default:
        break;
    }
}

int D3D_l_Init(HWND hWnd, struct sGdi_DisplayData* dd)
{
    int ret;
    int i;
    int tries;
    HMODULE libHandle;
    void (*DisableD3DSpy)(void);
    int adapterMode;
    int howToShow;
    D3DDISPLAYMODE dispMode;

    if (D3D_l_Close())
        return E_FAIL;
    
    D3DRenderParams.d3d_AdapterFormat = D3DFMT_X8R8G8B8;
    D3DRenderParams.presentParams.BackBufferFormat = D3DFMT_A8R8G8B8;

    /* The four the renderer cannot start without, out of [display]
       in settings.ini in the player's own folder beside the saves.
       They were four registry values under
       Software\IRISEng\Basic video, then the same section of
       engine.ini beside the executable; they are the player's choice
       rather than part of the install, and a file that gets written
       does not belong in an install folder. The message below has
       always been what the player sees when they are not set, which
       is now a missing or incomplete settings.ini. */
#if defined(__vita__) || defined(IRIS_BANC)
    /* There is one display and no settings application. */
    if (!SET_b_DisplayAdapter(&D3DRenderParams.d3d_Adapter))
        D3DRenderParams.d3d_Adapter = 0;
    if (!SET_b_DisplayZBuffer(&D3DRenderParams.ZBufferDepth))
        D3DRenderParams.ZBufferDepth = D3DFMT_D24S8;
    if (!SET_b_DisplayMode(&adapterMode))
        adapterMode = 0;
    if (!SET_b_DisplayMipMapping(&D3DRenderParams.Mipmapping))
        D3DRenderParams.Mipmapping = 1;
    if (0)
#else
    if (!SET_b_DisplayAdapter(&D3DRenderParams.d3d_Adapter)
        || !SET_b_DisplayZBuffer(&D3DRenderParams.ZBufferDepth)
        || !SET_b_DisplayMode(&adapterMode)
        || !SET_b_DisplayMipMapping(&D3DRenderParams.Mipmapping))
#endif
    {
        PLT_Message("IRISEngine", "Application settings is not correctly set or invalid, please re-run settings application.", 1);
        exit(1);
    }

    /* Windowed, borderless or an exclusive mode of its own. That is
       one decision for both renderers, so it is made in one place:
       the debugger rule this used to ask here is inside it -- an
       exclusive mode under a debugger wedges the machine -- and so is
       the engine's windowed flag.

       Borderless presents in a window, exactly as the windowed case
       does. What makes it borderless is the window, which the
       platform takes over the whole screen before the client
       rectangle is read below -- so the rectangle is the screen's,
       the back buffer is the screen's size, and nothing after this
       point has to know which of the two it got. */
    howToShow = PLT_i_HowToShow();
    if (howToShow == PLT_SHOW_BORDERLESS && !PLT_b_Borderless())
    {
        DBG_OutputDebugString("D3D: borderless was refused; staying in the window\n");
        howToShow = PLT_SHOW_WINDOWED;
    }

    if (howToShow != PLT_SHOW_FULLSCREEN)
    {
        D3DRenderParams.d3d_if->lpVtbl->GetAdapterDisplayMode(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, &dispMode);
        D3DRenderParams.d3d_AdapterFormat = dispMode.Format;
        D3DRenderParams.presentParams.Windowed = 1;
#ifdef __vita__
        /* The size the settings ask for, 960x544 when they say
           nothing; the layer below fits it to the screen. */
        {
            int width, height;

            PLT_WindowSettings(&width, &height, NULL);
            D3DRenderParams.Rect.right = width;
            D3DRenderParams.Rect.bottom = height;
        }
#else
        GetClientRect(hWnd, &D3DRenderParams.Rect);
#endif
    }
    else
    {
        D3DRenderParams.d3d_if->lpVtbl->EnumAdapterModes(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DRenderParams.d3d_AdapterFormat, adapterMode, &dispMode);
        D3DRenderParams.presentParams.Windowed = 0;
        D3DRenderParams.presentParams.FullScreen_RefreshRateInHz = dispMode.RefreshRate;
        D3DRenderParams.Rect.right = dispMode.Width;
        D3DRenderParams.Rect.bottom = dispMode.Height;
    }
    /* The rate frames will really arrive at, which both branches
       above have just read into dispMode: the chosen mode's in an
       exclusive one, and the desktop's in a window. */
    PLT_FramePaceSet((float)dispMode.RefreshRate);

    D3DRenderParams.hwnd2_dword_B3162C = hWnd;
    D3DRenderParams.dword_B317A0 = 0;
    D3DRenderParams.argbIsSupportedForTextures = 0;
    D3DRenderParams.setsDefaultZEnableAtBeginScene = 0;
    D3D_ApplyRenderingPreesetsForVariousGraphicsCards();
    if (ENG_IsDLBFEnabled)
    {
        D3DRenderParams.presentParams.SwapEffect = D3DSWAPEFFECT_COPY;
        D3DRenderParams.presentParams.BackBufferCount = 1;
    }
    else
    {
        D3DRenderParams.presentParams.SwapEffect = D3DSWAPEFFECT_DISCARD;
        D3DRenderParams.presentParams.BackBufferCount = 2;
    }
    D3DRenderParams.presentParams.BackBufferWidth = D3DRenderParams.Rect.right;
    D3DRenderParams.presentParams.hDeviceWindow = hWnd;
    D3DRenderParams.presentParams.BackBufferHeight = D3DRenderParams.Rect.bottom;
    D3DRenderParams.presentParams.EnableAutoDepthStencil = 1;
    D3DRenderParams.presentParams.AutoDepthStencilFormat = D3DRenderParams.ZBufferDepth;
    D3DRenderParams.presentParams.PresentationInterval = 1;
    ret = E_FAIL;
    for (i = 0; i < 2; ++i)
    {
        if (ret >= 0)
            break; 
        ret = D3DRenderParams.d3d_if->lpVtbl->CreateDevice(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DDEVTYPE_HAL, hWnd,
            D3DCREATE_FPU_PRESERVE | D3DCREATE_PUREDEVICE | D3DCREATE_HARDWARE_VERTEXPROCESSING, 
            &D3DRenderParams.presentParams, &D3DRenderParams.d3dDev);
    }
    tries = 0;
    while (ret < 0)
    {
        ret = D3DRenderParams.d3d_if->lpVtbl->CreateDevice(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DDEVTYPE_HAL, hWnd,
            D3DCREATE_FPU_PRESERVE | D3DCREATE_SOFTWARE_VERTEXPROCESSING,
            &D3DRenderParams.presentParams, &D3DRenderParams.d3dDev);
        if (++tries >= 2)
        {
            if (ret < 0)
            {
                PLT_Message("IRISEngine", "IDirect3D9_CreateDevice failed, please re-run settings application.", 1);
                exit(1);
            }
            break;
        }
    }
    if (!tweakFlagsDisabled && D3DRenderParams.d3dDev->lpVtbl->SetDialogBoxMode(D3DRenderParams.d3dDev, TRUE) < 0)
        OutputDebugStringA("SetDialogBoxMode failed\n");
    D3DRenderParams.d3d_if->lpVtbl->GetDeviceCaps(D3DRenderParams.d3d_if, D3DRenderParams.d3d_Adapter, D3DDEVTYPE_HAL, &(D3DRenderParams.d3dcaps));
    D3DRenderParams.setsDefaultZEnableAtBeginScene = 1;
    if (D3DRenderParams.presentParams.BackBufferCount > 1)
    {
        D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
        D3DRenderParams.d3dDev->lpVtbl->Present(D3DRenderParams.d3dDev, 0, 0, 0, 0);
    }
    D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_TARGET, 0, 1.0f, 0);
    D3DRenderParams.d3dDev->lpVtbl->Present(D3DRenderParams.d3dDev, 0, 0, 0, 0);
    D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
    D3D_InitEverything(dd);
    D3D_SunSurfacesClear();
#ifndef __vita__
    libHandle = LoadLibraryA("d3d9.dll");
    if (libHandle)
    {
        DisableD3DSpy = (void (*)(void))GetProcAddress(libHandle, "DisableD3DSpy");
        if (DisableD3DSpy)
            DisableD3DSpy();
    }
#endif
    return 0;
}

void D3D_SetRenderTargetAndDepthStencilSurface()
{
    IDirect3DSurface9* surface;

    /* Without a device this renderer was not the one chosen. The
       engine calls in here directly rather than through the
       interface, so this runs whichever renderer is in force, and
       the only right answer is to do nothing. */
    if (!D3DRenderParams.d3dDev)
        return;

    D3DRenderParams.blurTex->lpVtbl->GetSurfaceLevel(D3DRenderParams.blurTex, 0, &surface);
    D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, surface);
    D3DRenderParams.d3dDev->lpVtbl->SetDepthStencilSurface(D3DRenderParams.d3dDev, D3DRenderParams.newZStencil);
    surface->lpVtbl->Release(surface);
}

void D3D_BeginSceneCall(void)
{
    D3D_ResetNow();
    /* Reached through the interface, so this renderer is the one
       running -- but the frame can come round before the device
       exists, or while a lost one is waiting to be reset, and there
       is no scene to open without it. */
    if (!D3DRenderParams.d3dDev)
        return;

    D3D_SetRenderTargetAndDepthStencilSurface();
    if (!D3DRenderParams.d3dNeedToCallEndScene)
    {
        D3DRenderParams.d3dDev->lpVtbl->BeginScene(D3DRenderParams.d3dDev);
        D3DRenderParams.d3dNeedToCallEndScene = 1;
    }
    D3DRenderParams.d3d_defaultZEnable = D3DRenderParams.setsDefaultZEnableAtBeginScene;
}

void D3D_Request_SetFogParams(tFogParams* fog)
{
    D3D_ResetNow();
    tFog_Source fogSrc;
    tFog_State  fogState;

    fogSrc.b_enabled = (fog->flags & 1) != 0;
    fogSrc.engineCurve = fog->fogVertexMode;
    fogSrc.start = fog->fogStart;
    fogSrc.end = fog->fogEnd;
    fogSrc.density = fog->density;
    fogSrc.engineColor = (unsigned int)fog->fogColor;

    if ((fog->flags & 1) != 0)
    {
        if ((D3DRenderParams.d3dcaps.RasterCaps & 0x100) != 0)
        {
            D3D_RenderStateSet(&renderStateConfig.d3dFogTableMode, D3DRS_FOGTABLEMODE, engineFogTableModeToD3D[fog->fogVertexMode]);
        }
        else if ((D3DRenderParams.d3dcaps.RasterCaps & 0x80) != 0)
        {
            D3D_RenderStateSet(&renderStateConfig.d3dFogVertexMode, D3DRS_FOGVERTEXMODE, engineFogTableModeToD3D[fog->fogVertexMode]);
        }
        else
        {
            D3DRenderParams.d3dFogModeProbably = 0;
            D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, FALSE);
            return;
        }
        /* The curve and the colour come from fog.c, so the engine's
           numbering and its byte order are read in one place rather
           than once per renderer. Which device constant the curve
           becomes is still this renderer's own table. */
        FOG_Decode(&fogSrc, &fogState);
        D3DRenderParams.d3dFogColor = fogState.color;
        D3DRenderParams.d3dFogColor2Case5and6 = fogState.color2;
        D3D_RenderStateSetF(&renderStateConfig.d3dFogDensity, D3DRS_FOGDENSITY, fog->density);
        D3DRenderParams.d3dFogModeProbably = 1;
        D3D_RenderStateSet(&renderStateConfig.d3dFogColor, D3DRS_FOGCOLOR, D3DRenderParams.d3dFogColor);
        D3D_RenderStateSetF(&renderStateConfig.d3dFogStart, D3DRS_FOGSTART, fog->fogStart);
        D3D_RenderStateSetF(&renderStateConfig.d3dFogEnd, D3DRS_FOGEND, fog->fogEnd);
        D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, TRUE);
        return;
    }
    D3DRenderParams.d3dFogModeProbably = 0;
    D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, FALSE);
}

int D3D_FillWaterStreamData(struct sWaterParamsGlobalStruct* water)
{
    int align;
    tWms_Source src;
    tVertex_type_water* out;

    waterStreamData->lpVtbl->Lock(waterStreamData, 0, 0, (void**)&out, 0x2000);
    // align 16
    align = (uint8_t)(size_t)out & 0xF;
    waterOffsetInBytes = 16 - align;
    // preserved: align is masked to 0..15, so this test can never fail
    if (align != 16)
        out = (tVertex_type_water*)((uint8_t*)out + 16 - align);

#ifdef __vita__
    /* made ahead, blur included: water.c, WTR_l_AheadBody */
    if (WTR_p_Filled())
    {
        memcpy(out, WTR_p_Filled(), sizeof(tVertex_type_water) * water->horizontalVertexNum * water->verticallVertexNum);
        return waterStreamData->lpVtbl->Unlock(waterStreamData);
    }
#endif

    /* The blur runs over the wave array before anything reads it, so
       it stays ahead of the fill rather than inside the shared code,
       which takes the array as it finds it. */
    if (tweak_water_blur_normal)
#ifdef __vita__
        CAL_BlurNormal(water->vecsForUVs, water->horizontalVertexNum, water->verticallVertexNum);
#else
        WTR_WaterBlurNormal(water->vecsForUVs, water->horizontalVertexNum, water->verticallVertexNum);
#endif

    src.positions = water->vertices;
    src.waves = water->vecsForUVs;
    src.colors = water->colors;
    src.columns = water->horizontalVertexNum;
    src.rows = water->verticallVertexNum;
    src.camera = gpst_DX_stDD->ct.cam.objectMtx.Pos;
#ifdef __vita__
    if (src.columns >= 4 && src.rows > 0)
        CAL_WaterVertices(&src, (tWms_Vertex*)out);
    else
#endif
    WMS_i_Vertices(&src, (tWms_Vertex*)out,
                   (int)water->horizontalVertexNum * water->verticallVertexNum);

    return waterStreamData->lpVtbl->Unlock(waterStreamData);
}

void D3D_SetTransformAndSaveMatrix(IDirect3DTexture9* texture, int mtxnum)
{
    IDirect3DSurface9* surface;
    D3DSURFACE_DESC desc;
    D3DMATRIX result;

    texture->lpVtbl->GetSurfaceLevel(texture, 0, &surface);
    surface->lpVtbl->GetDesc(surface, &desc);
    surface->lpVtbl->Release(surface);
    /* The remap has no device in it either, so the other renderer
       projects its reflection through the same arithmetic. */
    WMS_ProjectionToTexture((Mtx4x4WithoutAdditionalData*)&result,
                            (const Mtx4x4WithoutAdditionalData*)&d3dProjectionMtx,
                            (int)desc.Width, (int)desc.Height);
    memcpy(&d3dTransformationMatrix[mtxnum], &result, sizeof(Mtx4x4WithoutAdditionalData));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, mtxnum + D3DTS_TEXTURE0, &result);
}

IDirect3DTexture9* D3D_GetWaterTexture()
{
    water_ClippingHasBeenSet = 0;
    if (gMaxSimultaneousTextures >= 4 && tweak_water_smooth)
        D3D_DoBlurWaterTexture();
    return waterTexture;
}


void D3D_DrawWater_DrawVertexTable(struct sWaterParamsGlobalStruct* water)
{
    D3D_ResetNow();
    IDirect3DTexture9* texture;
    Mtx4x4 camMtx;
    Mtx4x4 invCamMtx;
    Mtx4x4 viewMtx;
    Mtx4x4 worldMtx;

    /* Without a device this renderer was not the one chosen. The
       engine calls in here directly rather than through the
       interface, so this runs whichever renderer is in force, and
       the only right answer is to do nothing. */
    if (!D3DRenderParams.d3dDev)
        return;

    wtr_NumB = water->verticallVertexNum;
    wtr_NumA = water->horizontalVertexNum;
    D3D_WaterBuffersInit();
    D3D_FillWaterStreamData(water);
    if (&camMtx != &gpst_DX_stDD->ct.cam.objectMtx)
        memcpy(&camMtx, &gpst_DX_stDD->ct.cam.objectMtx, sizeof(camMtx));
    MATH_InvertMatrix(&invCamMtx, &camMtx);
    invCamMtx._m34 = 0.0;
    invCamMtx._m24 = 0.0;
    invCamMtx._m14 = 0.0;
    invCamMtx.w = 1.0;
    MATH_MakeOGLMatrix(&viewMtx, &invCamMtx);
    camMtx.v1.x = 1.0;
    camMtx.v2.y = 1.0;
    camMtx.v3.z = 1.0;
    camMtx.w = 1.0;
    viewMtx.w = 1.0;
    camMtx.v1.y = 0.0;
    camMtx.v1.z = 0.0;
    camMtx._m14 = 0.0;
    camMtx.v2.x = 0.0;
    camMtx.v2.z = 0.0;
    camMtx._m24 = 0.0;
    camMtx.v3.x = 0.0;
    camMtx.v3.y = 0.0;
    camMtx._m34 = 0.0;
    camMtx.Pos.x = 0.0;
    camMtx.Pos.y = 0.0;
    camMtx.Pos.z = 0.0;
    camMtx.mtxflag = camMtx.mtxflag & 2;
    MATH_MakeOGLMatrix(&worldMtx, &camMtx);
    D3D_SaveEverythingToBackup(1);
    texture = D3D_GetWaterTexture();
    memcpy(&d3dTransformMatrix, &viewMtx, sizeof(d3dTransformMatrix));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_VIEW, (D3DMATRIX*)&viewMtx);
    memcpy(&d3dTransformMatrix2, &worldMtx, sizeof(d3dTransformMatrix2));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_WORLD, (D3DMATRIX*)&worldMtx);
    D3D_SetTransformAndSaveMatrix(texture, 0);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTexCoordIndex, 11, 0x10000);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3dTextureTransformFlags, 24, 0x103);
    D3D_RenderStateSet(&renderStateConfig.d3d_normalizeNormals, 143, 0);
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 0, waterStreamData, waterOffsetInBytes, 32);
    D3DRenderParams.d3dDev->lpVtbl->SetIndices(D3DRenderParams.d3dDev, waterIndexData);
    D3DRenderParams.d3dDev->lpVtbl->SetVertexShader(D3DRenderParams.d3dDev, NULL);
    D3DRenderParams.d3dDev->lpVtbl->SetFVF(D3DRenderParams.d3dDev, 210);
    D3D_RenderStateSet(&renderStateConfig.d3dAlphaBlendEnable, 27, 1);
    D3D_RenderStateSet(&renderStateConfig.d3d_Lighting, 137, 0);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorOp, 1, 12);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg1, 2, 2);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg2, 3, 0);
    D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_alphaOp, 4, 1);
    D3D_SamplerStateSet(0, &samplerConfig[0].d3d_magfilter, 5, 2);
    D3D_SamplerStateSet(0, &samplerConfig[0].d3d_minfilter, 6, 2);
    D3D_SamplerStateSet(0, &samplerConfig[0].d3d_addressu, 1, 3);
    D3D_SamplerStateSet(0, &samplerConfig[0].d3d_addressv, 2, 3);
    D3D_RenderStateSet(&renderStateConfig.d3dSrcBlend, 19, 2);
    D3D_RenderStateSet(&renderStateConfig.d3dDestBlend, 20, 1);
    D3DRenderParams.d3dDev->lpVtbl->SetTexture(D3DRenderParams.d3dDev, 0, (IDirect3DBaseTexture9*)texture);
    D3D_RenderStateSet(&renderStateConfig.d3dColorWriteEnable, 168, 15);
    D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, 28, 1);
    D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, 14, 0);
    D3D_RenderStateSet(&renderStateConfig.d3d_zFunc, 23, 4);
    //D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FILLMODE, D3DFILL_WIREFRAME);
    D3DRenderParams.d3dDev->lpVtbl->DrawIndexedPrimitive(D3DRenderParams.d3dDev,
        5,
        0,
        0,
        water->verticallVertexNum * water->horizontalVertexNum,
        0,
        wtr_primitiveCount);
    //D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, D3DRS_FILLMODE, D3DFILL_SOLID);
    D3D_RestoreEverythingFromBackup();
    D3D_RenderStateSet(&renderStateConfig.d3d_zWriteEnable, 14, 1);
    D3D_RenderStateSet(&renderStateConfig.d3d_zFunc, 23, 4);
}

void D3D_PrepareWaterRendering(void)
{
    D3D_ResetNow();
    float clipPlane[4];

    /* Without a device this renderer was not the one chosen. The
       engine calls in here directly rather than through the
       interface, so this runs whichever renderer is in force, and
       the only right answer is to do nothing. */
    if (!D3DRenderParams.d3dDev)
        return;

    if (pst_GlobalsWaterParams)
    {
        PRO_QPC_StartTime(48);
        D3DRenderParams.d3dDev->lpVtbl->GetRenderTarget(D3DRenderParams.d3dDev, 0, &d3dRTToGet);
        D3DRenderParams.d3dDev->lpVtbl->GetDepthStencilSurface(D3DRenderParams.d3dDev, &d3dWaterDSSurfaceToGet);
        D3DRenderParams.d3dDev->lpVtbl->GetViewport(D3DRenderParams.d3dDev, &d3dViewPort);
        D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, d3dWaterRTtoSet);
        D3DRenderParams.d3dDev->lpVtbl->SetDepthStencilSurface(D3DRenderParams.d3dDev, d3dDSSurfaceToSet);
        D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, 0, 3, pst_GlobalsWaterParams->waterEngine.bottomColor, 1.0f, 0);
        D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, d3dRTToGet);
        D3DRenderParams.d3dDev->lpVtbl->SetDepthStencilSurface(D3DRenderParams.d3dDev, d3dWaterDSSurfaceToGet);
        D3DRenderParams.d3dDev->lpVtbl->SetViewport(D3DRenderParams.d3dDev, &d3dViewPort);
        if (d3dRTToGet)
        {
            d3dRTToGet->lpVtbl->Release(d3dRTToGet);
            d3dRTToGet = NULL;
        }
        if (d3dWaterDSSurfaceToGet)
        {
            d3dWaterDSSurfaceToGet->lpVtbl->Release(d3dWaterDSSurfaceToGet);
            d3dWaterDSSurfaceToGet = NULL;
        }
        MATH_MakeOGLMatrix(&d3dCameraMtx, &gpst_DX_stDD->ct.cam.cameraMtx);
        if (tweak_water_clip)
        {
            /* Shared with the other renderer: the plane has no device
               in it either. */
            WRF_ClipPlane(clipPlane, waterHeight, tweak_water_off);
            D3DRenderParams.d3dDev->lpVtbl->SetClipPlane(D3DRenderParams.d3dDev, 0, clipPlane);
        }
        PRO_QPC_RecordTimeDecRef(48);
        water_ClippingHasBeenSet = 1;
    }
    else
    {
        water_ClippingHasBeenSet = 0;
    }
}

int D3D_setWaterRenderParamsIfWaterRenderingIsActive()
{
    tGameObjectBV* bv;
    Mtx4x4 worldMtx;

    if (!water_ClippingHasBeenSet)
        return 0;
    bv = gpst_DX_stDD->currTargetGao->boundingVolume;
    /* Whether this object earns a second draw has no device in it, so
       it is the shared reflection code's answer and the other renderer
       asks the same question the same way. */
    if (!WRF_b_WorthReflecting(bv, OBJ_BV_IsSphere(bv), tweak_water_min_bv))
        return 0;
    PRO_QPC_StartTime(48);
    D3DRenderParams.d3dDev->lpVtbl->GetRenderTarget(D3DRenderParams.d3dDev, 0, &d3dRTToGet);
    D3DRenderParams.d3dDev->lpVtbl->GetDepthStencilSurface(D3DRenderParams.d3dDev, &d3dWaterDSSurfaceToGet);
    D3DRenderParams.d3dDev->lpVtbl->GetViewport(D3DRenderParams.d3dDev, &d3dViewPort);
    D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, d3dWaterRTtoSet);
    D3DRenderParams.d3dDev->lpVtbl->SetDepthStencilSurface(D3DRenderParams.d3dDev, d3dDSSurfaceToSet);
    d3dCullModeBackup = renderStateConfig.d3dCullMode;
    if (renderStateConfig.d3dCullMode == 2)
        D3D_RenderStateSet(&renderStateConfig.d3dCullMode, 22, 3);
    else if (renderStateConfig.d3dCullMode == 3)
        D3D_RenderStateSet(&renderStateConfig.d3dCullMode, 22, 2);
    memcpy(&d3dTransformMatrixBackup, &d3dTransformMatrix, sizeof(d3dTransformMatrix));
    memcpy(&d3dTransformMatrix2Backup, &d3dTransformMatrix2, sizeof(d3dTransformMatrix2));
    /* Shared with the other renderer, for the same reason. */
    WRF_Mirror(&worldMtx, gpst_DX_stDD->currTargetGao->matrices, waterHeight);
    memcpy(&d3dTransformMatrix2, &worldMtx, sizeof(d3dTransformMatrix2));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_WORLD, (D3DMATRIX*)&worldMtx);
    memcpy(&d3dTransformMatrix, &d3dCameraMtx, sizeof(d3dTransformMatrix));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_VIEW, (D3DMATRIX*)&d3dCameraMtx);
    if (tweak_water_clip)
    {
        D3D_RenderStateSet(&renderStateConfig.d3dClipPlaneEnable, 152, 1);
    }
    return 1;
}

void D3D_RestoreRenderParamsAfterWaterRendering()
{
    if (tweak_water_clip && renderStateConfig.d3dClipPlaneEnable)
    {
        renderStateConfig.d3dClipPlaneEnable = 0;
        D3DRenderParams.d3dDev->lpVtbl->SetRenderState(D3DRenderParams.d3dDev, 152, 0);
    }
    memcpy(&d3dTransformMatrix, &d3dTransformMatrixBackup, sizeof(d3dTransformMatrix));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_VIEW, &d3dTransformMatrixBackup);
    memcpy(&d3dTransformMatrix2, &d3dTransformMatrix2Backup, sizeof(d3dTransformMatrix2));
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_WORLD, &d3dTransformMatrix2Backup);
    D3D_RenderStateSet(&renderStateConfig.d3dCullMode, 22, d3dCullModeBackup);
    D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, d3dRTToGet);
    D3DRenderParams.d3dDev->lpVtbl->SetDepthStencilSurface(D3DRenderParams.d3dDev, d3dWaterDSSurfaceToGet);
    D3DRenderParams.d3dDev->lpVtbl->SetViewport(D3DRenderParams.d3dDev, &d3dViewPort);
    if (d3dRTToGet)
    {
        d3dRTToGet->lpVtbl->Release(d3dRTToGet);
        d3dRTToGet = NULL;
    }
    if (d3dWaterDSSurfaceToGet)
    {
        d3dWaterDSSurfaceToGet->lpVtbl->Release(d3dWaterDSSurfaceToGet);
        d3dWaterDSSurfaceToGet = NULL;
    }
    PRO_QPC_RecordTimeDecRef(48);
}

/* The reflection of what was just drawn. On the Vita the layer copies
   the draws it recorded since D3D_l_MarkReflection, with the mirrored
   matrices (RFL_Repeat, vita/affichage_d3d9.cpp): one call in place of the
   whole change of target and back, and of the second drawing. It answers 0
   where it cannot, and then, as everywhere else, the object is drawn again.
   The build with REFLETS_VERIFIE does both and compares them. */
#ifdef __vita__
void RFL_Mark(void* device);
int RFL_Repeat(void* device, void* target, void* depth, const void* world, const void* view, int cull, int clip);
void RFL_CompareBegin(void* device);
void RFL_CompareEnd(void* device);

static void D3D_l_MarkReflection(void)
{
    if (water_ClippingHasBeenSet)
        RFL_Mark(D3DRenderParams.d3dDev);
}

/* 1 when the object needs no second drawing: it has no reflection, or has it */
static int D3D_l_RepeatReflection(void)
{
    tGameObjectBV* bv;
    Mtx4x4 worldMtx;
    int cull;

    if (!water_ClippingHasBeenSet)
        return 1;
    bv = gpst_DX_stDD->currTargetGao->boundingVolume;
    if (!WRF_b_WorthReflecting(bv, OBJ_BV_IsSphere(bv), tweak_water_min_bv))
        return 1;
    WRF_Mirror(&worldMtx, gpst_DX_stDD->currTargetGao->matrices, waterHeight);
    cull = renderStateConfig.d3dCullMode;
    if (cull == 2 || cull == 3)
        cull = 5 - cull;
    return RFL_Repeat(D3DRenderParams.d3dDev, d3dWaterRTtoSet, d3dDSSurfaceToSet, &worldMtx, &d3dCameraMtx, cull,
                      tweak_water_clip ? 1 : renderStateConfig.d3dClipPlaneEnable);
}
#endif

/* Where the caller writes everything in order and reads nothing back, the
   layer may hand out the graphics chip's own memory (a hint: see Lock in
   ../port/src/lib/winapi/d3d9_resources.cpp). */
#ifdef __vita__
#define D3DLOCK_STRAIGHT 0x40000000
#else
#define D3DLOCK_STRAIGHT 0
#endif
static int vboLockFlags;
#ifdef __vita__
extern int VIT_gi_Ab;       /* vita/essai.c */
#endif

/* Whether the object still has to be drawn again for its reflection */
#if defined(__vita__) && defined(REFLETS_VERIFIE)
static int reflectionRepeated;
static int D3D_l_CompareReflection(void)
{
    reflectionRepeated = water_ClippingHasBeenSet && D3D_l_RepeatReflection();
    if (reflectionRepeated)
        RFL_CompareBegin(D3DRenderParams.d3dDev);
    return 1;
}
#define D3D_L_NEEDS_REFLECTION() D3D_l_CompareReflection()
#define D3D_L_REFLECTION_DRAWN() do { if (reflectionRepeated) RFL_CompareEnd(D3DRenderParams.d3dDev); } while (0)
#elif defined(__vita__)
#define D3D_L_NEEDS_REFLECTION() (!D3D_l_RepeatReflection())
#define D3D_L_REFLECTION_DRAWN() ((void)0)
#else
#define D3D_L_NEEDS_REFLECTION() 1
#define D3D_L_REFLECTION_DRAWN() ((void)0)
#endif

#ifdef __vita__
static int vboInPlace;          /* the last lock gave the chip's own memory, good past the unlock */
#endif

tVertex_type_142_generic* D3D_LockCurrentVBO(int vertexNum)
{
    int offset;
    int flags;
    tVertex_type_142_generic* locked;

    offset = d3dStreamCurrentOffset;
    flags = 4096;
    if ((unsigned int)(d3dStreamCurrentOffset + sizeof(tVertex_type_142_generic) * vertexNum) >= 2097152)
    {
        offset = 0;
        d3dStreamCurrentOffset = 0;
        flags = 8192;
    }
    VBOs[currentVBOSelected]->lpVtbl->Lock(VBOs[currentVBOSelected], offset, sizeof(tVertex_type_142_generic) * vertexNum, (void **)&locked, flags | vboLockFlags);
    d3dStreamActDataSize = sizeof(tVertex_type_142_generic) * vertexNum;
#ifdef __vita__
    vboInPlace = flags == 4096 && (vboLockFlags & D3DLOCK_STRAIGHT);
#endif
    return locked;
}

void D3D_FillCurrentVBO(int stream)
{
    VBOs[currentVBOSelected]->lpVtbl->Unlock(VBOs[currentVBOSelected]);
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, stream, VBOs[currentVBOSelected], d3dStreamCurrentOffset, sizeof(tVertex_type_142_generic));
    D3DRenderParams.d3dDev->lpVtbl->SetFVF(D3DRenderParams.d3dDev, D3DFVF_TEX1 | D3DFVF_DIFFUSE | D3DFVF_XYZ);
    d3dStreamCurrentOffset += d3dStreamActDataSize;
    d3dStreamActDataSize = 0;
}

/* Check build: each batch of sprites written both ways, into the chip's
   memory as the game now does and into plain memory, and compared before
   it is drawn. */
#ifdef SPRITES_VERIFIE
static char* sprCheck; static tVertex_type_142_generic *sprStart, *sprPlain; static int sprBytes, sprRoom;
void EQP_FinishPosts(void);
static unsigned sprBatches, sprWrong, sprShort, sprNew, sprNewNum;

static void D3D_l_SpritesBegin(int spriteNum)
{
    sprBytes = 6 * spriteNum * sizeof(tVertex_type_142_generic);
    if (sprBytes > sprRoom)
        sprCheck = realloc(sprCheck, sprRoom = sprBytes);
    memset(sprCheck, 0xA5, sprBytes);
    sprStart = d3d_requestDrawSelectedVBO;
    sprPlain = (tVertex_type_142_generic*)sprCheck;
}

static void D3D_l_SpritesEnd(void)
{
    int off;

    EQP_FinishPosts();
    off = memcmp(sprCheck, sprStart, sprBytes) != 0;

    if (d3dRequestPrimitiveCount2 && sprShort++ < 20)
        GDI_OutputDebugString("SPRITES lot incomplet : %d triangles sur %d\n", d3dRequestPrimitiveCount2, d3dRequestPrimitiveCount);
    if (off && sprWrong++ < 20)
        GDI_OutputDebugString("SPRITES difference : lot de %d octets\n", sprBytes);
    if (++sprBatches % 500 == 1)
        GDI_OutputDebugString("SPRITES %u lots compares, %u differences, %u incomplets ; %u ecrits d'un coup (%u sprites)\n", sprBatches, sprWrong, sprShort, sprNew, sprNewNum);
}
#endif

void D3D_Request_SpriteDraw()
{
    D3D_ResetNow();
    if (d3d_requestDrawSelectedVBO)
    {
#ifdef SPRITES_VERIFIE
        D3D_l_SpritesEnd();
#endif
        d3d_requestDrawSelectedVBO = NULL;
        D3D_FillCurrentVBO(0);
        D3DRenderParams.d3dDev->lpVtbl->DrawPrimitive(D3DRenderParams.d3dDev, 4, 0, d3dRequestPrimitiveCount);
    }
}

void D3D_Request_PrepareForDrawing(int spriteNum)
{
    D3D_ResetNow();
    if (spriteNum)
    {
        D3D_RenderStateSet(&renderStateConfig.d3dFillMode, 8, 3);
        D3D_RenderStateSet(&renderStateConfig.d3dCullMode, 22, 2);
        d3dRequestPrimitiveCount = 2 * spriteNum;
        d3dRequestPrimitiveCount2 = 2 * spriteNum;
#ifdef __vita__
        /* D3D_FillSelectedVBOWithSprite, the only one to write here, goes
           from the first vertex to the last and reads nothing back, and
           GSP_Walk gives it exactly as many sprites as were asked for. */
        vboLockFlags = VIT_gi_Ab ? D3DLOCK_STRAIGHT : 0;
#endif
        d3d_requestDrawSelectedVBO = D3D_LockCurrentVBO(6 * spriteNum);
        vboLockFlags = 0;
#ifdef SPRITES_VERIFIE
        D3D_l_SpritesBegin(spriteNum);
#endif
    }
}

void D3D_FillSelectedVBOWithSprite(tD3dSpriteData* sprite)
{
    tVertex_type_142_generic* out;
    unsigned int color;

    out = d3d_requestDrawSelectedVBO;
#ifdef SPRITES_VERIFIE
    if (sprPlain && out && d3dRequestPrimitiveCount2)
    {
        /* the same lines into plain memory first */
        tVertex_type_142_generic* const straight = out;
        tVertex_type_142_generic* const plain = sprPlain;

        d3d_requestDrawSelectedVBO = plain; sprPlain = NULL;
        D3D_FillSelectedVBOWithSprite(sprite);
        sprPlain = plain + 6; d3dRequestPrimitiveCount2 += 2;
        d3d_requestDrawSelectedVBO = straight;
    }
#endif
    if (d3d_requestDrawSelectedVBO && d3dRequestPrimitiveCount2)
    {
        color = sprite->color & 0xFF00FF00 | ((sprite->color >> 16) & 0xff) | ((uint8_t)sprite->color << 16);
        out[0].v1 = sprite->v1;
        out[0].color = color;
        out[0].uvSet1.u = 1.0f;
        out[0].uvSet1.v = 1.0f;
        out[1].v1 = sprite->v2;
        out[1].color = color;
        out[1].uvSet1.u = 0.0f;
        out[1].uvSet1.v = 1.0f;
        out[2].v1 = sprite->v3;
        out[2].color = color;
        out[2].uvSet1.u = 0.0f;
        out[2].uvSet1.v = 0.0f;
        out[3].v1 = sprite->v1;
        out[3].color = color;
        out[3].uvSet1.u = 1.0f;
        out[3].uvSet1.v = 1.0f;
        out[4].v1 = sprite->v3;
        out[4].color = color;
        out[4].uvSet1.u = 0.0f;
        out[4].uvSet1.v = 0.0f;
        out[5].v1 = sprite->v4;
        out[5].color = color;
        out[5].uvSet1.u = 1.0f;
        out[5].uvSet1.v = 0.0f;
        d3d_requestDrawSelectedVBO = out + 6;
        d3dRequestPrimitiveCount2 -= 2;
    }
}

int D3D_l_Request(int type, void *param)
{
    switch (type)
    {
    case 1:
        D3D_Request_SetFogParams((tFogParams*)param);
        break;
    case 12:
        D3D_TextureStore((tTexUploadRequest*)param);
        break;
    case 18:
        D3D_Request_PrepareForDrawing((int)(size_t)param);
        break;
    case 19:
    case 33:
        D3D_FillSelectedVBOWithSprite((tD3dSpriteData*)param);
        break;
    case 20:
        D3D_Request_SpriteDraw();
        break;
    case 24:
        D3D_GetSnapShot((tGdi_SnapshotRequest*)param);
        break;
    case 26:
        D3D_SaveScreenshot();
        break;
    case 25:
        D3D_ResetNow();
        D3D_RenderStateSet(&renderStateConfig.d3dFogEnable, D3DRS_FOGENABLE, (int)(size_t)param);
        break;
    default:
        break;
    }
    return 0;
}

int D3D_l_Texture_Store(struct sGdi_DisplayData* dd, int textureNum)
{
    int count;
    unsigned int bytes;

    count = textureNum;
    if (!textureNum)
        count = 1;
    bytes = MEM_PTR_BYTES * (count + 1);
    D3DRenderParams.d3dTextureNum = count;
    D3DRenderParams.d3dTextures = (IDirect3DTexture9 **)MEM_p_Alloc(bytes);
    memset(D3DRenderParams.d3dTextures, 0, bytes);
    D3DRenderParams.d3dSourceTextures = (IDirect3DTexture9**)MEM_p_Alloc(bytes);
    memset(D3DRenderParams.d3dSourceTextures, 0, bytes);
    return 1;
}

#ifdef __vita__
#include "../vita/blocs.h"
#include "../equipe.h"
int VIT_gi_Textures32;      /* leave them all in 32 bits, to compare */
#define D3D_BLOCKS_WORST 100    /* mean squared error (28 dB): beyond that, 32 bits */

#ifdef SCRIPTS_VERIFIE
#include <psp2/kernel/processmgr.h>
static unsigned d3d_blocks[6];  /* BC1, BC3, badly rendered, KB in 32 bits, KB in blocks, microseconds */
#endif

/* A texture that will not change, in blocks: a quarter or an eighth of
   the room, and as much less for the chip to read. Its smaller levels
   are the ones the layer would make. Returns 0 if it must stay in 32
   bits; `pixels` is then as it was. */
static int D3D_l_b_LoadInBlocks(char* pixels, int width, int height, int idx)
{
    IDirect3DTexture9 *source = NULL, *dest = NULL;
    D3DLOCKED_RECT locked;
    unsigned level, levels;
    int w = width, h = height, bc3, error = 0, result = 0;
    D3DFORMAT format;
#ifdef SCRIPTS_VERIFIE
    const unsigned long long start = sceKernelGetProcessTimeWide();
#endif

    /* the small ones take next to nothing and lose the most */
    if (VIT_gi_Textures32 || !pixels || width <= 32 || height <= 32 || (width & (width - 1)) || (height & (height - 1)))
        return 0;
    bc3 = !BLC_b_Opaque((unsigned char*)pixels, width * height);
    format = bc3 ? D3DFMT_DXT5 : D3DFMT_DXT1;
    D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, width, height, 0, 0, format, D3DPOOL_SYSTEMMEM, &source, 0);
    if (!source)
        return 0;
    levels = source->lpVtbl->GetLevelCount(source);
    for (level = 0; level < levels; level++)
    {
        if (FAILED(source->lpVtbl->LockRect(source, level, &locked, NULL, 0)))
            break;
        error = BLC_Encode((unsigned char*)pixels, w, h, bc3, (unsigned char*)locked.pBits, locked.Pitch);
        source->lpVtbl->UnlockRect(source, level);
        if (level == 0)
        {
            if (error > D3D_BLOCKS_WORST)
                break;
            D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, width, height, 0, 0, format, D3DPOOL_DEFAULT, &dest, 0);
            if (!dest)
                break;
        }
        /* from here on the pixels are used up: the caller frees them */
        if (level + 1 < levels)
        {
            BLC_Halve((unsigned char*)pixels, w, h);
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
        result = level + 1 == levels;
    }
    if (result)
        D3DRenderParams.d3dDev->lpVtbl->UpdateTexture(D3DRenderParams.d3dDev, (IDirect3DBaseTexture9*)source, (IDirect3DBaseTexture9*)dest);
    else
    {
        if (dest)
            GDI_OutputDebugString("texture %d: %dx%d in blocks refused\n", idx, width, height);
        source->lpVtbl->Release(source);
        source = NULL;
    }
#ifdef SCRIPTS_VERIFIE
    d3d_blocks[result ? bc3 : 2]++;
    d3d_blocks[3] += width * height * 4 / 3 >> 8;
    d3d_blocks[4] += result ? (width * height * 4 / 3 >> 10) >> !bc3 : width * height * 4 / 3 >> 8;
    d3d_blocks[5] += (unsigned)(sceKernelGetProcessTimeWide() - start);
    GDI_OutputDebugString("BLOCS %d %dx%d %s niveaux %u erreur %d ; en tout BC1 %u BC3 %u laissees %u, %u -> %u Ko, %u ms\n", idx, width, height,
                          !result ? "32 bits" : bc3 ? "BC3" : "BC1", levels, error, d3d_blocks[0], d3d_blocks[1], d3d_blocks[2], d3d_blocks[3], d3d_blocks[4], d3d_blocks[5] / 1000);
#endif
    if (!result && !dest)
        return 0;
    D3DRenderParams.d3dTextures[idx] = dest;
    D3DRenderParams.d3dSourceTextures[idx] = source;
    return 1;
}
#endif

void D3D_Palette_Load(struct sGdi_DisplayData* dd, struct sEngTexListElemStruct* tle, struct sEngTexIntermediateStruct* inter, int idx)
{
    int depth;
    int width;
    int height;
    int16_t texFlags;
    int mipLevels;
    int result;
    IDirect3DTexture9* source;
    IDirect3DTexture9* dest;
    char* srcRow;
    char* destRow;
    unsigned int rowBytes;
    int row;
    IDirect3DSurface9* surface;
    char* pixels;
    D3DLOCKED_RECT locked;

    depth = inter->colorDepth2;
    width = tle->normalData.width;
    pixels = inter->imgDataPtr;
    height = tle->normalData.height;
    if (!D3DRenderParams.Mipmapping
        || (texFlags = inter->tp.flagsUnkAndProceduralUnkb1, (texFlags & 0x40) != 0)
        || (texFlags & 0x200) != 0
        || inter->tp.type == 5)
    {
        inter->bmpUnkb1 &= ~0x10u;
        mipLevels = 1;
    }
    else
    {
        inter->bmpUnkb1 |= 0x10u;
        mipLevels = 0;
    }
    tle->texElemFlag = inter->bmpUnkb1;
    source = 0;
    dest = 0;
    if (depth != 32 && depth != 24)
    {
        D3DRenderParams.d3dTextures[idx] = NULL;
        D3DRenderParams.d3dSourceTextures[idx] = NULL;
        return;
    }
#ifdef __vita__
    /* no smaller levels: a font, a palette, or drawn by the program as
       the game goes. These stay as they are. */
    if (mipLevels == 0 && D3D_l_b_LoadInBlocks(pixels, height, width, idx))
    {
        dd->texManager.paletteUsedMemory += (depth == 32 ? 4 : 3) * height * width;
        return;
    }
#endif
    if (D3DRenderParams.Mipmapping && D3DRenderParams.argbIsSupportedForTextures == 1)
    {
        D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, height, width, 1, 0, 21, 2, &source, 0);
        result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(
            D3DRenderParams.d3dDev,
            height,
            width,
            mipLevels,
            0x400,
            21,
            0,
            &dest,
            0);
    }
    else
    {
        D3DRenderParams.d3dDev->lpVtbl->CreateTexture(D3DRenderParams.d3dDev, height, width, mipLevels, 0, 21, 2, &source, 0);
        result = D3DRenderParams.d3dDev->lpVtbl->CreateTexture(
            D3DRenderParams.d3dDev,
            height,
            width,
            mipLevels,
            0,
            21,
            0,
            &dest,
            0);
    }
    D3D_ExitIfFailed(result);
    if (dest && source)
    {
        if (depth == 32)
            dd->texManager.paletteUsedMemory += 4 * height * width;
        else
            dd->texManager.paletteUsedMemory += 3 * height * width;
        source->lpVtbl->GetSurfaceLevel(source, 0, &surface);
        surface->lpVtbl->LockRect(surface, &locked, 0, 0);
        destRow = (char*)locked.pBits;
        srcRow = pixels;
        rowBytes = 4 * height;
        for (row = 0; row < width; row++)
        {
            memcpy(destRow, srcRow, rowBytes);
            srcRow += rowBytes;
            destRow += locked.Pitch;
        }
        surface->lpVtbl->UnlockRect(surface);
        surface->lpVtbl->Release(surface);
        if (D3DRenderParams.Mipmapping && D3DRenderParams.argbIsSupportedForTextures != 1)
            D3D_b_TextureBuildMipLevels(source);
        D3DRenderParams.d3dDev->lpVtbl->UpdateTexture(D3DRenderParams.d3dDev, (IDirect3DBaseTexture9*)source, (IDirect3DBaseTexture9*)dest);
    }
    else
    {
        if (dest)
        {
            dest->lpVtbl->Release(dest);
            dest = NULL;
        }
        if (source)
        {
            source->lpVtbl->Release(source);
            source = NULL;
        }
    }
    D3DRenderParams.d3dTextures[idx] = dest;
    D3DRenderParams.d3dSourceTextures[idx] = source;
}

/* Each quad goes straight into the buffer the device has locked, as
   the walk finishes it. */
static void D3D_l_EmitSprite(void* user, const tGdi_SpriteQuad* quad)
{
    tGdi_DisplayData* dd = (tGdi_DisplayData*)user;

    dd->Request(33, (void*)quad);
}

int D3D_DrawSprites(struct sGeoSprites* sprites, void* positions, int num)
{
    D3D_ResetNow();
    tBigBufferStruct* bb;
    tGsp_Source       src;

    (void)num;

    bb = gpst_DX_stDD->bigBuffer;
    src.positions = positions;
    src.colors = bb->vertexColorArray;
    if (src.colors == (int*)bb->data3FinalColorWithShadow)
        COL_Need();
    src.second = bb->vertexColorArraySecond;
    src.mask = bb->colorMask;
    src.alpha = D3DRenderParams.colorMaskAlpha;
    src.solidColor = (unsigned int)bb->solidVertexColor;
    src.matrix = gpst_DX_stDD->matrixStack.actMatrixElem;
    src.waveSprite = GDI_gb_WaveSprite;

    gpst_DX_stDD->Request(18, (void*)(size_t)sprites->num);
#ifdef __vita__
#ifdef SPRITES_VERIFIE
    /* the old way into plain memory, the new one into the chip's, and
       D3D_l_SpritesEnd compares them */
    if (VIT_gi_Ab && sprites->num)
    {
        tVertex_type_142_generic* const straight = d3d_requestDrawSelectedVBO;

        d3d_requestDrawSelectedVBO = sprPlain; sprPlain = NULL;
        GSP_Walk(sprites, &src, D3D_l_EmitSprite, gpst_DX_stDD);
        d3d_requestDrawSelectedVBO = straight;
        if (GSP_b_WriteTriangles(straight, sprites, &src, vboInPlace))
            sprNew++, sprNewNum += sprites->num;
        else
            memcpy(straight, sprCheck, sprBytes);
    }
    else
#endif
    if (VIT_gi_Ab && d3d_requestDrawSelectedVBO && GSP_b_WriteTriangles(d3d_requestDrawSelectedVBO, sprites, &src, vboInPlace))
        d3dRequestPrimitiveCount2 = 0;
    else
#endif
    GSP_Walk(sprites, &src, D3D_l_EmitSprite, gpst_DX_stDD);
    gpst_DX_stDD->Request(20, 0);
    return 0;
}

/* The packing lives in geovertex.c now, shared with the vertex
   building that uses it; the other callers in this file reach it
   through here. */
static unsigned int D3D_VertexColor(int* colors, int* second, int mask, int alpha,
                                    int idx, int secondIdx)
{
    return GVX_ui_Color(colors, second, mask, alpha, idx, secondIdx);
}

#ifdef __vita__
extern int VIT_gi_Ab;       /* vita/essai.c */
#endif
/* The colours already written for the object being drawn. A material of several layers goes back and forth between two
   or three sets of them, chunk after chunk, and each change used to write those of the whole object again. Forgotten as
   soon as an array they come from is worked out again. */
#define SETS 8
static struct { const tGEOGRO* geo; const int* colors; int mask, alpha, solid, start; } d3d_set[SETS];
static int d3d_setNum;

void D3D_ColorsChanged(void)
{
    d3d_setNum = 0;
#ifdef __vita__
    COL_Stale();
#endif
}

static int D3D_l_Set(const tGEOGRO* geogro, const int* colors, int mask, int alpha, int solid)
{
    int i;

    for (i = 0; i < d3d_setNum; i++)
        if (d3d_set[i].geo == geogro && d3d_set[i].colors == colors && d3d_set[i].mask == mask && d3d_set[i].alpha == alpha
            && (colors || d3d_set[i].solid == solid))
            return i;
    return -1;
}

static void D3D_l_KeepSet(const tGEOGRO* geogro, const int* colors, int mask, int alpha, int solid, int start)
{
    if (d3d_setNum == SETS)
        d3d_setNum = 0;
    d3d_set[d3d_setNum].geo = geogro; d3d_set[d3d_setNum].colors = colors; d3d_set[d3d_setNum].mask = mask;
    d3d_set[d3d_setNum].alpha = alpha; d3d_set[d3d_setNum].solid = solid; d3d_set[d3d_setNum++].start = start;
}

#ifdef COULEURS_VERIFIE
/* Check build: what is taken again, against what would have been written. */
static void D3D_l_CheckSet(const tGEOGRO* geogro, const int* colors, int mask, int alpha, int solid, int start, int num)
{
    static unsigned int sets, all, wrong;
    unsigned int* there;
    int i, bad = 0;

    EQP_FinishPosts();
    if (D3DRenderParams.d3dColorsVB->lpVtbl->Lock(D3DRenderParams.d3dColorsVB, start * D3DRenderParams.stride, D3DRenderParams.stride * num, (void**)&there, 4096 | 0x40000000) < 0)
        return;
    for (i = 0; i < num; i++)
    {
        unsigned int one = GVX_ui_SolidColor(mask, alpha, solid);

        if (colors)
        {
            const unsigned int packed = mask ^ (alpha | colors[i < (int)geogro->vertexNum ? i : geogro->splitFrom[i - geogro->vertexNum]]);

            one = packed & 0xFF00FF00 | ((uint8_t)packed << 16) | ((packed >> 16) & 0xff);
        }
        bad |= there[i] != one;
    }
    D3DRenderParams.d3dColorsVB->lpVtbl->Unlock(D3DRenderParams.d3dColorsVB);
    if (bad && wrong++ < 30)
        GDI_OutputDebugString("COULEURS difference: objet %p, %d sommets, couleurs %p\n", (void*)geogro, num, (void*)colors);
    all += num;
    if (++sets % 50000 == 1)
        GDI_OutputDebugString("COULEURS %u jeux repris (%u milliers de sommets), %u differences\n", sets, all / 1000, wrong);
}
#endif

/* uvs: whether the coordinates are read; a shadow has none. */
static void D3D_DrawIndexedStreams(tGEOGRO* geogro, tGeoWholeTriangleStripBlock* block, int uvs)
{
    unsigned int i;
    tD3dStreamInfoElem* info;

    for (i = 0; i < block->streamsNum; i++)
    {
        info = &block->d3dStreamInfoElems[i];
        if (GDI_gi_TextureUVMode != 2
            && (i == 0 || uvs && geogro->uvBuffers && info->vbIdx != info[-1].vbIdx))    /* else it is in place already */
        {
            if (uvs && geogro->uvBuffers)
            {
                D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 2, geogro->uvBuffers[info->vbIdx], 0, 8);
                D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(
                    D3DRenderParams.d3dDev,
                    D3DRenderParams.vertexDeclarationIFd3dUVVBISnotNull);
            }
            else
            {
                D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 2, 0, 0, 0);
                D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(
                    D3DRenderParams.d3dDev,
                    D3DRenderParams.vertexDeclarationIFd3dUVVBIsNull);
            }
        }
        D3DRenderParams.d3dDev->lpVtbl->DrawIndexedPrimitive(
            D3DRenderParams.d3dDev,
            5,
            0,
            0,
            geogro->vertexNum + geogro->splitNum,
            info->startIndex,
            info->primitiveCount - 2);
    }
}

#ifdef __vita__
extern int pf_draw_between;                     /* d3d9_device.cpp */
extern const void* pf_draw_who;                 /* the object, for vertices made at each frame: the picture between finds it by that */
extern volatile int pf_menu;
extern const float (*STR_gpf_Steps)[2];         /* geostr.c */
static int d3d_poseVertices;                    /* the deformed vertices in d3dXYZVB are followed by those of the picture between */
#endif

int D3D_l_DrawElementIndexedTriangles(struct sGeoTriangleChunks* triangleChunks, Vec3* verticesIN, struct sGeoUVElem* UVs, int vertexNum)
{
#ifdef __vita__
    const float (*steps)[2];
    const Vec3 *poseNow = NULL, *poseWas = NULL;
    extern const Vec3* SOFT_gpst_Was;               /* soft.c */
#endif
    D3D_ResetNow();
    tGEOGRO* geogro;
    tGeoWholeTriangleStripBlock* block;
    tBigBufferStruct* bb;
    tVertex_type_142_generic* out;
    unsigned int triangleNum;
    int immediate;
    int mismatch;
    int useVertexUv;
    int* colors;
    int* second;
    int mask;
    int alpha;
    int solid;
    int savedArg1;
    int savedArg2;
    int start;
    int lockFlags;
    unsigned int i;
    void* locked;
    unsigned int* lockedColors;
    unsigned int solidColor = 0;// TODO FIXME ???????? játék nem initeli

    triangleNum = triangleChunks->triangleNum;
    if (!triangleNum)
        return 0;
    geogro = gpst_DX_stDD->GROGEO;
    block = NULL;
    immediate = 1;
    if (geogro)
    {
        mismatch = 0;
#ifdef __vita__
        /* no coordinates at all: a shadow's outline, which the strips give as well */
        if (geogro->UVs != UVs && GDI_gi_TextureUVMode != 2 && !(VIT_gi_Ab && !UVs))
#else
        if (geogro->UVs != UVs && GDI_gi_TextureUVMode != 2)
#endif
            mismatch = 1;
        if (verticesIN == geogro->vertices && (gpst_DX_stDD->flags & 0x400) != 0)
            mismatch = 1;
        block = triangleChunks->triangleStripBlock;
        immediate = !geogro->indexBuffer || !block || mismatch
                    || geogro->splitNum && geogro->splitAt != geogro->vertexNum;
        vertexNum = geogro->vertexNum + geogro->splitNum;   /* the parameter is read nowhere */
    }
    /* The chrome mapping reads the normal after the matrix that places
       the object has been applied to it, and that matrix carries the
       object's scale -- so what arrives is no longer a unit vector,
       and the mapping is then read off a length as much as off a
       direction. The hardware renormalises only when it is asked to,
       and only this mode needs it; the other renderer does the same
       thing per pixel in its shader. Both ways of drawing generate the
       coordinate in hardware, so this sits above the branch. */
    D3D_RenderStateSet(&renderStateConfig.d3d_normalizeNormals,
                       D3DRS_NORMALIZENORMALS,
                       GDI_gi_TextureUVMode == 2);
    if (immediate)
    {
        tGvx_Source src;

        savedArg1 = 0;
        savedArg2 = 0;
        vboLockFlags = D3DLOCK_STRAIGHT;
#ifdef __vita__
        /* a text that moves: once more behind, where the picture between shows it (geostr.c) */
        steps = STR_gpf_Steps && GFX_gpst_Geo && verticesIN == GFX_gpst_Geo->vertices ? STR_gpf_Steps : NULL;
        if (SOFT_gpst_Was && GFX_gpst_Geo && verticesIN == GFX_gpst_Geo->vertices)      /* sorted: from all the objects */
            poseNow = verticesIN, poseWas = SOFT_gpst_Was;
        else if (!steps && geogro && verticesIN != geogro->vertices && (gpst_DX_stDD->flags & 0x400) != 0)
            COL_Pose(gpst_DX_stDD->currTargetGao, geogro, verticesIN, &poseNow, &poseWas);
        out = D3D_LockCurrentVBO((steps || poseWas ? 6 : 3) * triangleNum);
#else
        out = D3D_LockCurrentVBO(3 * triangleNum);
#endif
        vboLockFlags = 0;
        bb = gpst_DX_stDD->bigBuffer;
        second = bb->vertexColorArraySecond;
        /* the engine holds the renderer's state opaquely; inside the
           renderer it is this renderer's own struct */
        alpha = ((tGdi_D3DRenderParams*)gpst_DX_stDD->rendererState)->colorMaskAlpha;
        mask = bb->colorMask;
        colors = bb->vertexColorArray;
        if (colors == (int*)bb->data3FinalColorWithShadow)
            COL_Need();
        if (!colors)
            solidColor = GVX_ui_SolidColor(mask, alpha, bb->solidVertexColor);
        if (GDI_gi_TextureUVMode == 2)
        {
            // preserved: the colour arg 2 backup is taken from arg 1
            savedArg1 = textureStageTypeConfig[0].d3d_colorarg1;
            savedArg2 = textureStageTypeConfig[0].d3d_colorarg1;
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg1, 2, 0);
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg2, 3, 0);
            colors = 0;
            solidColor = 0;
        }
        useVertexUv = (gpst_DX_stDD->flags & 2) != 0;

        /* The vertex building is geovertex.c's, because none of it is
           this renderer's: the engine's arrays are separate and the
           vertices interleaved, and the colour packing is not
           something to write twice. */
        src.vertices = verticesIN;
        src.uvs = UVs;
        src.colors = colors;
        src.second = second;
        src.mask = mask;
        src.alpha = alpha;
        src.solidColor = solidColor;
        src.useVertexUv = useVertexUv;
#ifdef __vita__
        MES_Start(MES_DES_TRIANGLES);
        CAL_Triangles((tGdi_TexturedVertex*)out, triangleChunks, &src);
        if (steps)
        {
            tGdi_TexturedVertex* const between = (tGdi_TexturedVertex*)out + 3 * triangleNum;

            CAL_Triangles(between, triangleChunks, &src);
            for (i = 0; i < 3 * triangleNum; i++)
            {
                const tGeoTriangleChunkElem* const t = &triangleChunks->triangleChunkElems[i / 3];
                const int v = i % 3 == 0 ? t->v1 : i % 3 == 1 ? t->v2 : t->v3;

                between[i].pos.x = verticesIN[v].x + steps[v][0];
                between[i].pos.y = verticesIN[v].y + steps[v][1];
            }
            pf_draw_between = 3 * triangleNum;
        }
        else if (poseWas)
        {
            tGdi_TexturedVertex* const between = (tGdi_TexturedVertex*)out + 3 * triangleNum;

            CAL_Triangles(between, triangleChunks, &src);
            for (i = 0; i < 3 * triangleNum; i++)
            {
                const tGeoTriangleChunkElem* const t = &triangleChunks->triangleChunkElems[i / 3];
                const int v = i % 3 == 0 ? t->v1 : i % 3 == 1 ? t->v2 : t->v3;

                between[i].pos.x = 0.5f * (poseNow[v].x + poseWas[v].x);
                between[i].pos.y = 0.5f * (poseNow[v].y + poseWas[v].y);
                between[i].pos.z = 0.5f * (poseNow[v].z + poseWas[v].z);
            }
            pf_draw_between = 3 * triangleNum;
        }
        MES_Stop(MES_DES_TRIANGLES); MES_Nb(NB_DES_T, 1); MES_Nb(NB_DES_TT, triangleNum);
#else
        GVX_BuildTriangles((tGdi_TexturedVertex*)out, triangleChunks, &src);
#endif

        MES_Start(MES_DES_ENVOI_T);
        D3D_FillCurrentVBO(0);
#ifdef __vita__
        pf_draw_who = !pf_menu && !(GFX_gpst_Geo && verticesIN == GFX_gpst_Geo->vertices) ? gpst_DX_stDD->currTargetGao : NULL;
        D3D_l_MarkReflection();
#endif
        D3DRenderParams.d3dDev->lpVtbl->DrawPrimitive(D3DRenderParams.d3dDev, 4, 0, triangleNum);
#ifdef __vita__
        pf_draw_between = 0;
#endif
        if (GDI_gi_TextureUVMode != 5
            && GDI_gi_TextureUVMode != 4
            && !D3DRenderParams.renderTargetBackup
            && D3D_L_NEEDS_REFLECTION()
            && D3D_setWaterRenderParamsIfWaterRenderingIsActive())
        {
            D3DRenderParams.d3dDev->lpVtbl->DrawPrimitive(D3DRenderParams.d3dDev, 4, 0, triangleNum);
            D3D_RestoreRenderParamsAfterWaterRendering();
            D3D_L_REFLECTION_DRAWN();
        }
#ifdef __vita__
        pf_draw_who = NULL;
#endif
        MES_Stop(MES_DES_ENVOI_T);
        if (GDI_gi_TextureUVMode == 2)
        {
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg1, 2, savedArg1);
            D3D_StageStateSet(0, &textureStageTypeConfig[0].d3d_colorarg2, 3, savedArg2);
        }
        return 0;
    }
    MES_Start(MES_DES_SOMMETS);
    if (verticesIN == geogro->vertices)
    {
        D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 0, geogro->vertexBuffer, 0, 12);
    }
    else
    {
        if (D3DRenderParams.currTargetGao != gpst_DX_stDD->currTargetGao)
        {
#ifdef __vita__
            const int room = COL_Pose(gpst_DX_stDD->currTargetGao, geogro, verticesIN, &poseNow, &poseWas) ? 2 * vertexNum : vertexNum;

            d3d_poseVertices = room - vertexNum;
#else
            const int room = vertexNum;
#endif
            if ((unsigned int)(D3DRenderParams.prevVertexElemIdx2 + room) <= 0xFFFF)
            {
                start = D3DRenderParams.prevVertexElemIdx2;
                D3DRenderParams.startVertexElemIdx2 = D3DRenderParams.prevVertexElemIdx2;
                D3DRenderParams.prevVertexElemIdx2 += room;
                lockFlags = 4096;
            }
            else
            {
                start = 0;
                D3DRenderParams.startVertexElemIdx2 = 0;
                D3DRenderParams.prevVertexElemIdx2 = room;
                lockFlags = 0x2000;
            }
            D3DRenderParams.currTargetGao = gpst_DX_stDD->currTargetGao;
            D3DRenderParams.d3dXYZVB->lpVtbl->Lock(
                D3DRenderParams.d3dXYZVB,
                start * D3DRenderParams.stride2,
                D3DRenderParams.stride2 * room,
                &locked,
                lockFlags | D3DLOCK_STRAIGHT);
#ifdef __vita__
            /* as for the colours: 0x2000 goes through a copy */
            if (poseWas)
                COL_PoseVectors(geogro, poseNow, poseWas, locked, lockFlags == 4096);
            else if (lockFlags != 4096 || !COL_Vectors(geogro, verticesIN, locked))
#endif
            D3D_l_CopyVectors((Vec3*)locked, verticesIN, geogro);
            D3DRenderParams.d3dXYZVB->lpVtbl->Unlock(D3DRenderParams.d3dXYZVB);
        }
        D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(
            D3DRenderParams.d3dDev,
            0,
            D3DRenderParams.d3dXYZVB,
            D3DRenderParams.startVertexElemIdx2 * D3DRenderParams.stride2,
            D3DRenderParams.stride2);
    }
    MES_Stop(MES_DES_SOMMETS);
    MES_Start(MES_DES_COULEURS);
    bb = gpst_DX_stDD->bigBuffer;
    mask = bb->colorMask;
    colors = bb->vertexColorArray;
    solid = bb->solidVertexColor;
    alpha = D3DRenderParams.colorMaskAlpha;
    if (D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 != gpst_DX_stDD->currTargetGao
        || D3DRenderParams.vertexColorArray != colors
        || D3DRenderParams.colorMask != mask
        || D3DRenderParams.colorMaskAlpha2 != D3DRenderParams.colorMaskAlpha
        || D3DRenderParams.solidVertexColor != solid)
    {
#ifdef __vita__
        int set = -1;

        if (D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 != gpst_DX_stDD->currTargetGao || !VIT_gi_Ab)
            D3D_ColorsChanged();
        else
            set = D3D_l_Set(geogro, colors, mask, alpha, solid);
        if (set >= 0)
        {
            D3DRenderParams.startVertexElemIdx = d3d_set[set].start;
            D3DRenderParams.colorMaskAlpha2 = D3DRenderParams.colorMaskAlpha;
            D3DRenderParams.vertexColorArray = colors;
            D3DRenderParams.colorMask = mask;
            D3DRenderParams.solidVertexColor = solid;
#ifdef COULEURS_VERIFIE
            D3D_l_CheckSet(geogro, colors, mask, alpha, solid, d3d_set[set].start, vertexNum);
#endif
            goto written;
        }
#endif
        if ((unsigned int)(D3DRenderParams.prevVertexElemIdx + vertexNum) <= 0x3FFFF)
        {
            D3DRenderParams.startVertexElemIdx = D3DRenderParams.prevVertexElemIdx;
            D3DRenderParams.prevVertexElemIdx += vertexNum;
            lockFlags = 4096;
        }
        else
        {
            D3DRenderParams.startVertexElemIdx = 0;
            D3DRenderParams.prevVertexElemIdx = vertexNum;
            lockFlags = 0x2000;
#ifdef __vita__
            d3d_setNum = 0;
#endif
        }
#ifdef __vita__
        D3D_l_KeepSet(geogro, colors, mask, alpha, solid, D3DRenderParams.startVertexElemIdx);
#endif
        D3DRenderParams.colorMaskAlpha2 = D3DRenderParams.colorMaskAlpha;
        D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle2 = gpst_DX_stDD->currTargetGao;
        D3DRenderParams.vertexColorArray = colors;
        D3DRenderParams.colorMask = mask;
        D3DRenderParams.solidVertexColor = solid;
        D3DRenderParams.d3dColorsVB->lpVtbl->Lock(D3DRenderParams.d3dColorsVB, D3DRenderParams.startVertexElemIdx * D3DRenderParams.stride, D3DRenderParams.stride * vertexNum, (void**)&lockedColors, lockFlags | D3DLOCK_STRAIGHT);

        /*
        if (gpst_DX_stDD->currTargetGao == (tGameObjectMain*)AI_ul_RealResolveOneRefObject(0x620031d4)) {
            v10 = gpst_DX_stDD->RLIPtr;
            //OutputDebugStringA("itt\n");
            //((tGameObjectVisualObject*)(gpst_DX_stDD->currTargetGao->basic->actorObjectOrVisualObject))->RLIVertexColors
            int iii;
            //if (v10) v10 = ((tGameObjectVisualObject*)(gpst_DX_stDD->currTargetGao->basic->actorObjectOrVisualObject))->RLIVertexColors + 1;
            //DBG_OutputDebugString("buf: %p\n", v10);
            if (v10) {
                DBG_OutputDebugString("buf: ");
                for (iii = 0; iii < v4->vertexNum; iii++) {
                    DBG_OutputDebugString("%x ", v10[iii]);
                }
                DBG_OutputDebugString("\n\n");
            }
        }
        */

#ifdef __vita__
        /* 0x2000 goes through a copy, made over at the unlock: it has to be written by then */
        if (lockFlags == 4096 && COL_Post(geogro, colors, mask, alpha, solid, lockedColors, vertexNum))
            goto posted;
        if (colors == (int*)bb->data3FinalColorWithShadow)
            COL_Need();
#endif
        if (colors)
        {
#ifdef __vita__
            i = geogro->vertexNum;
            CAL_DeviceColors(lockedColors, colors, mask, alpha, i);
            MES_Nb(NB_DES_C, i);
#else
            for (i = 0; i < geogro->vertexNum; i++)
            {
                unsigned int packed = mask ^ (alpha | colors[i]);
                lockedColors[i] = packed & 0xFF00FF00 | ((uint8_t)packed << 16) | ((packed >> 16) & 0xff);
            }
#endif
            for (; i < (unsigned int)vertexNum; i++)
            {
                unsigned int packed = mask ^ (alpha | colors[geogro->splitFrom[i - geogro->vertexNum]]);
                lockedColors[i] = packed & 0xFF00FF00 | ((uint8_t)packed << 16) | ((packed >> 16) & 0xff);
            }
        }
        else if (vertexNum)
        {
            const unsigned int one = GVX_ui_SolidColor(mask, alpha, gpst_DX_stDD->bigBuffer->solidVertexColor);

            for (i = 0; i < (((4 * vertexNum - 1) >> 2) + 1); i++)
                lockedColors[i] = one;
        }
#ifdef __vita__
posted:
#endif
        D3DRenderParams.d3dColorsVB->lpVtbl->Unlock(D3DRenderParams.d3dColorsVB);
#ifdef __vita__
written:;
#endif
    }
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(
        D3DRenderParams.d3dDev,
        1,
        D3DRenderParams.d3dColorsVB,
        D3DRenderParams.startVertexElemIdx * D3DRenderParams.stride,
        D3DRenderParams.stride);
    MES_Stop(MES_DES_COULEURS);
    MES_Start(MES_DES_ENVOI_I);
    if (GDI_gi_TextureUVMode == 2)
    {
        if (verticesIN == geogro->vertices)
        {
            D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 2, geogro->vertexBuffer2, 0, 12);
        }
        else
        {
            if (D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle != gpst_DX_stDD->currTargetGao)
            {
                if ((unsigned int)(D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle + vertexNum) <= 0xFFFF)
                {
                    start = D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle;
                    D3DRenderParams.currVertexStartOffset = D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle;
                    D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle += vertexNum;
                    lockFlags = 4096;
                }
                else
                {
                    start = 0;
                    D3DRenderParams.currVertexStartOffset = 0;
                    D3DRenderParams.sumVertexNumInDrawElementIndexedTriangle = vertexNum;
                    lockFlags = 8192;
                }
                D3DRenderParams.currTargetGaoInDrawElementIndexedTriangle = gpst_DX_stDD->currTargetGao;
                D3DRenderParams.d3dNormalsBuffer->lpVtbl->Lock(D3DRenderParams.d3dNormalsBuffer, start * D3DRenderParams.d3dStride, D3DRenderParams.d3dStride * vertexNum, &locked, lockFlags);
                D3D_l_CopyVectors((Vec3*)locked, geogro->normals, geogro);
                D3DRenderParams.d3dNormalsBuffer->lpVtbl->Unlock(D3DRenderParams.d3dNormalsBuffer);
            }
            D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(
                D3DRenderParams.d3dDev,
                2,
                D3DRenderParams.d3dNormalsBuffer,
                D3DRenderParams.currVertexStartOffset * D3DRenderParams.d3dStride,
                D3DRenderParams.d3dStride);
        }
        D3DRenderParams.d3dDev->lpVtbl->SetVertexDeclaration(
            D3DRenderParams.d3dDev,
            D3DRenderParams.d3dVertexDeclaration);
    }
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 3, 0, 0, 0);
    D3DRenderParams.d3dDev->lpVtbl->SetIndices(D3DRenderParams.d3dDev, geogro->indexBuffer);
#ifdef __vita__
    D3D_l_MarkReflection();
    pf_draw_between = verticesIN != geogro->vertices ? d3d_poseVertices : 0;
#endif
    D3D_DrawIndexedStreams(geogro, block, UVs != NULL || GDI_gi_TextureUVMode == 2);
    if (GDI_gi_TextureUVMode != 5 && GDI_gi_TextureUVMode != 4
        && !D3DRenderParams.renderTargetBackup
        && D3D_L_NEEDS_REFLECTION()
        && D3D_setWaterRenderParamsIfWaterRenderingIsActive())
    {
        D3D_DrawIndexedStreams(geogro, block, UVs != NULL || GDI_gi_TextureUVMode == 2);
        D3D_RestoreRenderParamsAfterWaterRendering();
        D3D_L_REFLECTION_DRAWN();
    }
#ifdef __vita__
    pf_draw_between = 0;
#endif
    MES_Stop(MES_DES_ENVOI_I); MES_Nb(NB_DES_I, 1); MES_Nb(NB_DES_FLUX, block->streamsNum);
#ifndef __vita__    /* every draw sets the streams it reads, so the last ones may stay */
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 0, 0, 0, 0);
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 1, 0, 0, 0);
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 2, 0, 0, 0);
    D3DRenderParams.d3dDev->lpVtbl->SetStreamSource(D3DRenderParams.d3dDev, 3, 0, 0, 0);
#endif
    return 0;
}

void D3D_SetRenderTargetAndBackupPreviousSDW(int textureID, int clear)
{
    D3D_ResetNow();
    IDirect3DSurface9* shadowTexSurface;
    D3DVIEWPORT9 viewPort = {
        .X = 1, 
        .Y = 1, 
        .Width = 126, 
        .Height = 126, 
        .MinZ = 0.0f, 
        .MaxZ = 1.0f
    };

    if (textureID == -1)
    {
        if (D3DRenderParams.renderTargetBackup)
        {
            D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, D3DRenderParams.renderTargetBackup);
            D3DRenderParams.renderTargetBackup->lpVtbl->Release(D3DRenderParams.renderTargetBackup);
            D3DRenderParams.renderTargetBackup = NULL;
            memcpy(&d3dProjectionMtx, &(D3DRenderParams.projectionMatrixBackup), sizeof(d3dProjectionMtx));
            D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_PROJECTION, &(D3DRenderParams.projectionMatrixBackup));
            D3DRenderParams.d3dDev->lpVtbl->SetViewport(D3DRenderParams.d3dDev, &(D3DRenderParams.pViewPort));
        }
    }
    else if (!D3DRenderParams.renderTargetBackup)
    {
        D3DRenderParams.d3dDev->lpVtbl->GetRenderTarget(D3DRenderParams.d3dDev, 0, &(D3DRenderParams.renderTargetBackup));
        D3DRenderParams.d3dDev->lpVtbl->GetViewport(D3DRenderParams.d3dDev, &(D3DRenderParams.pViewPort));
        D3DRenderParams.d3dShadowTextures[textureID]->lpVtbl->GetSurfaceLevel(D3DRenderParams.d3dShadowTextures[textureID], 0, &shadowTexSurface);
        D3DRenderParams.d3dDev->lpVtbl->SetRenderTarget(D3DRenderParams.d3dDev, 0, shadowTexSurface);
        shadowTexSurface->lpVtbl->Release(shadowTexSurface);
        
        if (clear)
            D3DRenderParams.d3dDev->lpVtbl->Clear(D3DRenderParams.d3dDev, 0, 0, 1, 0, 1.0f, 0);
        
        D3DRenderParams.d3dDev->lpVtbl->SetViewport(D3DRenderParams.d3dDev, &viewPort);
    }
}

/* How far the shadow about to be drawn was from here half a frame ago, in its
   texture's coordinates: for the picture drawn between two of the game's. */
void D3D_SetShadowStep(float u, float v)
{
#ifdef __vita__
    static D3DMATRIX step;
    float* const     to = (float*)&step;

    if (!D3DRenderParams.d3dDev || (to[0] == u && to[1] == v))
        return;
    to[0] = u;
    to[1] = v;
    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, (D3DTRANSFORMSTATETYPE)510, &step);
#else
    (void)u;
    (void)v;
#endif
}

void D3D_SetViewMatrix_SDW(Mtx4x4* mtx, float* unkVals)
{
    D3DMATRIX identityMtx = { ._11 = 1.0f, ._12 = 0.0f, ._13 = 0.0f, ._14 = 0.0f,
                              ._21 = 0.0f, ._22 = 1.0f, ._23 = 0.0f, ._24 = 0.0f,
                              ._31 = 0.0f, ._32 = 0.0f, ._33 = 1.0f, ._34 = 0.0f,
                              ._41 = 0.0f, ._42 = 0.0f, ._43 = 0.0f, ._44 = 1.0f
                            };

    memcpy(&(D3DRenderParams.projectionMatrixBackup), &d3dProjectionMtx, sizeof(D3DRenderParams.projectionMatrixBackup));
    memcpy(&d3dTransformMatrix2, &identityMtx, sizeof(d3dTransformMatrix2));

    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_WORLD, &identityMtx);
    memcpy(&d3dProjectionMtx, &identityMtx, sizeof(d3dProjectionMtx));

    D3DRenderParams.d3dDev->lpVtbl->SetTransform(D3DRenderParams.d3dDev, D3DTS_PROJECTION, &identityMtx);
    D3D_SetViewMatrix(mtx);
}

void D3D_Texture_Unload(struct sGdi_DisplayData* dd, struct sEngPaletteElem* palette, int idx) {
}

int D3D_l_ReadaptDisplay(HWND hwnd, struct sGdi_DisplayData* gdd) {
    D3D_ResetNow();
    return 0;
}

int  D3D_Set_Texture_Palette(struct sGdi_DisplayData* dd, struct sEngTexListElemStruct* tle, struct sEngTexIntermediateStruct* inter, int idx) {
    return 0;
}

void D3D_SetTextureTarget(struct sGdi_DisplayData* dd, int target, int width, int height) {
}

/* The window, its procedure and the message loop used to be here --
   six functions, none of them this renderer's business and all of them
   Windows'. They are platform.c now, where the other renderer can
   share them and where the window is SDL's. */

void D3D_SaveScreenshot(void)
{
    D3D_ResetNow();
    IDirect3DSurface9* target;
    IDirect3DSurface9* copy;
    D3DSURFACE_DESC desc;
    D3DLOCKED_RECT locked;
    char path[512];

    if (!D3DRenderParams.d3dDev)
        return;
    if (D3DRenderParams.d3dNeedToCallEndScene)
    {
        D3DRenderParams.d3dDev->lpVtbl->EndScene(D3DRenderParams.d3dDev);
        D3DRenderParams.d3dNeedToCallEndScene = 0;
    }
    target = NULL;
    if (D3DRenderParams.d3dDev->lpVtbl->GetRenderTarget(D3DRenderParams.d3dDev, 0, &target) < 0 || !target)
        return;
    target->lpVtbl->GetDesc(target, &desc);
    if (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8)
    {
        GDI_OutputDebugString("screenshot: back buffer format %d is not 32 bit\n", (int)desc.Format);
        target->lpVtbl->Release(target);
        return;
    }
    copy = NULL;
    if (D3DRenderParams.d3dDev->lpVtbl->CreateOffscreenPlainSurface(D3DRenderParams.d3dDev,
            desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, 0) < 0 || !copy)
    {
        target->lpVtbl->Release(target);
        return;
    }
    if (D3DRenderParams.d3dDev->lpVtbl->GetRenderTargetData(D3DRenderParams.d3dDev, target, copy) < 0
        || copy->lpVtbl->LockRect(copy, &locked, NULL, D3DLOCK_READONLY) < 0)
    {
        GDI_OutputDebugString("screenshot: could not read the back buffer\n");
        copy->lpVtbl->Release(copy);
        target->lpVtbl->Release(target);
        return;
    }
    /* Where it goes is the path module's rule, not this renderer's:
       the other renderer takes screenshots too and the player wants
       them in one place. */
    if (!DPT_b_ScreenshotPath(path, sizeof(path)))
    {
        GDI_OutputDebugString("screenshot: nowhere to put it\n");
        copy->lpVtbl->UnlockRect(copy);
        copy->lpVtbl->Release(copy);
        target->lpVtbl->Release(target);
        return;
    }
    if (PNG_i_WriteBgra(path, (const unsigned char*)locked.pBits,
                        locked.Pitch, (int)desc.Width, (int)desc.Height, 0))
        GDI_OutputDebugString("screenshot: %s\n", path);
    else
        GDI_OutputDebugString("screenshot: could not write %s\n", path);
    copy->lpVtbl->UnlockRect(copy);
    copy->lpVtbl->Release(copy);
    target->lpVtbl->Release(target);
}
