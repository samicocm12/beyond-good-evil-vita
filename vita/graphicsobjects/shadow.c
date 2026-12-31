#include "../memory.h"
#include "../dbg.h"
#include "gro_common.h"
#include "../modifiers/shadowmodifier.h"
#include "shadow.h"
#include "../equipe.h"
#ifdef __vita__
#include "../vita/calculs.h"
#include "../vita/ombres.h"
#include <arm_neon.h>
#include <math.h>
#include "../modifiers.h"
#include "../couleurs.h"
#include "../mesure.h"
#endif

float SDW_RDR_XS = 64.0f;
float SDW_RDR_YS = 64.0f;
int SDW_RDR_SHIFT = 2;
int SDW_RDR_SHIFTY = 2;
int SDW_RDR_AND = 3;

tShadowStruct* SDW_Create()
{
    tShadowStruct* ses = (tShadowStruct*)MEM_p_Alloc(sizeof(tShadowStruct));

    ses->maxShadowNum = 32;
    ses->actShadowNum = 0;
    ses->shadowElems = (tShadowElemStruct*)MEM_p_Alloc(ses->maxShadowNum * sizeof(tShadowElemStruct));

    memset(ses->shadowElems, 0, ses->maxShadowNum * sizeof(tShadowElemStruct));

    return ses;
}

int SDW_DispatchTextures()
{
    int shiftNum;
    int shiftNumY;
    float xs;
    float ys;    
    unsigned int i;

    if (!SDW_TextNum) return 0;

    SDW_RDR_XS = 256.0f;
    SDW_RDR_YS = 128.0f;
    SDW_RDR_SHIFT = 0;
    SDW_RDR_SHIFTY = 0;

    shiftNum = SDW_RDR_SHIFT;
    shiftNumY = SDW_RDR_SHIFTY;
    xs = SDW_RDR_XS;
    ys = SDW_RDR_YS;

    if (SDW_TextNum == 1)
    {
        SDW_RDR_AND = 0;
        return SDW_TextNum;
    }

    for (i = SDW_TextNum - 1; i > 0; ) {
        i >>= 1;
        shiftNum++;
        xs *= 0.5f;

        if (!i) break;
        
        shiftNumY++;
        i >>= 1;
        ys *= 0.5f;
        
        if (!i) break;
    }

    SDW_RDR_YS = ys;
    SDW_RDR_XS = xs;
    SDW_RDR_SHIFTY = shiftNumY;
    SDW_RDR_SHIFT = shiftNum;
    SDW_RDR_AND = (1 << shiftNum) - 1;

    return SDW_RDR_AND;
}

void SDW_AddAShadow(struct sShadowElemStruct* ses)
{
    if (!gpst_DX_stDD->shadowStruct)
        gpst_DX_stDD->shadowStruct = SDW_Create();

    if (gpst_DX_stDD->shadowStruct->actShadowNum == gpst_DX_stDD->shadowStruct->maxShadowNum)
    {
        gpst_DX_stDD->shadowStruct->shadowElems = (tShadowElemStruct*)MEM_p_Realloc(gpst_DX_stDD->shadowStruct->shadowElems, 
                                                                                    sizeof(tShadowElemStruct) * (gpst_DX_stDD->shadowStruct->maxShadowNum + 32));
        gpst_DX_stDD->shadowStruct->maxShadowNum += 32;
        memset(&gpst_DX_stDD->shadowStruct->shadowElems[gpst_DX_stDD->shadowStruct->actShadowNum], 0, sizeof(tShadowElemStruct) * 32); // 3712/4/29 = 32
    }
    if ((ses->shadowMdfPtr->flags & 8) != 0)
    {
        ses->sdwTexElemNum = SDW_TextNum | 0x80000000;
        SDW_TextNum++;
        SDW_DispatchTextures();
    }
    memcpy(&gpst_DX_stDD->shadowStruct->shadowElems[gpst_DX_stDD->shadowStruct->actShadowNum++], ses, sizeof(gpst_DX_stDD->shadowStruct->shadowElems[gpst_DX_stDD->shadowStruct->actShadowNum++]));
}

void SDW_Clear()
{
    if (gpst_DX_stDD && gpst_DX_stDD->shadowStruct)
            gpst_DX_stDD->shadowStruct->actShadowNum = 0;
}

BOOL SDW_GET_SF(tGameObjectMain* gao, tGameObjectMain* gaoToBeCheckedAsParent)
{
    int flags;

    while (1)
    {
        flags = gao ? gao->flags : 0;
        if ((flags & 0x400000) == 0)
            break;
        if (!gao->basic)
            break;
        if (!gao->basic->mtx)
            break;
        if (!gao->basic->mtx->refGao2)
            break;
        if (gaoToBeCheckedAsParent == gao)
            return 1;
        gao = gao->basic->mtx->refGao2;
    }
    return gao == gaoToBeCheckedAsParent;
}

void SDW_Destroy()
{
    tShadowStruct* shadow;

    if (!gpst_DX_stDD)
        return;

    SDW_Clear();
    shadow = gpst_DX_stDD->shadowStruct;
    if (shadow)
    {
        MEM_Free(shadow->shadowElems);
        MEM_Free(shadow);
        gpst_DX_stDD->shadowStruct = NULL;
    }
}

uint32_t COLOR_ShadowColorMultiply(uint32_t color, float mult)
{
    unsigned int ret = 0;
    float test;

    /* in single precision: 0.98000002f and 0.02f are the last floats below
       the doubles that stood here, so the answers are the same */
    if (mult >= 1.0f)
        return color | 0x2000000;
    if (mult > 0.98000002f)
        return color | 0x1000000;
    if (mult <= 0.02f)
        return 0x1000000;

    test = mult + 49152.0f; // 32768.0 + 16384.0
    if (((*(uint8_t*)(&test)) & 0x80) != 0)
        ret = ((unsigned int)color >> 1) & 0x7F7F7F7F;
    if (((*(uint8_t *)(&test)) & 0x40) != 0)
        ret += ((unsigned int)color >> 2) & 0x3F3F3F3F;
    if (((*(uint8_t*)(&test)) & 0x20) != 0)
        ret += ((unsigned int)color >> 3) & 0x1F1F1F1F;
    if (((*(uint8_t*)(&test)) & 0x10) != 0)
        ret += ((unsigned int)color >> 4) & 0xF0F0F0F;
    if (((*(uint8_t*)(&test)) & 8) != 0)
        ret += ((unsigned int)color >> 5) & 0x7070707;
    if (((*(uint8_t*)(&test)) & 4) != 0)
        ret += ((unsigned int)color >> 6) & 0x3030303;
    if (((*(uint8_t*)(&test)) & 2) != 0)
        ret += ((unsigned int)color >> 7) & 0x1010101;
    
    ret |= 0x1000000;
    return ret;
}

/* Where each vertex falls in the shadow's texture and how dark it gets:
   nothing here depends on another vertex, so the team shares it. */
typedef struct
{
    const Vec3* vertices;
    const Vec3* normals;    /* only when the shadow fades with the slope */
    tGeoUVElem* uvs;
    float* colors;
    Vec3 U, V, Z, dist, shadow;
    unsigned int baseColor;
} tSdwLoop;

#ifdef __vita__
static unsigned char sdw_codes[10000];      /* as many as the big buffer has colours */

static void SDW_l_ProjectBody(void* arg, int first, int end)
{
    CAL_Shadow(arg, first, end);
}
#else
static void SDW_l_ProjectBody(void* arg, int first, int end)
{
    const tSdwLoop loop = *(const tSdwLoop*)arg;
    int i;

    for (i = first; i < end; i++)
    {
        const Vec3 at = loop.vertices[i];
        float color;

        loop.uvs[i].u = at.z * loop.U.z + loop.U.x * at.x + loop.U.y * at.y + loop.dist.x;
        loop.uvs[i].v = at.z * loop.V.z + loop.V.x * at.x + loop.V.y * at.y + loop.dist.y;
        color = at.z * loop.Z.z + loop.Z.x * at.x + loop.Z.y * at.y - loop.dist.z;
        if (loop.normals)
        {
            const float dp = MATH_DotProduct(&loop.normals[i], &loop.shadow);

            if (dp <= 0.0f)
                color = 0.0f;
            else if (color < 1.0f)
                color = (1.0f - (1.0f - dp) * (1.0f - dp)) * color;
        }
        loop.colors[i] = color;
        if (((int*)loop.colors)[i])
            ((int*)loop.colors)[i] = COLOR_ShadowColorMultiply(loop.baseColor, color);
    }
}
#endif

#ifdef __vita__
extern void D3D_SetShadowStep(float u, float v);
extern void D3D_ShadowFog(int on);

/* Where each shadow was on each object that takes it, the frame before: with
   60 pictures shown for the game's 30, the shadow is drawn half way too, or it
   shakes under what casts it. Along the object's own axes, so that what the
   object itself does (a boat, a lift) does not count. */
typedef struct
{
    const void*  taker;
    const void*  shadow;
    unsigned int frame;
    int          known;     /* before is the frame before's */
    Vec3         now, before;
} tSdwPlace;

static tSdwPlace    sdw_places[512];
static unsigned int sdw_frame;

static void SDW_l_Step(const tShadowElemStruct* sdes, int drawn)
{
    const Mtx4x4* const m = gpst_DX_stDD->currTargetGao->matrices;
    const void* const   taker = gpst_DX_stDD->currTargetGao;
    const void* const   shadow = sdes->shadowMdfPtr;
    tSdwPlace* const    p = &sdw_places[((size_t)taker / 16 * 31 + (size_t)shadow / 16) % 512];
    const float         x = sdes->centerPosInWorldSpace.x - m->Pos.x;
    const float         y = sdes->centerPosInWorldSpace.y - m->Pos.y;
    const float         z = sdes->centerPosInWorldSpace.z - m->Pos.z;
    float               a, b, c, dx, dy, dz, u, v;

    if (p->taker != taker || p->shadow != shadow || p->frame != sdw_frame)
    {
        p->known = p->taker == taker && p->shadow == shadow && p->frame + 1 == sdw_frame;
        p->before = p->now;
        p->taker = taker;
        p->shadow = shadow;
        p->frame = sdw_frame;
        p->now.x = m->v1.x * x + m->v1.y * y + m->v1.z * z;
        p->now.y = m->v2.x * x + m->v2.y * y + m->v2.z * z;
        p->now.z = m->v3.x * x + m->v3.y * y + m->v3.z * z;
    }
    if (!drawn)
        return;
    if (!p->known)
    {
        D3D_SetShadowStep(0.0f, 0.0f);
        return;
    }
    a = 0.5f * (p->now.x - p->before.x);
    b = 0.5f * (p->now.y - p->before.y);
    c = 0.5f * (p->now.z - p->before.z);
    dx = m->v1.x * a + m->v2.x * b + m->v3.x * c;
    dy = m->v1.y * a + m->v2.y * b + m->v3.y * c;
    dz = m->v1.z * a + m->v2.z * b + m->v3.z * c;
    u = (sdes->UVectorInWorldSpace.x * dx + sdes->UVectorInWorldSpace.y * dy + sdes->UVectorInWorldSpace.z * dz) * sdes->coefficients.x;
    v = (sdes->VVectorInWorldSpace.x * dx + sdes->VVectorInWorldSpace.y * dy + sdes->VVectorInWorldSpace.z * dz) * sdes->coefficients.y;
    /* further than half its own size: it was put there, it did not go there */
    if (!(u > -0.5f && u < 0.5f && v > -0.5f && v < 0.5f))
        u = v = 0.0f;
    D3D_SetShadowStep(u, v);
}
#endif

/* Where the shadow lies, along the axes of the object being drawn. */
static void SDW_l_Place(const tShadowElemStruct* sdes, Vec3* UVect, Vec3* VVect, Vec3* ZVect, Vec3* shadowVect, Vec3* dist)
{
    Mtx4x4 gaoMtxInv;
    Vec3 gaoShadowDist;

    MATH_SubstractVec(&gaoShadowDist, &gpst_DX_stDD->currTargetGao->matrices->Pos, &sdes->centerPosInWorldSpace);

    dist->x = (float)((sdes->UVectorInWorldSpace.z * gaoShadowDist.z + sdes->UVectorInWorldSpace.y * gaoShadowDist.y + gaoShadowDist.x * sdes->UVectorInWorldSpace.x) * sdes->coefficients.x);
    dist->y = (float)((sdes->VVectorInWorldSpace.z * gaoShadowDist.z + sdes->VVectorInWorldSpace.y * gaoShadowDist.y + gaoShadowDist.x * sdes->VVectorInWorldSpace.x) * sdes->coefficients.y);
    dist->z = (float)((sdes->ZVectorInWorldSpace.z * gaoShadowDist.z + sdes->ZVectorInWorldSpace.y * gaoShadowDist.y + gaoShadowDist.x * sdes->ZVectorInWorldSpace.x) * sdes->coefficients.z);

    MATH_InvertMatrix(&gaoMtxInv, gpst_DX_stDD->currTargetGao->matrices);

    if ((gaoMtxInv.mtxflag & 8) != 0)
    {
         gaoMtxInv._m14 = MATH_GetInverse(gaoMtxInv._m14);
         gaoMtxInv._m24 = MATH_GetInverse(gaoMtxInv._m24);         
         gaoMtxInv._m34 = MATH_GetInverse(gaoMtxInv._m34);
    }

    MATH_TransformVector(UVect, &gaoMtxInv, &sdes->UVectorInWorldSpace);
    MATH_TransformVector(VVect, &gaoMtxInv, &sdes->VVectorInWorldSpace);
    MATH_TransformVector(ZVect, &gaoMtxInv, &sdes->ZVectorInWorldSpace);
    MATH_TransformVector(shadowVect, &gaoMtxInv, &sdes->shadowVectorInWorldSpace);
    MATH_NormalizeEqualVector(shadowVect);    
    MATH_VecMultScalar(UVect, UVect, sdes->coefficients.x);
    MATH_VecMultScalar(VVect, VVect, sdes->coefficients.y);
    MATH_VecMultScalar(ZVect, ZVect, -sdes->coefficients.z);
    dist->x = dist->x + 0.5f;
    dist->y = dist->y + 0.5f;
    dist->z = dist->z - 1.0f;
}

#ifdef __vita__
#define SDW_AT_ONCE 340     /* fewer, larger draws */
extern int VIT_gi_Ab;
void SPG_Modifier_Unapply(tModifier* mdf, tGEOGRO* geogro);

#ifdef OMBRES_VERIFIE
/* Check build: what was drawn of each shadow, against every vertex and every triangle gone through as before. */
static unsigned short sdw_drawn[3 * 30000];
static unsigned int sdw_drawnNum;

static void SDW_l_Checked(const tGeoTriangleChunks* tco)
{
    unsigned int i;

    for (i = 0; i < tco->triangleNum && sdw_drawnNum < 30000; i++, sdw_drawnNum++)
        memcpy(&sdw_drawn[3 * sdw_drawnNum], &tco->triangleChunkElems[i].v1, 6);
}

static void SDW_l_Check(const tGEOGRO* geogro, const tCal_Shadow* loop, int byLots)
{
    static tGeoUVElem uvs[10000];
    static float colors[10000];
    static unsigned char codes[10000];
    static unsigned int shadows, lots, kept, wrong;
    tCal_Shadow whole = *loop;
    unsigned int i, j, k, at = 0, bad = 0;

    whole.uvs = uvs; whole.colors = colors; whole.codes = codes;
    CAL_Shadow(&whole, 0, geogro->vertexNum);
    for (i = 0; i < geogro->triangleChunkCount; i++)
        for (j = 0; j < geogro->triangleChunks[i].triangleNum; j++)
        {
            const uint16_t* const v = &geogro->triangleChunks[i].triangleChunkElems[j].v1;

            if ((codes[v[0]] | codes[v[1]] | codes[v[2]]) != CAL_SHADOW_ALL)
                continue;
            if (at < sdw_drawnNum && !memcmp(&sdw_drawn[3 * at], v, 6))
                for (k = 0; k < 3; k++)
                    bad |= memcmp(&uvs[v[k]], &loop->uvs[v[k]], sizeof(*uvs)) || memcmp(&colors[v[k]], &loop->colors[v[k]], sizeof(*colors));
            else
                bad = 1;
            at++;
        }
    if (at != sdw_drawnNum)
        bad = 1;
    if (bad && wrong++ < 30)
        DBG_OutputDebugString("OMBRES difference: objet %p, %u triangles au lieu de %u, %s\n", (void*)geogro, sdw_drawnNum, at, byLots ? "d'un coup" : "ancien");
    kept += at; lots += byLots != 0; sdw_drawnNum = 0;
    if (++shadows % 20000 == 1)
        DBG_OutputDebugString("OMBRES %u ombres comparees dont %u d'un coup, %u triangles dessines, %u differences\n", shadows, lots, kept, wrong);
}
#else
#define SDW_l_Checked(tco) ((void)0)
#endif

/* The sprites that grow on an object are made after its shadows, and take the colours the last one left on every vertex. */
static int SDW_l_ColoursReadAfter(const tGameObjectMain* gao)
{
    const tModifier* mdf;

    if (gao->extended)
        for (mdf = gao->extended->mdf; mdf; mdf = mdf->nextElem)
            if (mdf->modifierIntf->UnApply == (void (*)(struct sModifier*, void*))SPG_Modifier_Unapply)
                return 1;
    return 0;
}

/* The triangles that lie in the shadow, from what CAL_Shadow noted of each vertex. */
static void SDW_l_Keep(tGeoTriangleChunks* tco, const tGeoTriangleChunkElem* elem, unsigned int num, int vertexNum)
{
    const tGeoTriangleChunkElem* const end = elem + num;

    for (; elem < end; elem++)
        if ((sdw_codes[elem->v1] | sdw_codes[elem->v2] | sdw_codes[elem->v3]) == CAL_SHADOW_ALL)
        {
            tGeoTriangleChunkElem* const kept = &tco->triangleChunkElems[tco->triangleNum];

            kept->v1 = elem->v1;
            kept->v2 = elem->v2;
            kept->v3 = elem->v3;
            if (++tco->triangleNum == SDW_AT_ONCE)
            {
                MES_Nb(NB_GARDES, SDW_AT_ONCE); MES_Nb(NB_ENVOIS, 1);
                SDW_l_Checked(tco);
                gpst_DX_stDD->DrawElementIndexedTriangles(tco, gpst_DX_stDD->verticesCurrent, (tGeoUVElem*)(gpst_DX_stDD->bigBuffer->UVData), vertexNum);
                tco->triangleNum = 0;
            }
        }
}
#endif

#ifdef __vita__
/* Whether the i-th shadow is drawn on the object: the tests of SDW_DisplayShadowsOnCurrentObject. */
static int SDW_l_Falls(int i)
{
    const tShadowElemStruct* const s = &gpst_DX_stDD->shadowStruct->shadowElems[i];
    const tGameObjectMain* const gao = gpst_DX_stDD->currTargetGao;
    const int seen = (gao->flags & 0xff & 5) != 0;

    return (s->shadowMdfPtr->flags & 0x20000) == 0
        && (!SDW_GET_SF(gao, s->shadowMdfPtr->gao) || (s->shadowMdfPtr->flags & 0x1000) == 0)
        && (gpst_DX_stDD->flags & 4) == 0
        && ((s->shadowMdfPtr->flags & 0x80) != 0 || !seen)
        && ((s->shadowMdfPtr->flags & 0x100) != 0 || seen)
        && gao->boundingVolume->BVMax.x + gao->matrices->Pos.x >= s->posTestVecMax.x
        && gao->boundingVolume->BVMax.y + gao->matrices->Pos.y >= s->posTestVecMax.y
        && gao->boundingVolume->BVMin.x + gao->matrices->Pos.x <= s->posTestVecMin.x
        && gao->boundingVolume->BVMin.y + gao->matrices->Pos.y <= s->posTestVecMin.y
        && gao->boundingVolume->BVMin.z + gao->matrices->Pos.z <= s->posTestVecMin.z
        && gao->boundingVolume->BVMax.z + gao->matrices->Pos.z >= s->posTestVecMax.z;
}

/* Where each shadow lies on the object being drawn, worked out once, and whether it misses it.

   The engine's own test only keeps apart what lies on one side of a shadow (posTestVecMin is never brought down from
   FLT_MAX): at the lighthouse, of 57 shadows a picture, 40 had every vertex of the object beyond one of their six sides
   (measured on the console, 74 s into the route), and still went through all of it. The box of the vertices tells. */
#define SDW_PLACES 64
#define SDW_BOX_MOST 1500       /* a larger object is seldom missed, and long to go through */
typedef struct { unsigned int turn; int misses; Vec3 U, V, Z, slope, dist; } tSdwOn;
static tSdwOn sdw_on[SDW_PLACES];
static unsigned int sdw_onTurn = 1;     /* one more for each object */
static int sdw_boxKnown;                /* for this object: 0 not asked yet, 1 known, -1 no use */
static Vec3 sdw_boxMid, sdw_boxHalf;

static void SDW_l_NextObject(void)
{
    if (!++sdw_onTurn)
    {
        memset(sdw_on, 0, sizeof(sdw_on));
        sdw_onTurn = 1;
    }
    sdw_boxKnown = 0;
}

/* The box of a mesh drawn as it is does not change: kept from one picture to the next, until a mesh goes away. */
#define SDW_BOXES 256
typedef struct { const Vec3* at; unsigned int num; Vec3 mid, half; } tSdwBox;
static tSdwBox sdw_boxes[SDW_BOXES];

void SDW_ForgetBoxes(void)
{
    memset(sdw_boxes, 0, sizeof(sdw_boxes));
}

static int SDW_l_WorkOutBox(const tGEOGRO* geogro)
{
    const Vec3* const at = gpst_DX_stDD->verticesCurrent;
    const int num = (int)geogro->vertexNum;
    float32x4x3_t low, high;
    float lo[3], hi[3], lanes[4];
    int i, k;

    low = high = vld3q_f32(&at[num - 4].x);
    for (i = 0; i + 4 <= num; i += 4)
    {
        const float32x4x3_t four = vld3q_f32(&at[i].x);

        for (k = 0; k < 3; k++)
        {
            low.val[k] = vminq_f32(low.val[k], four.val[k]);
            high.val[k] = vmaxq_f32(high.val[k], four.val[k]);
        }
    }
    for (k = 0; k < 3; k++)
    {
        vst1q_f32(lanes, low.val[k]);
        lo[k] = lanes[0]; for (i = 1; i < 4; i++) if (!(lanes[i] >= lo[k])) lo[k] = lanes[i];
        vst1q_f32(lanes, high.val[k]);
        hi[k] = lanes[0]; for (i = 1; i < 4; i++) if (!(lanes[i] <= hi[k])) hi[k] = lanes[i];
    }
    sdw_boxMid.x = 0.5f * (lo[0] + hi[0]); sdw_boxHalf.x = 0.5f * (hi[0] - lo[0]);
    sdw_boxMid.y = 0.5f * (lo[1] + hi[1]); sdw_boxHalf.y = 0.5f * (hi[1] - lo[1]);
    sdw_boxMid.z = 0.5f * (lo[2] + hi[2]); sdw_boxHalf.z = 0.5f * (hi[2] - lo[2]);
    return 1;
}

static int SDW_l_Box(const tGEOGRO* geogro)
{
    const Vec3* const at = gpst_DX_stDD->verticesCurrent;
    tSdwBox* const box = &sdw_boxes[((unsigned int)at >> 4 ^ (unsigned int)at >> 12) % SDW_BOXES];
    const int num = (int)geogro->vertexNum;

    if (num < 4 || num > SDW_BOX_MOST || SDW_l_ColoursReadAfter(gpst_DX_stDD->currTargetGao))
        return -1;
    if (at != geogro->vertices)
        return SDW_l_WorkOutBox(geogro);
    if (box->at == at && box->num == (unsigned int)num)
    {
#ifdef OMBRES_VERIFIE
        static unsigned int seen, wrong;

        SDW_l_WorkOutBox(geogro);
        wrong += memcmp(&box->mid, &sdw_boxMid, 12) || memcmp(&box->half, &sdw_boxHalf, 12);
        if (++seen % 2000 == 0)
            DBG_OutputDebugString("OMBRES %u boites reprises, %u differences\n", seen, wrong);
#endif
        sdw_boxMid = box->mid; sdw_boxHalf = box->half;
        return 1;
    }
    SDW_l_WorkOutBox(geogro);
    box->at = at; box->num = num; box->mid = sdw_boxMid; box->half = sdw_boxHalf;
    return 1;
}

/* Whether what lies along this axis is all under `least` or all over `most`, with more room than the rounding of the
   sums needs: about 6e-8 of their terms each, 1e-5 of them is left. */
static int SDW_l_Beyond(const Vec3* axis, float dist, float least, float most)
{
    const float x = fabsf(axis->x), y = fabsf(axis->y), z = fabsf(axis->z);
    const float mid = axis->x * sdw_boxMid.x + axis->y * sdw_boxMid.y + axis->z * sdw_boxMid.z + dist;
    const float half = x * sdw_boxHalf.x + y * sdw_boxHalf.y + z * sdw_boxHalf.z;
    const float room = half + 1e-5f * (half + x * fabsf(sdw_boxMid.x) + y * fabsf(sdw_boxMid.y) + z * fabsf(sdw_boxMid.z)
                                       + fabsf(dist) + 1.0f);

    return mid + room < least || mid - room > most;
}

static const tSdwOn* SDW_l_On(const tGEOGRO* geogro, int i)
{
    tSdwOn* const on = &sdw_on[i];

    if (on->turn == sdw_onTurn)
        return on;
    on->turn = sdw_onTurn;
    SDW_l_Place(&gpst_DX_stDD->shadowStruct->shadowElems[i], &on->U, &on->V, &on->Z, &on->slope, &on->dist);
    if (!sdw_boxKnown)
        sdw_boxKnown = SDW_l_Box(geogro);
    /* a triangle is kept when, between them, its corners have U from 0 up, U under 1, V alike, and the depth's colour
       under 1 and over 0.02 (vita/calculs.c): one of the six that no vertex has, and there is none */
    on->misses = sdw_boxKnown > 0
        && (SDW_l_Beyond(&on->U, on->dist.x, 0.0f, 1.0f) || SDW_l_Beyond(&on->V, on->dist.y, 0.0f, 1.0f)
            || SDW_l_Beyond(&on->Z, -on->dist.z, 0.02f, 1.0f));
    return on;
}

static int SDW_l_Misses(const tGEOGRO* geogro, int i)
{
    return VIT_gi_Ab && i < SDW_PLACES && SDW_l_On(geogro, i)->misses;
}

/* The shadows the object has been gone through for (vita/ombres.c): these ones, all of [from, to) that fall on it. */
static const tShadowElemStruct* sdw_looked[OMB_SHADOWS];
static int sdw_lookedNum, sdw_lookedFrom, sdw_lookedTo, sdw_lookedWell;

/* Whether the triangles this shadow may fall on are known, and which of the eight it is. The object is gone through at
   the first shadow, then again if there are more than eight. */
static int SDW_l_Looked(const tGEOGRO* geogro, const tShadowElemStruct* sdes, int* k)
{
    const int asked = (int)(sdes - gpst_DX_stDD->shadowStruct->shadowElems);

    if (!VIT_gi_Ab)
        return 0;
    if (asked >= sdw_lookedTo || asked < sdw_lookedFrom)
    {
        static tCal_Shadow shadows[OMB_SHADOWS];
        int i;

        sdw_lookedNum = 0;
        for (i = asked; i < gpst_DX_stDD->shadowStruct->actShadowNum && sdw_lookedNum < OMB_SHADOWS; i++)
            if (SDW_l_Falls(i) && !SDW_l_Misses(geogro, i))
            {
                tCal_Shadow* const s = &shadows[sdw_lookedNum];

                sdw_looked[sdw_lookedNum++] = &gpst_DX_stDD->shadowStruct->shadowElems[i];
                if (i < SDW_PLACES)
                {
                    const tSdwOn* const on = SDW_l_On(geogro, i);

                    s->U = on->U; s->V = on->V; s->Z = on->Z; s->dist = on->dist;
                }
                else
                {
                    Vec3 slope;

                    SDW_l_Place(&gpst_DX_stDD->shadowStruct->shadowElems[i], &s->U, &s->V, &s->Z, &slope, &s->dist);
                }
            }
        sdw_lookedFrom = asked;
        sdw_lookedTo = i;
        sdw_lookedWell = !SDW_l_ColoursReadAfter(gpst_DX_stDD->currTargetGao)
            && OMB_Look(geogro, gpst_DX_stDD->verticesCurrent, shadows, sdw_lookedNum);
    }
    if (!sdw_lookedWell)
        return 0;
    for (*k = 0; *k < sdw_lookedNum; ++*k)
        if (sdw_looked[*k] == sdes)
            return 1;
    return 0;
}
#endif

void SDW_Display1ShadowOn1Object(tGEOGRO* geogro, tShadowElemStruct* sdes)
{
#ifdef __vita__
    tCal_Shadow loop;
    int looked, k;
#else
    tSdwLoop loop;
#endif
    unsigned int i, j;
    Vec3* verticesCurr;
    float* colorCurr;
    tGeoUVElem* uvCurr;
    
    tGeoUVElemAsUInt* UVDataCurr;
    int colorsAdded;
    unsigned int baseColor;
    Vec3 shadowVect; 
    Vec3 UVect, VVect, ZVect;
    tGeoTriangleChunks tmpTCO;
    Vec3 shadowDistsWithCoeffs;
#ifndef __vita__
#define SDW_AT_ONCE 84
#endif
    tGeoTriangleChunkElem triangleChunkElemsTmp[SDW_AT_ONCE];
    tGeoTriangleChunkElem* currTCOE;

    gpst_DX_stDD->bigBuffer->UVData = gpst_DX_stDD->bigBuffer->data7;
    gpst_DX_stDD->flags |= 2;
    COL_Need();

#ifdef __vita__
    if (VIT_gi_Ab && sdes - gpst_DX_stDD->shadowStruct->shadowElems < SDW_PLACES)
    {
        const tSdwOn* const on = SDW_l_On(geogro, (int)(sdes - gpst_DX_stDD->shadowStruct->shadowElems));

        UVect = on->U; VVect = on->V; ZVect = on->Z; shadowVect = on->slope; shadowDistsWithCoeffs = on->dist;
#ifdef OMBRES_VERIFIE
        {
            Vec3 again[5];

            SDW_l_Place(sdes, &again[0], &again[1], &again[2], &again[3], &again[4]);
            if (memcmp(&again[0], &UVect, 12) || memcmp(&again[1], &VVect, 12) || memcmp(&again[2], &ZVect, 12)
                || memcmp(&again[3], &shadowVect, 12) || memcmp(&again[4], &shadowDistsWithCoeffs, 12))
                DBG_OutputDebugString("OMBRES difference: place de l'ombre sur %p\n", (void*)geogro);
        }
#endif
    }
    else
#endif
    SDW_l_Place(sdes, &UVect, &VVect, &ZVect, &shadowVect, &shadowDistsWithCoeffs);

    baseColor = (~sdes->color & 0x00ffffff) | 0xfc000000;
    verticesCurr = gpst_DX_stDD->verticesCurrent;
    colorCurr = (float*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
    uvCurr = (tGeoUVElem*)gpst_DX_stDD->bigBuffer->data7;
    

#ifdef __vita__
    MES_Start(MES_OMB_CALCUL);
    SDW_l_Step(sdes, 1);
#endif
    GEO_UseNormals(geogro);

    loop.vertices = verticesCurr;
    loop.uvs = uvCurr;
    loop.colors = colorCurr;
    loop.normals = NULL;
    loop.U = UVect;
    loop.V = VVect;
    loop.Z = ZVect;
    loop.dist = shadowDistsWithCoeffs;
    loop.baseColor = baseColor;
    if ((sdes->shadowMdfPtr->flags & 0x4000) != 0)
    {
        if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x8000) == 0)
            shadowVect.x = -shadowVect.x;

        MATH_VecInvert(&shadowVect, &shadowVect);
        loop.normals = geogro->normals;
        loop.shadow = shadowVect;
    }
#ifdef __vita__
    loop.codes = sdw_codes;
    CAL_ShadowColors(baseColor);
    looked = SDW_l_Looked(geogro, sdes, &k);
    MES_Nb(NB_RANGEES, looked);
    if (looked)
        OMB_Start();
    else
    {
    EQP_Writes(sdw_codes, geogro->vertexNum);
#endif
    EQP_Writes(uvCurr, sizeof(*uvCurr) * geogro->vertexNum);
    EQP_Writes(colorCurr, sizeof(*colorCurr) * geogro->vertexNum);
    EQP_Run(SDW_l_ProjectBody, &loop, geogro->vertexNum, 200);
#ifdef __vita__
    }
#endif
#ifdef MESURE_AB
    MES_Stop(MES_OMB_CALCUL);
    MES_Nb(NB_OMBRES, 1); MES_Nb(NB_SOMMETS, geogro->vertexNum);
    unsigned kept_before = MES_gu_N[NB_GARDES];
    MES_Start(MES_OMB_TRI);
#endif

    UVDataCurr = (tGeoUVElemAsUInt*)gpst_DX_stDD->bigBuffer->data7;

    GEO_UseNormals(geogro);

    tmpTCO.MRMUVIndices = NULL;
    tmpTCO.MRMUVIndicesNum = 0;
    tmpTCO.MRMUVIndexElems = NULL;
    tmpTCO.triangleStripBlock = 0;
    tmpTCO.triangleNum = 0;
    tmpTCO.triangleChunkElems = triangleChunkElemsTmp;
    //tmpTCO.materialNum = 0;
    GDI_gi_TextureUVMode = 0;
    // the first stage's own, untransformed UVs; the renderer knows
    // whether that is already in force
    gpst_DX_stDD->SetTexCoordIndex(0, 0);
    gpst_DX_stDD->SetTextureTransformFlags(0, 0);

    MATH_VecInvert(&ZVect, &ZVect);

#ifdef __vita__
    if (looked)
    {
        for (i = 0; i < OMB_gi_HitNum; i++)
            if (OMB_g_Hits[i].shadows >> k & 1)
            {
                const tGeoTriangleChunkElem* const elem = OMB_g_Hits[i].elem;

                MES_Nb(NB_TRIANGLES, 1);
                OMB_Vertex(&loop, elem->v1, geogro->vertexNum);
                OMB_Vertex(&loop, elem->v2, geogro->vertexNum);
                OMB_Vertex(&loop, elem->v3, geogro->vertexNum);
                SDW_l_Keep(&tmpTCO, elem, 1, geogro->vertexNum);
            }
    }
    else
#endif
    for (i = 0; i < (int)geogro->triangleChunkCount; i++) {
        MES_Nb(NB_TRIANGLES, geogro->triangleChunks[i].triangleNum);
#ifdef __vita__
        SDW_l_Keep(&tmpTCO, geogro->triangleChunks[i].triangleChunkElems, geogro->triangleChunks[i].triangleNum, geogro->vertexNum);
#else
        for (j = 0; j < geogro->triangleChunks[i].triangleNum; j++) {
            currTCOE = &geogro->triangleChunks[i].triangleChunkElems[j];
            colorsAdded = *(uint32_t*)&gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow[4 * currTCOE->v3] |
                          *(uint32_t*)&gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow[4 * currTCOE->v2] |
                          *(uint32_t*)&gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow[4 * currTCOE->v1];

            if ((colorsAdded & 0x1000000) != 0 && (colorsAdded & 0xffffff) != 0
                &&  ((UVDataCurr[currTCOE->v1].u & 0xff800000 | ((UVDataCurr[currTCOE->v2].u & 0xff8001ff | ((uint32_t)UVDataCurr[currTCOE->v3].u >> 9)) >> 9)) & 0x80402000) != 0x80402000
                && (((UVDataCurr[currTCOE->v1].u & 0xff800000 | ((UVDataCurr[currTCOE->v2].u & 0xff8001ff | ((uint32_t)UVDataCurr[currTCOE->v3].u >> 9)) >> 9)) + 0x804020) & 0xc0603000) != 0x40201000)
            {
                if (((UVDataCurr[currTCOE->v1].v & 0xFF800000 | ((UVDataCurr[currTCOE->v2].v & 0xff8001ff | ((uint32_t)UVDataCurr[currTCOE->v3].v >> 9)) >> 9)) & 0x80402000) != 0x80402000 
                && (((UVDataCurr[currTCOE->v1].v & 0xFF800000 | ((UVDataCurr[currTCOE->v2].v & 0xff8001ff | ((uint32_t)UVDataCurr[currTCOE->v3].v >> 9)) >> 9)) + 0x804020) & 0xc0603000) != 0x40201000)
                {
                    triangleChunkElemsTmp[tmpTCO.triangleNum].v1 = currTCOE->v1;
                    triangleChunkElemsTmp[tmpTCO.triangleNum].v2 = currTCOE->v2;
                    triangleChunkElemsTmp[tmpTCO.triangleNum].v3 = currTCOE->v3;
                    tmpTCO.triangleNum++;
                    if (tmpTCO.triangleNum == SDW_AT_ONCE)
                    {
                        gpst_DX_stDD->DrawElementIndexedTriangles(&tmpTCO, gpst_DX_stDD->verticesCurrent, (tGeoUVElem*)(gpst_DX_stDD->bigBuffer->UVData), geogro->vertexNum);
                        tmpTCO.triangleNum = 0;
                    }
                }
            }
        }
#endif
    }
    MES_Stop(MES_OMB_TRI);          /* and the drawing of all but the last lot */
    MES_Start(MES_OMB_DESSIN);
    MES_Nb(NB_GARDES, tmpTCO.triangleNum); MES_Nb(NB_ENVOIS, tmpTCO.triangleNum != 0);
#ifdef MESURE_AB
    MES_Nb(NB_VIDES, MES_gu_N[NB_GARDES] == kept_before);
#endif
#ifdef __vita__
    SDW_l_Checked(&tmpTCO);
#endif
    if (tmpTCO.triangleNum) {
        gpst_DX_stDD->DrawElementIndexedTriangles(&tmpTCO, gpst_DX_stDD->verticesCurrent, (tGeoUVElem*)(gpst_DX_stDD->bigBuffer->UVData), geogro->vertexNum);
    }
#ifdef __vita__
    D3D_SetShadowStep(0.0f, 0.0f);
#endif
    MES_Stop(MES_OMB_DESSIN);
#ifdef OMBRES_VERIFIE
    SDW_l_Check(geogro, &loop, looked);
#endif
}

void SDW_RenderShadow(tGdi_DisplayData* gdd, tGEOGRO* geogro, tShadowElemStruct* ses)
{
    unsigned int i, sdwNum;
    double xs;
    double ys;

    unsigned int clearFlag;
    int zEnableBackup;
    unsigned int column;
    unsigned int row;
    float unusedShiftParams[4];
    Mtx4x4 viewMtx;
    Mtx4x4 gaoMtxInv;
    Vec3 posDiff;

    memset(&gaoMtxInv, 0, sizeof(gaoMtxInv));
    memset(&viewMtx, 0, sizeof(viewMtx));
    sdwNum = ses->sdwTexElemNum & 0x7fffffff;
    clearFlag = ses->sdwTexElemNum & 0x80000000;
    ses->sdwTexElemNum = sdwNum;
    
    column = (unsigned int)(SDW_RDR_AND & sdwNum);
    row = sdwNum >> SDW_RDR_SHIFT;

    xs = ((double)column + (double)column + 1.0) * SDW_RDR_XS;
    ys = ((double)row + (double)row + 1.0) * SDW_RDR_YS;

    unusedShiftParams[0] = (float)(xs - SDW_RDR_XS);
    unusedShiftParams[1] = (float)(ys - SDW_RDR_YS);
    unusedShiftParams[2] = (float)(SDW_RDR_XS + xs);
    unusedShiftParams[3] = (float)(SDW_RDR_YS + ys + 1.0);
    
    MATH_SubstractVec(&posDiff, &gdd->currTargetGao->matrices->Pos, &ses->centerPosInWorldSpace);

    viewMtx.Pos.x =  (ses->UVectorInWorldSpace.x * posDiff.x + ses->UVectorInWorldSpace.y * posDiff.y + ses->UVectorInWorldSpace.z * posDiff.z) * ses->coefficients.x * 2.0f;
    viewMtx.Pos.y = -(ses->VVectorInWorldSpace.x * posDiff.x + ses->VVectorInWorldSpace.y * posDiff.y + ses->VVectorInWorldSpace.z * posDiff.z) * ses->coefficients.y * 2.0f;
    viewMtx.Pos.z = 0.0f;
    
    MATH_InvertMatrix(&gaoMtxInv, gdd->currTargetGao->matrices);
    MATH_Transp33MatrixWithoutBuffer(&gaoMtxInv, gdd->currTargetGao->matrices);

    if ((gaoMtxInv.mtxflag & 8) != 0)
    {
        gaoMtxInv._m14 = (float)(1.0 / gaoMtxInv._m14);
        gaoMtxInv._m24 = (float)(1.0 / gaoMtxInv._m24);
        gaoMtxInv._m34 = (float)(1.0 / gaoMtxInv._m34);
    }
    else
    {
        gaoMtxInv._m14 = 1.0f;
        gaoMtxInv._m24 = 1.0f;
        gaoMtxInv._m34 = 1.0f;
    }
    MATH_TransformVector(&viewMtx.v1, &gaoMtxInv, &ses->UVectorInWorldSpace);
    MATH_TransformVector(&viewMtx.v2, &gaoMtxInv, &ses->VVectorInWorldSpace);
    MATH_VecMultScalar(&viewMtx.v1, &viewMtx.v1,  ses->coefficients.x * 2.0f);
    MATH_VecMultScalar(&viewMtx.v2, &viewMtx.v2, -ses->coefficients.y * 2.0f);

    viewMtx.v3.x = 0.0f;
    viewMtx.v3.y = 0.0f;
    viewMtx.v3.z = 0.0f;
    MATH_TranspEq33Matrix(&viewMtx);
    viewMtx._m34 = 0.0f;
    viewMtx._m24 = 0.0f;
    viewMtx._m14 = 0.0f;
    viewMtx.w = 1.0f;

    gdd->SetViewMatrixSDW(&viewMtx, unusedShiftParams);
    gdd->TextureInit(-1, 0x2260, 0);
    gdd->SetRenderTargetAndBackupPreviousSDW(ses->sdwTexElemNum, clearFlag);
    gdd->bigBuffer->vertexColorArray = NULL;
    gdd->bigBuffer->colorMask = 0x00000000;
    gdd->bigBuffer->solidVertexColor = 0xffffffff;
    gpst_DX_stDD->bigBuffer->vertexColorArraySecond = NULL;
    gdd->TextureInit(-1, 0, 0);
    
    zEnableBackup = gdd->i_ZEnable();

    gdd->SetZEnable(0);
    gdd->SetZWriteEnable(0);

    for (i = 0; i < geogro->triangleChunkCount; i++) {
        gdd->DrawElementIndexedTriangles(&geogro->triangleChunks[i], gdd->verticesCurrent, NULL, geogro->vertexNum);
    }

    gdd->SetZEnable(zEnableBackup);
    gdd->SetRenderTargetAndBackupPreviousSDW(-1, 0);
    gdd->bigBuffer->solidVertexColor = 0x00000000;
    gdd->bigBuffer->vertexColorArray = (int*)gdd->bigBuffer->data3FinalColorWithShadow;
    gdd->SetViewMatrix(gdd->ct.cam.viewMtxPtr_setInGRORender);
    gdd->SetProjectionMatrix(&gdd->ct.cam);
}

#ifdef __vita__
void D3D_ColorsChanged(void);       /* platform/d3drender.c */
#endif

#ifdef __vita__
/* A shadow that misses the object draws nothing, but the settings it made were still there for whatever came next: the
   last of them is made after all, when something may read them. Each sets them all, except that kinds 8 and up leave the
   fog as they find it: then the last one that did set it goes first. */
static struct { int num, texture, flags, fog, fogTexture, fogFlags; } sdw_late;
#define SDW_LEAVES_FOG(flags) (((flags) >> 16 & 0xF) >= 8)

static void SDW_l_LateFog(unsigned int next)
{
    if (sdw_late.fog && SDW_LEAVES_FOG(next))
        gpst_DX_stDD->TextureInit(sdw_late.fogTexture, sdw_late.fogFlags, 0);
    sdw_late.fog = 0;
}

static void SDW_l_Late(void)
{
    if (!sdw_late.num)
        return;
    sdw_late.num = 0;
    SDW_l_LateFog(sdw_late.flags);
    gpst_DX_stDD->TextureInit(sdw_late.texture, sdw_late.flags, 0);
    gpst_DX_stDD->bigBuffer->UVData = gpst_DX_stDD->bigBuffer->data7;
    gpst_DX_stDD->flags |= 2;
    GDI_gi_TextureUVMode = 0;
    gpst_DX_stDD->SetTexCoordIndex(0, 0);
    gpst_DX_stDD->SetTextureTransformFlags(0, 0);
    D3D_SetShadowStep(0.0f, 0.0f);
}

#ifdef OMBRES_VERIFIE
int D3D_i_CheckStates(int what, int texture, int flags);    /* platform/d3drender.c */
static unsigned int sdw_missed, sdw_missWrong, sdw_missStates, sdw_missCould[3], sdw_missVerts[4];

/* Check build: a shadow said to miss, gone through as the engine did; and the settings after it, as they would be. */
static void SDW_l_CheckMiss(const tGEOGRO* geogro, const tShadowElemStruct* sdes, int misses)
{
    static tGeoUVElem uvs[10000];
    static float colors[10000];
    static unsigned char codes[10000];
    tCal_Shadow loop;
    unsigned int i, j, kept = 0, any = 0;
    Vec3 slope;

    GEO_UseNormals(geogro);
    memset(&loop, 0, sizeof(loop));
    SDW_l_Place(sdes, &loop.U, &loop.V, &loop.Z, &slope, &loop.dist);
    loop.vertices = gpst_DX_stDD->verticesCurrent; loop.uvs = uvs; loop.colors = colors; loop.codes = codes;
    loop.baseColor = (~sdes->color & 0x00ffffff) | 0xfc000000;
    if ((sdes->shadowMdfPtr->flags & 0x4000) != 0)
    {
        if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x8000) == 0)
            slope.x = -slope.x;
        MATH_VecInvert(&slope, &slope);
        loop.normals = geogro->normals;
        loop.shadow = slope;
    }
    CAL_ShadowColors(loop.baseColor);
    CAL_Shadow(&loop, 0, geogro->vertexNum);
    for (i = 0; i < geogro->vertexNum; i++)
        any |= codes[i];
    if (!misses)
    {
        if (any != CAL_SHADOW_ALL)
        {
            j = sdw_boxKnown > 0 ? 0 : geogro->vertexNum > SDW_BOX_MOST ? 1 : 2;
            sdw_missCould[j]++; sdw_missVerts[j] += geogro->vertexNum;
        }
        return;
    }
    for (i = 0; i < geogro->triangleChunkCount; i++)
        for (j = 0; j < geogro->triangleChunks[i].triangleNum; j++)
        {
            const uint16_t* const v = &geogro->triangleChunks[i].triangleChunkElems[j].v1;

            kept += (codes[v[0]] | codes[v[1]] | codes[v[2]]) == CAL_SHADOW_ALL;
        }
    if ((kept || any == CAL_SHADOW_ALL) && sdw_missWrong++ < 30)
        DBG_OutputDebugString("OMBRES RATEES difference: objet %p, %u triangles, %x\n", (void*)geogro, kept, any);
    sdw_missVerts[3] += geogro->vertexNum;
    if (++sdw_missed % 2000 == 1)
        DBG_OutputDebugString("OMBRES RATEES %u ombres sautees, %u differences, %u reglages differents ; %u sommets sautes ; restent boite trop large %u (%u sommets), objet trop gros %u (%u), couleurs relues %u (%u)\n",
                              sdw_missed, sdw_missWrong, sdw_missStates, sdw_missVerts[3],
                              sdw_missCould[0], sdw_missVerts[0], sdw_missCould[1], sdw_missVerts[1], sdw_missCould[2], sdw_missVerts[2]);
}

static void SDW_l_CheckStates(int what, int texture, unsigned int flags)
{
    if (D3D_i_CheckStates(what, texture, (int)flags) && sdw_missStates++ < 30)
        DBG_OutputDebugString("OMBRES RATEES reglages differents (%d, %x)\n", what, flags);
}
#else
#define SDW_l_CheckMiss(geogro, sdes, misses) ((void)0)
#define SDW_l_CheckStates(what, texture, flags) ((void)0)
#endif
#endif

void SDW_DisplayShadowsOnCurrentObject(struct sGEOGRO* geogro)
{
    int i;
    unsigned int flags = 0x204;

    /* The console's shadow switch. Here rather than at the one call
       site so that it covers whatever calls this next, and after the
       gathering rather than before it, so the shadows stay attached to
       their objects while they are not being drawn. */
    if (!tweak_shadow)
        return;

    if (gpst_DX_stDD->shadowStruct && gpst_DX_stDD->shadowStruct->maxShadowNum && (gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x10000) != 0
        && gpst_DX_stDD->currTargetGao != NULL && (gpst_DX_stDD->flags & 0x8000) == 0)
    {
        PRO_QPC_StartTime(3);
#ifdef __vita__
        sdw_lookedFrom = sdw_lookedTo = 0;
        SDW_l_NextObject();
        SDW_l_CheckStates(0, 0, 0);
        D3D_ColorsChanged();
#endif
        gpst_DX_stDD->bigBuffer->solidVertexColor = 0x00000000;
        gpst_DX_stDD->bigBuffer->vertexColorArray = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;

        for (i = 0; i < gpst_DX_stDD->shadowStruct->actShadowNum; i++) {
            if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x20000) == 0)
            {
                if (!SDW_GET_SF(gpst_DX_stDD->currTargetGao, gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->gao) || // is the shadow owner gao rendered? 
                    (gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x1000) == 0)
                {
                    if ((gpst_DX_stDD->flags & 4) == 0)
                    {
                        if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x80) != 0 || (gpst_DX_stDD->currTargetGao && ((gpst_DX_stDD->currTargetGao->flags & 0xff) & 5) == 0))
                        {
                            if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x100) != 0 || (gpst_DX_stDD->currTargetGao && ((gpst_DX_stDD->currTargetGao->flags & 0xff) & 5) != 0))
                            {
                                if (gpst_DX_stDD->currTargetGao->boundingVolume->BVMax.x + gpst_DX_stDD->currTargetGao->matrices->Pos.x >= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMax.x
                                    && gpst_DX_stDD->currTargetGao->boundingVolume->BVMax.y + gpst_DX_stDD->currTargetGao->matrices->Pos.y >= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMax.y
                                    && gpst_DX_stDD->currTargetGao->boundingVolume->BVMin.x + gpst_DX_stDD->currTargetGao->matrices->Pos.x <= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMin.x
                                    && gpst_DX_stDD->currTargetGao->boundingVolume->BVMin.y + gpst_DX_stDD->currTargetGao->matrices->Pos.y <= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMin.y
                                    && gpst_DX_stDD->currTargetGao->boundingVolume->BVMin.z + gpst_DX_stDD->currTargetGao->matrices->Pos.z <= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMin.z
                                    && gpst_DX_stDD->currTargetGao->boundingVolume->BVMax.z + gpst_DX_stDD->currTargetGao->matrices->Pos.z >= gpst_DX_stDD->shadowStruct->shadowElems[i].posTestVecMax.z)
                                {
#ifdef __vita__
                                    if (SDW_l_Misses(geogro, i))
                                    {
                                        const tShadowElemStruct* const s = &gpst_DX_stDD->shadowStruct->shadowElems[i];

                                        /* the same settings as below, for SDW_l_Late */
                                        if ((s->shadowMdfPtr->flags & 8) != 0)
                                            flags = flags & ~0x70000 | 0x80020;
                                        else if ((s->shadowMdfPtr->flags & 0x80000) != 0)
                                            flags = flags & ~0xa0000 | 0x50000;
                                        else
                                            flags = flags & ~0x90000 | 0x60000;
                                        sdw_late.texture = (s->shadowMdfPtr->flags & 8) != 0 ? s->sdwTexElemNum | 0x80000000 : s->shadowMdfPtr->shadowTextureIdx;
                                        sdw_late.flags = flags;
                                        sdw_late.num++;
                                        if (!SDW_LEAVES_FOG(flags))
                                        {
                                            sdw_late.fog = 1; sdw_late.fogTexture = sdw_late.texture; sdw_late.fogFlags = flags;
                                        }
                                        SDW_l_Step(s, 0);
                                        MES_Nb(NB_ECARTABLES, 1);
                                        SDW_l_CheckMiss(geogro, s, 1);
                                        SDW_l_CheckStates(1, sdw_late.texture, flags);
                                        continue;
                                    }
                                    /* it makes all the settings itself, but for the fog */
                                    SDW_l_LateFog((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 8) != 0 ? 0x80000 : 0x50000);
                                    sdw_late.num = 0;
                                    SDW_l_CheckMiss(geogro, &gpst_DX_stDD->shadowStruct->shadowElems[i], 0);
#endif
                                    if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 8) != 0)
                                    {
                                        flags = flags & ~0x70000 | 0x80020;
                                        gpst_DX_stDD->TextureInit(gpst_DX_stDD->shadowStruct->shadowElems[i].sdwTexElemNum | 0x80000000, flags, 0);
                                    }
                                    else
                                    {
                                        if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x80000) != 0)
                                        {
                                            flags = flags & ~0xa0000 | 0x50000;
                                            gpst_DX_stDD->shadowStruct->shadowElems[i].color ^= 0x00ffffff;
                                        }
                                        else
                                        {
                                            flags = flags & ~0x90000 | 0x60000;
                                        }
                                        gpst_DX_stDD->TextureInit(gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->shadowTextureIdx, flags, 0);
                                    }
#ifdef __vita__
                                    SDW_l_CheckStates(2, (flags & 0x80000) != 0 ? gpst_DX_stDD->shadowStruct->shadowElems[i].sdwTexElemNum | 0x80000000
                                                                                : gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->shadowTextureIdx, flags);
                                    if ((flags & 0x80000) != 0)
                                        D3D_ShadowFog(1);
#endif
                                    SDW_Display1ShadowOn1Object(geogro, &gpst_DX_stDD->shadowStruct->shadowElems[i]);
#ifdef __vita__
                                    D3D_ShadowFog(0);
                                    SDW_l_CheckStates(0, 0, 0);
#endif
                                    if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 0x80000) != 0)
                                        gpst_DX_stDD->shadowStruct->shadowElems[i].color ^= 0x00ffffff;
                                }
                            }
                        }
                    }
                }
                else if ((gpst_DX_stDD->shadowStruct->shadowElems[i].shadowMdfPtr->flags & 8) != 0)
                {
#ifdef __vita__
                    SDW_l_Late();
                    SDW_l_CheckStates(3, 0, 0);
#endif
                    MES_Start(MES_OMB_RENDU);
                    SDW_RenderShadow(gpst_DX_stDD, geogro, &gpst_DX_stDD->shadowStruct->shadowElems[i]); // renders curr gao's shadow to a texture
                    MES_Stop(MES_OMB_RENDU);
#ifdef __vita__
                    SDW_l_CheckStates(0, 0, 0);
#endif
                }
            }
        }
#ifdef __vita__
        SDW_l_Late();
        SDW_l_CheckStates(3, 0, 0);
        D3D_ColorsChanged();        /* the shadows wrote over them */
#endif
        PRO_QPC_RecordTimeDecRef(3);
    }
}

void SDW_UpdatePositions()
{
    int i, j, k;
    float uCoeff;
    float objVLen;
    float vVectorPart1XBackup;
    float vVectorPart1YBackup;
    float vVectorPart1ZBackup;
    float dp, vdp, udp, uvNormDP;
    Vec3 uVectorPart1, uVectorPart2;
    Vec3 vVectorPart1, vVectorPart2;
    Vec3 uVectorPart1Norm, vVectorPart1Norm;
    int bitMask;
    float vCoeff;
    float shadowMaxX;
    float shadowMaxY;
    float shadowMaxZ;
    float ySizeFactor;
    Vec3 objSize;
    Vec3 planes[5];
    float planeDPs[5];
    float uCoeffBackup, vecLen;
    tShadowElemStruct* currShadowElem;
    
    Vec3 tmpv = { 0.0f, 0.0f, 1.0f };

    SDW_TextNum = 0;
#ifdef __vita__
    sdw_frame++;
#endif
    GAO_ModifierShadow_Apply_All();

    if (!gpst_DX_stDD->shadowStruct) return;

        MATH_TransformVector(&planes[0], &gpst_DX_stDD->ct.cam.objectMtx, &gpst_DX_stDD->ct.cam.planeUp);
        MATH_TransformVector(&planes[1], &gpst_DX_stDD->ct.cam.objectMtx, &gpst_DX_stDD->ct.cam.planeDown);
        MATH_TransformVector(&planes[2], &gpst_DX_stDD->ct.cam.objectMtx, &gpst_DX_stDD->ct.cam.planeLeft);
        MATH_TransformVector(&planes[3], &gpst_DX_stDD->ct.cam.objectMtx, &gpst_DX_stDD->ct.cam.planeRight);
        MATH_TransformVector(&planes[4], &gpst_DX_stDD->ct.cam.objectMtx, &tmpv);

        for (i = 0; i < 5; i++) {
            MATH_VecInvert(&planes[i], &planes[i]);
            planeDPs[i] = gpst_DX_stDD->ct.cam.objectMtx.Pos.x * planes[i].x + gpst_DX_stDD->ct.cam.objectMtx.Pos.z * planes[i].z + gpst_DX_stDD->ct.cam.objectMtx.Pos.y * planes[i].y;
        }

        for (i = 0; i < gpst_DX_stDD->shadowStruct->actShadowNum; i++)
        {
            currShadowElem = &gpst_DX_stDD->shadowStruct->shadowElems[i];
            currShadowElem->shadowMdfPtr->flags |= 0x20000;
            currShadowElem->shadowMdfPtr->flags |= 0x40;
            vCoeff = currShadowElem->shadowMdfPtr->xSizeFactor;
            ySizeFactor = currShadowElem->shadowMdfPtr->ySizeFactor;
            objSize.x = 1.0f;
            objSize.y = 1.0f;
            objSize.z = 1.0f;

            if ((currShadowElem->shadowMdfPtr->gao->flags & 0x80000) != 0) {
                objSize.x = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMaxLocal.x - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMinLocal.x;
                objSize.y = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMaxLocal.y - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMinLocal.y;
                objSize.z = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMaxLocal.z - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMinLocal.z;
            }
            else if (OBJ_BV_IsAABBox(currShadowElem->shadowMdfPtr->gao->boundingVolume))
            {
                objSize.x = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMax.x - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMin.x;
                objSize.y = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMax.y - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMin.y;
                objSize.z = currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMax.z - currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMin.z;
            }
            if ((currShadowElem->shadowMdfPtr->gao->flags & 0x80000) != 0)
            {
                MATH_BlendVector(&currShadowElem->centerPosInWorldSpace, &currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMinLocal, &currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMaxLocal, 0.5f);
                MATH_TransformVertex(&currShadowElem->centerPosInWorldSpace, currShadowElem->shadowMdfPtr->gao->matrices, &currShadowElem->centerPosInWorldSpace);
            }
            else
            {
                if (OBJ_BV_IsAABBox(currShadowElem->shadowMdfPtr->gao->boundingVolume))
                {
                    MATH_BlendVector(&currShadowElem->centerPosInWorldSpace, &currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMin, &currShadowElem->shadowMdfPtr->gao->boundingVolume->BVMax, 0.5f);
                    currShadowElem->centerPosInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->Pos.x + currShadowElem->centerPosInWorldSpace.x;
                    currShadowElem->centerPosInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->Pos.y + currShadowElem->centerPosInWorldSpace.y;
                    currShadowElem->centerPosInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->Pos.z + currShadowElem->centerPosInWorldSpace.z;
                }
                else
                {
                    currShadowElem->centerPosInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->Pos.x;
                    currShadowElem->centerPosInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->Pos.y;
                    currShadowElem->centerPosInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->Pos.z;
                }
            }

            currShadowElem->centerPosInWorldSpace.x = -currShadowElem->shadowMdfPtr->zStart * currShadowElem->shadowVectorInWorldSpace.x + currShadowElem->centerPosInWorldSpace.x;
            currShadowElem->centerPosInWorldSpace.y = -currShadowElem->shadowMdfPtr->zStart * currShadowElem->shadowVectorInWorldSpace.y + currShadowElem->centerPosInWorldSpace.y;
            currShadowElem->centerPosInWorldSpace.z = -currShadowElem->shadowMdfPtr->zStart * currShadowElem->shadowVectorInWorldSpace.z + currShadowElem->centerPosInWorldSpace.z;
            currShadowElem->centerPosInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v1.x * currShadowElem->shadowMdfPtr->centerPos.x + currShadowElem->centerPosInWorldSpace.x;
            currShadowElem->centerPosInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.y * currShadowElem->shadowMdfPtr->centerPos.x + currShadowElem->centerPosInWorldSpace.y;
            currShadowElem->centerPosInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.z * currShadowElem->shadowMdfPtr->centerPos.x + currShadowElem->centerPosInWorldSpace.z;
            currShadowElem->centerPosInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v2.x * currShadowElem->shadowMdfPtr->centerPos.y + currShadowElem->centerPosInWorldSpace.x;
            currShadowElem->centerPosInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v2.y * currShadowElem->shadowMdfPtr->centerPos.y + currShadowElem->centerPosInWorldSpace.y;
            currShadowElem->centerPosInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v2.z * currShadowElem->shadowMdfPtr->centerPos.y + currShadowElem->centerPosInWorldSpace.z;
            currShadowElem->centerPosInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v3.x * currShadowElem->shadowMdfPtr->centerPos.z + currShadowElem->centerPosInWorldSpace.x;
            currShadowElem->centerPosInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v3.y * currShadowElem->shadowMdfPtr->centerPos.z + currShadowElem->centerPosInWorldSpace.y;
            currShadowElem->centerPosInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v3.z * currShadowElem->shadowMdfPtr->centerPos.z + currShadowElem->centerPosInWorldSpace.z;

            switch (currShadowElem->shadowMdfPtr->shadowProjectionMode)
            {
            case 0:
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v1.x;
                vCoeff = objSize.x * vCoeff;
                uCoeff = objSize.y * ySizeFactor;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.z;
                uVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v2.x;
                uVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v2.y;
                uVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v2.z;
                currShadowElem->ZVectorInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v3.x;
                currShadowElem->ZVectorInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v3.y;
                currShadowElem->ZVectorInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v3.z;
                break;
            case 1:
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v1.x;
                vCoeff = objSize.x * vCoeff;
                uCoeff = objSize.z * ySizeFactor;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.z;
                uVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v3.x;
                uVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v3.y;
                uVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v3.z;
                currShadowElem->ZVectorInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v2.x;
                currShadowElem->ZVectorInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v2.y;
                currShadowElem->ZVectorInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v2.z;
                break;
            case 2:
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v2.x;
                vCoeff = objSize.y * vCoeff;
                uCoeff = objSize.z * ySizeFactor;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v2.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v2.z;
                uVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v3.x;
                uVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v3.y;
                uVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v3.z;
                currShadowElem->ZVectorInWorldSpace.x = currShadowElem->shadowMdfPtr->gao->matrices->v1.x;
                currShadowElem->ZVectorInWorldSpace.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.y;
                currShadowElem->ZVectorInWorldSpace.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.z;
                break;
            case 3:
                vCoeff = objSize.x * vCoeff;
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v1.x;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.z;
                uVectorPart1.x = vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.z - vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.y;
                uVectorPart1.y = vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.x - vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.z;
                uVectorPart1.z = vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.y - vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.x;
                MATH_NormalizeEqualVector(&uVectorPart1);
                currShadowElem->ZVectorInWorldSpace.x = (float)(uVectorPart1.z * vVectorPart1.y - uVectorPart1.y * vVectorPart1.z);
                currShadowElem->ZVectorInWorldSpace.y = vVectorPart1.z * uVectorPart1.x - uVectorPart1.z * vVectorPart1.x;
                currShadowElem->ZVectorInWorldSpace.z = uVectorPart1.y * vVectorPart1.x - vVectorPart1.y * uVectorPart1.x;
                dp = MATH_DotProduct(&currShadowElem->shadowMdfPtr->gao->matrices->v2, &uVectorPart1);
                if (dp < 0.0f)
                    dp = -dp;
                uCoeff = ((1.0f - dp) * objSize.z + dp * objSize.y) * ySizeFactor;  // linear interpolate
                break;
            case 4:
                vCoeff = objSize.y * vCoeff;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v2.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v2.z;
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v2.x;
                uVectorPart1.x = vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.z - vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.y;
                uVectorPart1.y = vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.x - vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.z;
                uVectorPart1.z = vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.y - vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.x;
                MATH_NormalizeEqualVector(&uVectorPart1);
                currShadowElem->ZVectorInWorldSpace.x = (float)(uVectorPart1.z * vVectorPart1.y - uVectorPart1.y * vVectorPart1.z);
                currShadowElem->ZVectorInWorldSpace.y = vVectorPart1.z * uVectorPart1.x - uVectorPart1.z * vVectorPart1.x;
                currShadowElem->ZVectorInWorldSpace.z = uVectorPart1.y * vVectorPart1.x - vVectorPart1.y * uVectorPart1.x;
                dp = MATH_DotProduct(&currShadowElem->shadowMdfPtr->gao->matrices->v1, &uVectorPart1);
                if (dp < 0.0f)
                    dp = -dp;
                uCoeff = ((1.0f - dp) * objSize.z + dp * objSize.x) * ySizeFactor; // linear interpolate
                break;
            case 5:
                vCoeff = objSize.z * vCoeff;
                vVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v3.y;
                vVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v3.z;
                vVectorPart1.x = currShadowElem->shadowMdfPtr->gao->matrices->v3.x;
                uVectorPart1.x = vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.z - vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.y;
                uVectorPart1.y = vVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.x - vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.z;
                uVectorPart1.z = vVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.y - vVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.x;
                MATH_NormalizeEqualVector(&uVectorPart1);
                currShadowElem->ZVectorInWorldSpace.x = (float)(uVectorPart1.z * vVectorPart1.y - uVectorPart1.y * vVectorPart1.z);
                currShadowElem->ZVectorInWorldSpace.y = vVectorPart1.z * uVectorPart1.x - uVectorPart1.z * vVectorPart1.x;
                currShadowElem->ZVectorInWorldSpace.z = uVectorPart1.y * vVectorPart1.x - vVectorPart1.y * uVectorPart1.x;
                dp = MATH_DotProduct(&currShadowElem->shadowMdfPtr->gao->matrices->v1, &uVectorPart1);
                if (dp < 0.0f)
                    dp = -dp;
                uCoeff = ((1.0f - dp) * objSize.y + dp * objSize.x) * ySizeFactor;  // linear interpolate
                break;
            case 6:
                uVectorPart2.x = currShadowElem->shadowVectorInWorldSpace.x;
                uVectorPart2.y = currShadowElem->shadowVectorInWorldSpace.y;
                uVectorPart2.z = currShadowElem->shadowVectorInWorldSpace.z;
                
                if (uVectorPart2.z < 0.0)
                    uVectorPart2.z = -uVectorPart2.z;
                
                objVLen = (float)sqrt(objSize.y * objSize.y + objSize.x * objSize.x);
                uCoeff = objVLen * ySizeFactor;
                ySizeFactor = uCoeff;
                vCoeff = (float)((sqrt(1.0f - uVectorPart2.z * uVectorPart2.z) * objSize.z + objVLen * uVectorPart2.z) * vCoeff);
                dp = MATH_DotProduct(&currShadowElem->shadowMdfPtr->gao->matrices->v3, &currShadowElem->shadowVectorInWorldSpace);
                                
                if (dp >= 0.99900001f || dp <= -0.99900001f)
                {
                    uVectorPart1.x = currShadowElem->shadowVectorInWorldSpace.z * currShadowElem->shadowMdfPtr->gao->matrices->v1.y - currShadowElem->shadowVectorInWorldSpace.y * currShadowElem->shadowMdfPtr->gao->matrices->v1.z;
                    uVectorPart1.y = currShadowElem->shadowMdfPtr->gao->matrices->v1.z * currShadowElem->shadowVectorInWorldSpace.x - currShadowElem->shadowMdfPtr->gao->matrices->v1.x * currShadowElem->shadowVectorInWorldSpace.z;
                    uVectorPart1.z = currShadowElem->shadowMdfPtr->gao->matrices->v1.x * currShadowElem->shadowVectorInWorldSpace.y - currShadowElem->shadowMdfPtr->gao->matrices->v1.y * currShadowElem->shadowVectorInWorldSpace.x;
                }
                else
                {
                    MATH_CrossProduct(&uVectorPart1, &currShadowElem->shadowMdfPtr->gao->matrices->v3, &currShadowElem->shadowVectorInWorldSpace);
                    uCoeff = ySizeFactor;
                }

                MATH_NormalizeEqualVector(&uVectorPart1);
                
                vVectorPart1.x = uVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.z - uVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.y;
                vVectorPart1.y = uVectorPart1.z * currShadowElem->shadowVectorInWorldSpace.x - uVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.z;
                vVectorPart1.z = uVectorPart1.x * currShadowElem->shadowVectorInWorldSpace.y - uVectorPart1.y * currShadowElem->shadowVectorInWorldSpace.x;
                currShadowElem->ZVectorInWorldSpace.x = uVectorPart1.y * vVectorPart1.z - uVectorPart1.z * vVectorPart1.y;
                currShadowElem->ZVectorInWorldSpace.y = uVectorPart1.z * vVectorPart1.x - vVectorPart1.z * uVectorPart1.x;
                currShadowElem->ZVectorInWorldSpace.z = vVectorPart1.y * uVectorPart1.x - uVectorPart1.y * vVectorPart1.x;
                break;
            default:
                uCoeff = ySizeFactor;
                break;
            }
            if ((currShadowElem->shadowMdfPtr->flags & 0x800) != 0)
            {
                MATH_VecInvert(&uVectorPart1, &uVectorPart1);
                MATH_VecInvert(&vVectorPart1, &vVectorPart1);
            }
            if ((currShadowElem->shadowMdfPtr->flags & 0x400) != 0)
            {
                uCoeffBackup = uCoeff;
                uCoeff = vCoeff;
                vCoeff = uCoeffBackup;
                vVectorPart1XBackup = vVectorPart1.x;
                vVectorPart1YBackup = vVectorPart1.y;
                vVectorPart1ZBackup = vVectorPart1.z;
                vVectorPart1.x = -uVectorPart1.x;
                vVectorPart1.y = -uVectorPart1.y;
                vVectorPart1.z = -uVectorPart1.z;
                uVectorPart2.y = vVectorPart1YBackup;
                uVectorPart2.z = vVectorPart1.z;
                uVectorPart2.x = vVectorPart1XBackup;
                uVectorPart1.x = vVectorPart1XBackup;
                uVectorPart1.y = vVectorPart1YBackup;
                uVectorPart1.z = vVectorPart1ZBackup;
            }

            udp = -MATH_DotProduct(&uVectorPart1, &currShadowElem->shadowVectorInWorldSpace);
            vdp = -MATH_DotProduct(&vVectorPart1, &currShadowElem->shadowVectorInWorldSpace);

            uVectorPart1.x = (udp * currShadowElem->shadowVectorInWorldSpace.x + uVectorPart1.x) * uCoeff;
            uVectorPart1.y = (udp * currShadowElem->shadowVectorInWorldSpace.y + uVectorPart1.y) * uCoeff;
            uVectorPart1.z = (udp * currShadowElem->shadowVectorInWorldSpace.z + uVectorPart1.z) * uCoeff;
            vVectorPart1.x = (vdp * currShadowElem->shadowVectorInWorldSpace.x + vVectorPart1.x) * vCoeff;
            vVectorPart1.y = (vdp * currShadowElem->shadowVectorInWorldSpace.y + vVectorPart1.y) * vCoeff;
            vVectorPart1.z = (vdp * currShadowElem->shadowVectorInWorldSpace.z + vVectorPart1.z) * vCoeff;

            if (currShadowElem->ZVectorInWorldSpace.x * currShadowElem->shadowVectorInWorldSpace.x
                + currShadowElem->shadowVectorInWorldSpace.z * currShadowElem->ZVectorInWorldSpace.z
                + currShadowElem->shadowVectorInWorldSpace.y * currShadowElem->ZVectorInWorldSpace.y < 0.0f)
            {
                currShadowElem->ZVectorInWorldSpace.x = -currShadowElem->ZVectorInWorldSpace.x;
                currShadowElem->ZVectorInWorldSpace.y = -currShadowElem->ZVectorInWorldSpace.y;
                currShadowElem->ZVectorInWorldSpace.z = -currShadowElem->ZVectorInWorldSpace.z;
            }

            MATH_NormalizeVector(&uVectorPart1Norm, &uVectorPart1);
            MATH_NormalizeVector(&vVectorPart1Norm, &vVectorPart1);

            uvNormDP = vVectorPart1Norm.x * uVectorPart1Norm.x + vVectorPart1Norm.z * uVectorPart1Norm.z + vVectorPart1Norm.y * uVectorPart1Norm.y;

            MATH_VecMultScalar(&uVectorPart2, &vVectorPart1Norm, MATH_VecLen(&uVectorPart1)* uvNormDP);
            MATH_VecMultScalar(&vVectorPart2, &uVectorPart1Norm, MATH_VecLen(&vVectorPart1)* uvNormDP);

            currShadowElem->UVectorInWorldSpace.x = uVectorPart1.x - uVectorPart2.x;
            currShadowElem->UVectorInWorldSpace.y = uVectorPart1.y - uVectorPart2.y;
            currShadowElem->UVectorInWorldSpace.z = uVectorPart1.z - uVectorPart2.z;
            currShadowElem->VVectorInWorldSpace.x = vVectorPart1.x - vVectorPart2.x;
            currShadowElem->VVectorInWorldSpace.y = vVectorPart1.y - vVectorPart2.y;
            currShadowElem->VVectorInWorldSpace.z = vVectorPart1.z - vVectorPart2.z;
            vecLen = (float)(sqrt(currShadowElem->VVectorInWorldSpace.x * currShadowElem->VVectorInWorldSpace.x + currShadowElem->VVectorInWorldSpace.z * currShadowElem->VVectorInWorldSpace.z + currShadowElem->VVectorInWorldSpace.y * currShadowElem->VVectorInWorldSpace.y));
            currShadowElem->coefficients.y = MATH_GetInverse(vecLen);
            currShadowElem->VVectorInWorldSpace.x = currShadowElem->coefficients.y * currShadowElem->VVectorInWorldSpace.x;
            currShadowElem->VVectorInWorldSpace.y = currShadowElem->coefficients.y * currShadowElem->VVectorInWorldSpace.y;
            currShadowElem->VVectorInWorldSpace.z = currShadowElem->coefficients.y * currShadowElem->VVectorInWorldSpace.z;
            vecLen = (float)(sqrt(currShadowElem->UVectorInWorldSpace.x * currShadowElem->UVectorInWorldSpace.x + currShadowElem->UVectorInWorldSpace.z * currShadowElem->UVectorInWorldSpace.z + currShadowElem->UVectorInWorldSpace.y * currShadowElem->UVectorInWorldSpace.y));
            currShadowElem->coefficients.x = MATH_GetInverse(vecLen);
            currShadowElem->UVectorInWorldSpace.x = currShadowElem->coefficients.x * currShadowElem->UVectorInWorldSpace.x;
            currShadowElem->UVectorInWorldSpace.y = currShadowElem->coefficients.x * currShadowElem->UVectorInWorldSpace.y;
            currShadowElem->UVectorInWorldSpace.z = currShadowElem->coefficients.x * currShadowElem->UVectorInWorldSpace.z;
            currShadowElem->coefficients.z = MATH_GetInverse(currShadowElem->ZDepth);
            
            currShadowElem->posTestVecMax.x = FLT_MAX;
            currShadowElem->posTestVecMax.y = FLT_MAX;
            currShadowElem->posTestVecMax.z = FLT_MAX;
            currShadowElem->posTestVecMin.x = FLT_MAX;
            currShadowElem->posTestVecMin.y = FLT_MAX;
            currShadowElem->posTestVecMin.z = FLT_MAX;
            
            bitMask = 31;
            for (j = 16 - 1; j != 0; j--)
            {
                shadowMaxX = currShadowElem->centerPosInWorldSpace.x;
                shadowMaxY = currShadowElem->centerPosInWorldSpace.y;
                shadowMaxZ = currShadowElem->centerPosInWorldSpace.z;

                if ((j & 1) != 0)
                {
                    shadowMaxX += uVectorPart1.x;
                    shadowMaxY += uVectorPart1.y;
                    shadowMaxZ += uVectorPart1.z;
                }
                else
                {
                    shadowMaxX -= uVectorPart1.x;
                    shadowMaxY -= uVectorPart1.y;
                    shadowMaxZ -= uVectorPart1.z;
                }
                if ((j & 2) != 0)
                {
                    shadowMaxX += vVectorPart1.x;
                    shadowMaxY += vVectorPart1.y;
                    shadowMaxZ += vVectorPart1.z;
                }
                else
                {
                    shadowMaxX -= vVectorPart1.x;
                    shadowMaxY -= vVectorPart1.y;
                    shadowMaxZ -= vVectorPart1.z;
                }
                if ((j & 4) != 0)
                {
                    shadowMaxX += currShadowElem->ZVectorInWorldSpace.x;
                    shadowMaxY += currShadowElem->ZVectorInWorldSpace.y;
                    shadowMaxZ += currShadowElem->ZVectorInWorldSpace.z;
                }
                else
                {
                    shadowMaxX -= currShadowElem->ZVectorInWorldSpace.x;
                    shadowMaxY -= currShadowElem->ZVectorInWorldSpace.y;
                    shadowMaxZ -= currShadowElem->ZVectorInWorldSpace.z;
                }
                if ((j & 8) != 0)
                {
                    shadowMaxX += (currShadowElem->ZDepth * currShadowElem->shadowVectorInWorldSpace.x);
                    shadowMaxY += (currShadowElem->ZDepth * currShadowElem->shadowVectorInWorldSpace.y);
                    shadowMaxZ += (currShadowElem->ZDepth * currShadowElem->shadowVectorInWorldSpace.z);
                }

                for (k = 0; k < 5; k++) {
                    if (planes[k].z * shadowMaxZ + shadowMaxX * planes[k].x + shadowMaxY * planes[k].y - planeDPs[k] < 0.0f)
                    {
                        bitMask &= ~(1 << k);
                    }
                }

                if (shadowMaxX < currShadowElem->posTestVecMax.x)
                    currShadowElem->posTestVecMax.x = shadowMaxX;
                if (shadowMaxY < currShadowElem->posTestVecMax.y)
                    currShadowElem->posTestVecMax.y = shadowMaxY;
                if (shadowMaxZ < currShadowElem->posTestVecMax.z)
                    currShadowElem->posTestVecMax.z = shadowMaxZ;
                if (shadowMaxX > currShadowElem->posTestVecMin.x)
                    currShadowElem->posTestVecMin.x = shadowMaxX;
                if (shadowMaxY > currShadowElem->posTestVecMin.y)
                    currShadowElem->posTestVecMin.y = shadowMaxY;
                if (shadowMaxZ > currShadowElem->posTestVecMin.z)
                    currShadowElem->posTestVecMin.z = shadowMaxZ;
            } 

            if (!bitMask)
                currShadowElem->shadowMdfPtr->flags &= ~0x20000;
        }
}