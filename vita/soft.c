#include "cameraengine.h"
#include "memory.h"
#include "gdi.h"
#include "materialanddraw.h"
#include "modifiers/xmenmodifier.h"
#include "time.h"
#include "soft.h"
#include "water.h"
#include "couleurs.h"
#ifdef __vita__
#include "vita/calculs.h"
#endif

tZlistStruct* SOFT_gpc_BigBufferZlists = SOFT_gpc_BigBufferOnStack.zlists;
tBigBufferStruct* SOFT_gpc_BigBuffer = &SOFT_gpc_BigBufferOnStack;
tZListElemDataStruct* zListData = &(SOFT_gpc_BigBufferOnStack.ZListElemData);

void SOFT_MatrixStack_Reset(tMatrixStackStruct* mts, Mtx4x4* mtx)
{
    if (mts && mts->MaxElemNum)
    {
        if (mtx)
        {
            if (mts->elems != mtx)
            {
                memcpy(mts->elems, mtx, sizeof(Mtx4x4));
                mts->currElemNum = 0;
                mts->actMatrixElem = mts->elems;
                return;
            }
        }
        else
        {
            MATH_SetIdentityMatrix(mts->elems);
        }
        mts->currElemNum = 0;
        mts->actMatrixElem = mts->elems;
    }
}

void SOFT_l_MatrixStack_Create(tMatrixStackStruct* mts, int num)
{
    uint16_t tmpNum;
    Mtx4x4* mtxArray;

    tmpNum = num;
    if (num > 0 && mts)
    {
        mtxArray = MATH_Matrix_AllocArray(num);
        mts->elems = mtxArray;
        if (!mtxArray)
            tmpNum = 0;
        mts->MaxElemNum = tmpNum;
        SOFT_MatrixStack_Reset(mts, 0);
    }
}

int SOFT_l_MatrixStack_Push(tMatrixStackStruct* mts, Mtx4x4* mtx)
{
    if (mts->currElemNum + 2 == mts->MaxElemNum)
        return 0;
    
    MATH_MulMatrixMatrix(mts->actMatrixElem + 1, mtx, mts->actMatrixElem);
    ++mts->actMatrixElem;
    
    mts->actMatrixElem->w = 1.0f;
    
    return ++mts->currElemNum;
}

int SOFT_l_MatrixStack_Pop(tMatrixStackStruct* mts)
{
    uint16_t ret;

    ret = mts->currElemNum;
    if (!mts->currElemNum)
        return 0;
    
    --mts->actMatrixElem;    
    --mts->currElemNum;
    
    return ret;
}

void SOFT_Project(Vec3* dstVecs, Vec3* srcVecs, int verticesNum, tDDContainerStruct* cam)
{
    int i;
    float invVal;
   
    if ((cam->cam.flags & 1) != 0)
    {
        for (i = 0; i < verticesNum; i++)
        {
            invVal = MATH_GetInverse(srcVecs[i].z);
            dstVecs[i].x = cam->cam.centerX + (srcVecs[i].x * cam->cam.factorX * invVal);
            dstVecs[i].y = cam->cam.centerY - (srcVecs[i].y * cam->cam.factorY * invVal);
            dstVecs[i].z = invVal;
        }
    }
    else
    {
        for (i = 0; i < verticesNum; i++)
        {
            invVal = MATH_GetInverse(srcVecs[i].z);
            dstVecs[i].x = cam->cam.centerX + (srcVecs[i].x * cam->cam.factorX);
            dstVecs[i].y = cam->cam.centerY - (srcVecs[i].y * cam->cam.factorY);
            dstVecs[i].z = invVal;
        }
    }
}

void SOFT_TransformAndProject(Vec3* dstVecs, Vec3* srcVecs, int verticesNum, tDDCamStruct* cam)
{
    int i;
    float invVal;

    if ((cam->flags & 1) != 0)
    {
        for (i = 0; i < verticesNum; i++)
        {
            MATH_TransformVertex(&dstVecs[i], cam->viewMtxPtr_setInGRORender, &srcVecs[i]);
            if (dstVecs[i].z > 0.0f)
            {
                invVal = MATH_GetInverse(dstVecs[i].z);
                dstVecs[i].x = cam->centerX + cam->factorX * dstVecs[i].x * invVal;
                dstVecs[i].y = cam->centerY - cam->factorY * dstVecs[i].y * invVal;
                dstVecs[i].z = invVal;
            }
            else
            {
                dstVecs[i].x = (float)INT_MAX;
                dstVecs[i].y = (float)INT_MAX;
            }
        }
    }
    else
    {
        for (i = 0; i < verticesNum; i++)
        {
            MATH_TransformVertex(&dstVecs[i], cam->viewMtxPtr_setInGRORender, &srcVecs[i]);
            dstVecs[i].x = cam->centerX + cam->factorX * dstVecs[i].x;
            dstVecs[i].y = cam->centerY - cam->factorY * dstVecs[i].y;
            dstVecs[i].z = MATH_GetInverse(dstVecs[i].z);
        }
    }
}

/* Which of a list's 16384 places hold something: the list is gone through once a picture, eight times over, to find a
   few hundred of them. Only the eight lists themselves are drawn (GFX_Explode has another one, out of the array). */
extern int VIT_gi_Ab;           /* vita/essai.c */
static uint32_t zlist_used[8][512];

static uint32_t* SOFT_l_Used(const tZlistStruct* list)
{
    int i;

    for (i = 0; i < 8; i++)
        if (list == &SOFT_gpc_BigBufferZlists[i])
            return zlist_used[i];
    return NULL;
}

static void SOFT_l_Use(int place)
{
    uint32_t* const used = SOFT_l_Used(p_Current_SOFT_gst_ZList);

    if (used)
        used[place >> 5] |= 1u << (place & 31);
}

/* The next place in use from this one on, the last left out if there is none. */
static int SOFT_l_NextUsed(const uint32_t* used, int place, int last)
{
    uint32_t bits;

    if (place > last)
        return last + 1;
    bits = used[place >> 5] >> (place & 31);
    if (bits)
        return place + __builtin_ctz(bits);
    for (place = (place >> 5) + 1; place <= last >> 5; place++)
        if (used[place])
            return (place << 5) + __builtin_ctz(used[place]);
    return last + 1;
}

void SOFT_ZList_Clear()
{
    int i;
    
    for (i = 8; i > 0; i--)
    {
        p_Current_SOFT_gst_ZList = &SOFT_gpc_BigBufferZlists[i - 1];
        p_Current_SOFT_gst_ZList->maxZ = 0;
        p_Current_SOFT_gst_ZList->minZ = 16384;
    }

    zListData->currPtr = zListData->elems;
    zListData->currMeshOffset = zListData->meshElems;
    zListData->currObjOffset = zListData->objElems;
}

void SOFT_ZList_Init()
{
    int i;

    MEM_gp_AllocTmpNext = &SOFT_gpc_BigBufferOnStack.data1LightColors[44];
    MEM_gp_AllocTmpFirst = &SOFT_gpc_BigBufferOnStack.data1LightColors[44];
    MEM_gp_AllocTmpLast = &SOFT_gpc_BigBufferOnStack.lastElem;// + 2c van a végéig, teháét ez az egész 44-gyel van eltolva a 0x10 (data1-tõl)

    for (i = 8; i > 0; i--)
    {
        p_Current_SOFT_gst_ZList = &SOFT_gpc_BigBufferZlists[i - 1];
        memset(&SOFT_gpc_BigBufferZlists[i - 1], 0, sizeof(tZlistStruct));
        memset(zlist_used[i - 1], 0, sizeof(zlist_used[i - 1]));
    }
    
    SOFT_ZList_Clear();
    
    memset(&ZList_Obj, 0, sizeof(tGEOGRO)); // TODO FIXME: 92 vs 96
    
    ZList_Obj.vertexNum = 3;
    ZList_Obj.uvNum = 3;
    ZList_Obj.triangleChunks = &ZList_Element;
    ZList_Obj.triangleChunkCount = 1;
    ZList_Obj.vertices = ZList_Points;
    ZList_Obj.UVs = ZListUVs;
    ZList_Obj.vertexColors = ZListVertexColors;
    ZList_Obj.intf = &GRO_gast_Interface[1];
    ZList_Element.triangleChunkElems = &ZListTriangleChunkElem;
    ZList_Element.materialNum = 0;
    ZList_Element.triangleNum = 1;
    ZList_Element.MRMUVIndexElems = NULL;
    ZList_Element.triangleStripBlock = NULL;
    ZList_Element.MRMUVIndices = NULL;
    ZList_Element.MRMUVIndicesNum = 0;
    ZListTriangleChunkElem.v1 = 0;
    ZListTriangleChunkElem.v2 = 1;
    ZListTriangleChunkElem.v3 = 2;
    ZListTriangleChunkElem.uv1 = 0;
    ZListTriangleChunkElem.uv2 = 1;
    ZListTriangleChunkElem.uv3 = 2;
    ZList_Locked = FALSE;
}

void SOFT_ZList_Lock()
{
    ZList_Locked = TRUE;
}

void SOFT_ZList_Unlock()
{
    ZList_Locked = FALSE;
}

void SOFT_TransformInComputingBuffer(tBigBufferStruct* bigBuf, Vec3* vertices, int vertexNum, tDDContainerStruct* container)
{
    int i;
    Vec3* buffer = (Vec3*)bigBuf->data6;

    for (i = 0; i < vertexNum; i++) {
        MATH_TransformVertex(&buffer[i], container->cam.viewMtxPtr_setInGRORender, &vertices[i]);
    }
}

#ifdef __vita__
/* What is sorted to be blended is drawn in the space of the eye, the triangles of all the objects together, and the picture
   between two of the game's (gxm_render.cpp) had it all stand still in the world: the flames and the windows of a ship that
   goes with the camera stayed behind it. Where each triangle was in the frame before is kept with it here, by the matrix
   its object had then; an object that was not there stands still in the world. */
#define SOFT_PLACES 256
#define SOFT_JUMP 6.0f                  /* metres in one frame, both in the world and before the eye: put somewhere else */
typedef struct { const void* gao; const void* geo; int rank; Mtx4x4 mtx; Vec3 middle; } tSoftPlace;
static tSoftPlace soft_places[2][SOFT_PLACES];
static int soft_placeNum[2], soft_side, soft_picture;
static Mtx4x4 soft_cameras[2];          /* the world before the eye */
static int soft_cameraKnown[2];
static Vec3 soft_ride;                  /* the effect being added goes with the camera: from now to the frame before */
static int soft_rides;                  /* 1: by soft_ride, 2: with a solid object, by soft_solidNow (from the eye to it) then soft_solidWas */
#define SOFT_SOLIDS 384
typedef struct { const void* gao; Mtx4x4 mtx; } tSoftSolid;
static tSoftSolid soft_solids[2][SOFT_SOLIDS];
static int soft_solidNum[2], soft_solidSide, soft_solidPicture;
static Mtx4x4 soft_solidNow, soft_solidWas;
static const void* soft_solidGao;
void DBG_OutputDebugString(const char* text);
/* Where flames were seen riding, on which object: one that is relit or coughs is known by its place there. */
#define SOFT_MOUNTS 16
typedef struct { const void* gao; Vec3 own; int picture; } tSoftMount;
static tSoftMount soft_mounts[SOFT_MOUNTS];
static Vec3 soft_was[1024][3], soft_batch[768 + 3];
const Vec3* SOFT_gpst_Was;              /* for each vertex of the sorted triangles being drawn, or NULL */
extern volatile int pf_between_off;

static float SOFT_l_f_Apart(const Vec3* a, const Vec3* b)
{
    const float x = a->x - b->x, y = a->y - b->y, z = a->z - b->z;

    return x * x + y * y + z * z;
}

/* Every object about to be drawn, before the eye. */
void SOFT_Solid(const void* gao, const Mtx4x4* view)
{
    const int picture = gpst_DX_stDD->rasters[4].kind;

    if (picture != soft_solidPicture)
    {
        soft_solidSide ^= 1;
        soft_solidNum[soft_solidSide] = 0;
        if (picture != soft_solidPicture + 1)
            soft_solidNum[soft_solidSide ^ 1] = 0;
        soft_solidPicture = picture;
    }
    if (soft_solidNum[soft_solidSide] < SOFT_SOLIDS)
    {
        tSoftSolid* const p = &soft_solids[soft_solidSide][soft_solidNum[soft_solidSide]++];

        p->gao = gao; p->mtx = *view;
    }
}

/* The object nearest to an effect, when it goes with the camera too: the reactor under its flame. The flame lies on the
   rim to the centimetre, and its own middle trembles more than that. */
static int SOFT_l_b_OnSolid(const Vec3* middle, float still)
{
    const tSoftSolid *part = NULL, *was = NULL;
    float nearest = 4.0f * 4.0f;
    int i;

    if (soft_solidPicture != soft_picture)
        return 0;
    for (i = 0; i < soft_solidNum[soft_solidSide]; i++)
    {
        const float far = SOFT_l_f_Apart(&soft_solids[soft_solidSide][i].mtx.Pos, middle);

        if (far < nearest)
            nearest = far, part = &soft_solids[soft_solidSide][i];
    }
    for (i = 0; part && i < soft_solidNum[soft_solidSide ^ 1] && !was; i++)
        if (soft_solids[soft_solidSide ^ 1][i].gao == part->gao)
            was = &soft_solids[soft_solidSide ^ 1][i];
    if (!was || SOFT_l_f_Apart(&was->mtx.Pos, &part->mtx.Pos) >= still)
        return 0;
    MATH_InvertMatrix(&soft_solidNow, (Mtx4x4*)&part->mtx);
    soft_solidWas = was->mtx;
    soft_solidGao = part->gao;
    return 1;
}

/* seen: the effect before the eye rides soft_solidGao, remember it. Otherwise: did one ride there within the last second? */
static int SOFT_l_b_Mount(const Vec3* middle, int seen)
{
    tSoftMount* at = &soft_mounts[0];
    Vec3 own;
    int i;

    MATH_TransformVertex(&own, &soft_solidNow, (Vec3*)middle);
    for (i = 0; i < SOFT_MOUNTS; i++)
    {
        tSoftMount* const m = &soft_mounts[i];

        if (m->gao == soft_solidGao && SOFT_l_f_Apart(&m->own, &own) < 0.75f * 0.75f)
        {
            if (seen)
                m->own = own, m->picture = soft_picture;
            return (unsigned)(soft_picture - m->picture) < 30;
        }
        if (m->picture < at->picture)
            at = m;
    }
    if (seen)
        at->gao = soft_solidGao, at->own = own, at->picture = soft_picture;
    return seen;
}

/* The effects (gfx.c) all come under one object that stands for them, their points already in the world: a reactor's flame,
   made again at each frame, is only known by its place before the eye. The one that hardly moved there, when what stands
   still went by, goes with the camera. */
static void SOFT_l_Effect(tSoftPlace* p, const Mtx4x4* now)
{
    const tGEOGRO* const geo = p->geo;
    Vec3 middle = { 0.0f, 0.0f, 0.0f }, still;
    const tSoftPlace* best = NULL;
    float nearest, limit;
    int i;

    for (i = 0; i < geo->vertexNum; i++)
    {
        middle.x += gpst_DX_stDD->verticesCurrent[i].x;
        middle.y += gpst_DX_stDD->verticesCurrent[i].y;
        middle.z += gpst_DX_stDD->verticesCurrent[i].z;
    }
    middle.x /= geo->vertexNum; middle.y /= geo->vertexNum; middle.z /= geo->vertexNum;
    MATH_TransformVertex(&p->middle, (Mtx4x4*)now, &middle);
    SOFT_StillWas(&still, &p->middle);
    nearest = SOFT_l_f_Apart(&still, &p->middle);
    if (nearest < 0.05f * 0.05f)
        return;
    limit = nearest *= 0.3f * 0.3f;
    for (i = 0; i < soft_placeNum[soft_side ^ 1]; i++)
    {
        const tSoftPlace* const was = &soft_places[soft_side ^ 1][i];
        const float far = SOFT_l_f_Apart(&was->middle, &p->middle);

        if (was->gao == p->gao && was->geo == p->geo && far < nearest)
            nearest = far, best = was;
    }
    if (SOFT_l_b_OnSolid(&p->middle, limit) && SOFT_l_b_Mount(&p->middle, best != NULL))
        soft_rides = 2;
    else if (best)
        soft_rides = 1;
    else
        return;
    if (!best)
    {
        static int told;

        if (told++ < 20)
            DBG_OutputDebugString("SOFT: a flame kept on its reactor\n");
        return;
    }
    soft_ride.x = best->middle.x - p->middle.x;
    soft_ride.y = best->middle.y - p->middle.y;
    soft_ride.z = best->middle.z - p->middle.z;
}

/* The object whose triangles are about to be added: its matrix in the frame before, or NULL. */
const Mtx4x4* SOFT_pst_PlaceWas(const void* gao, const void* geo)
{
    const int picture = gpst_DX_stDD->rasters[4].kind;
    const Mtx4x4* const now = gpst_DX_stDD->ct.cam.viewMtxPtr_setInGRORender;
    const tSoftPlace* was = NULL;
    Vec3 still;
    int rank = 0, i;

    if (picture != soft_picture)
    {
        soft_side ^= 1;
        soft_placeNum[soft_side] = 0;
        soft_cameraKnown[soft_side ^ 1] &= picture == soft_picture + 1;
        if (picture != soft_picture + 1)
            soft_placeNum[soft_side ^ 1] = 0;
        soft_cameras[soft_side] = gpst_DX_stDD->ct.cam.cameraMtx;
        soft_cameraKnown[soft_side] = 1;
        soft_picture = picture;
    }
    soft_rides = 0;
    for (i = 0; i < soft_placeNum[soft_side]; i++)
        rank += soft_places[soft_side][i].gao == gao && soft_places[soft_side][i].geo == geo;
    if (soft_placeNum[soft_side] < SOFT_PLACES)
    {
        tSoftPlace* const p = &soft_places[soft_side][soft_placeNum[soft_side]++];

        p->gao = gao; p->geo = geo; p->rank = rank; p->mtx = *now;
        if (gao == GFX_gpst_GO && geo == GFX_gpst_Geo && GFX_gpst_Geo->vertexNum > 0)
            SOFT_l_Effect(p, now);
    }
    for (i = 0; i < soft_placeNum[soft_side ^ 1] && !was; i++)
    {
        const tSoftPlace* const p = &soft_places[soft_side ^ 1][i];

        if (p->gao == gao && p->geo == geo && p->rank == rank)
            was = p;
    }
    if (!was)
        return NULL;
    SOFT_StillWas(&still, &now->Pos);
    return SOFT_l_f_Apart(&was->mtx.Pos, &now->Pos) < SOFT_JUMP * SOFT_JUMP
           || SOFT_l_f_Apart(&was->mtx.Pos, &still) < SOFT_JUMP * SOFT_JUMP ? &was->mtx : NULL;
}

/* Where a point before the eye was if it stands still in the world. */
void SOFT_StillWas(Vec3* was, const Vec3* now)
{
    Vec3 world;

    if (!soft_cameraKnown[soft_side ^ 1])
    {
        *was = *now;
        return;
    }
    MATH_TransformVertex(&world, &gpst_DX_stDD->ct.cam.objectMtx, (Vec3*)now);
    MATH_TransformVertex(was, &soft_cameras[soft_side ^ 1], &world);
}

/* The three corners of a triangle just added, as the object has them (own) and before the eye (now). */
void SOFT_TriangleWas(const struct sZListElem* node, const Mtx4x4* was, const Vec3* own, int a, int b, int c, const Vec3* now)
{
    Vec3* const out = soft_was[node - zListData->elems];

    if (soft_rides == 2)
    {
        MATH_TransformVertex(&out[0], &soft_solidNow, (Vec3*)&now[a]);
        MATH_TransformVertex(&out[1], &soft_solidNow, (Vec3*)&now[b]);
        MATH_TransformVertex(&out[2], &soft_solidNow, (Vec3*)&now[c]);
        MATH_TransformVertex(&out[0], &soft_solidWas, &out[0]);
        MATH_TransformVertex(&out[1], &soft_solidWas, &out[1]);
        MATH_TransformVertex(&out[2], &soft_solidWas, &out[2]);
    }
    else if (soft_rides)
    {
        out[0].x = now[a].x + soft_ride.x; out[0].y = now[a].y + soft_ride.y; out[0].z = now[a].z + soft_ride.z;
        out[1].x = now[b].x + soft_ride.x; out[1].y = now[b].y + soft_ride.y; out[1].z = now[b].z + soft_ride.z;
        out[2].x = now[c].x + soft_ride.x; out[2].y = now[c].y + soft_ride.y; out[2].z = now[c].z + soft_ride.z;
    }
    else if (was)
    {
        MATH_TransformVertex(&out[0], (Mtx4x4*)was, (Vec3*)&own[a]);
        MATH_TransformVertex(&out[1], (Mtx4x4*)was, (Vec3*)&own[b]);
        MATH_TransformVertex(&out[2], (Mtx4x4*)was, (Vec3*)&own[c]);
    }
    else
    {
        SOFT_StillWas(&out[0], &now[a]);
        SOFT_StillWas(&out[1], &now[b]);
        SOFT_StillWas(&out[2], &now[c]);
    }
}
#endif

static void SOFT_l_DrawSorted(void)
{
#ifdef __vita__
    SOFT_gpst_Was = pf_between_off ? NULL : soft_batch;
#endif
    MAT_DrawIndexedTriangle(GFX_gpst_Geo, ZList_Mat, GFX_gpst_Geo->triangleChunks);
#ifdef __vita__
    SOFT_gpst_Was = NULL;
#endif
}

struct sZListElem* SOFT_pst_ZList_AddNode(float z, int num, int isObject)
{
    tZListElem* ret;
    int zListGroup;

    if (zListData->currPtr >= &zListData->elems[1023] || ZList_Locked)
        return NULL;

    if (z < 0.0f)
    {
        if (isObject != 1)
            return NULL;
        
        z = 0.0f;
    }

    zListGroup = (*((uint32_t *)&z)) >> 17;
    
    if (zListGroup >= 16384)
        return NULL;
    
    if (p_Current_SOFT_gst_ZList->minZ > zListGroup)
        p_Current_SOFT_gst_ZList->minZ = zListGroup;

    if (p_Current_SOFT_gst_ZList->maxZ < zListGroup)
        p_Current_SOFT_gst_ZList->maxZ = zListGroup;

    if (!isObject)
    {
        if ((char*)zListData->objElems > (char*)zListData->currMeshOffset) // a meshelems után az objelems jön, szóval ha megtelt a meshElems, akkor a currMeshOffset rálóg az objelemsre. Ezzel nézi meg ohgy megtelt-e
        {
            zListData->currPtr->data = zListData->currMeshOffset;
            zListData->currMeshOffset += num;
            SOFT_l_Use(zListGroup);
            zListData->currPtr->currZElemGroup = p_Current_SOFT_gst_ZList->zElemGroup[zListGroup];
            p_Current_SOFT_gst_ZList->zElemGroup[zListGroup] = zListData->currPtr;
            ret = zListData->currPtr;
            zListData->currPtr = ret + 1;
            return ret;
        }
        return NULL;
    }

    if (isObject == 1)
    {
        if ((char*)&zListData[1] > (char*)zListData->currObjOffset) // ezzel azt nézi meg, hogy mivel az objElems amire az objoffset mutat nem nagyobb-e mint az egé struktúra. Az objElems a struktúravégén van, szóval ha már több nem fér bele akkor túllóg a struktúrán
        {
            zListData->currPtr->data = zListData->currObjOffset;
            ++zListData->currObjOffset;
            SOFT_l_Use(zListGroup);
            zListData->currPtr->currZElemGroup = p_Current_SOFT_gst_ZList->zElemGroup[zListGroup];
            p_Current_SOFT_gst_ZList->zElemGroup[zListGroup] = zListData->currPtr;
            ret = zListData->currPtr;
            zListData->currPtr = ret + 1;
            return ret;
        }
        return NULL;
    }

    ret = zListData->currPtr;
    zListData->currPtr = ret + 1;
    return ret;
}

void SOFT_AddCurrentObjectInZList(struct sGdi_DisplayData* dd, struct sGameObjectMain* gao)
{
    tZListElem* zle;
    tZListObjElem* zleObj;

    if ((dd->flags & 0x1000) == 0)
    {
        zle = SOFT_pst_ZList_AddNode((1.0f / dd->matrixStack.actMatrixElem->Pos.z), 1, TRUE);
        if (zle)
        {
            zle->renderingFlags = dd->drawMaskAllowedStuffCurrent;
            zleObj = (tZListObjElem*)zle->data;
            zleObj->gao = gao;

            if (&zleObj->worldMtx != dd->matrixStack.actMatrixElem)
                memcpy(&zleObj->worldMtx, dd->matrixStack.actMatrixElem, sizeof(Mtx4x4));

            if (&zleObj->gaoMatrix != dd->currTargetGao->matrices)
                memcpy(&zleObj->gaoMatrix, dd->currTargetGao->matrices, sizeof(Mtx4x4));
        }
        dd->flags |= 0x1000;
    }
}

void SOFT_pst_InitSpecularColors(int num)
{
    memset(gpst_DX_stDD->bigBuffer->data2SpecularColors, 0, sizeof(uint32_t) * num);
    gpst_DX_stDD->bigBuffer->flags |= 0x4;
}

void SOFT_ComputeSpecularVectors(tGEOGRO* gro)
{
    Vec3* specularVecs;
    float tmp;
    float invLen;
    Vec3 transformedPos;
    Vec3 localPos;
    Mtx4x4 invMtx;
    unsigned int i;

    PRO_QPC_StartTime(9);
    transformedPos.z = 0.0f;
    transformedPos.y = 0.0f;
    transformedPos.x = 0.0f;

    MATH_InvertMatrix(&invMtx, gpst_DX_stDD->matrixStack.actMatrixElem);
    MATH_TransformVertex(&transformedPos, &invMtx, &transformedPos);
    GEO_UseNormals(gro);

    specularVecs = (Vec3*)gpst_DX_stDD->bigBuffer->data8SpecularVectors;

#ifdef __vita__
    CAL_Specular(gpst_DX_stDD->verticesCurrent, gro->normals, specularVecs, &transformedPos,
                 (gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x8000) == 0, gro->vertexNum);
#else
    if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x8000) != 0)
    {
        for (i = 0; i < gro->vertexNum; i++)
        {
            localPos.x = gpst_DX_stDD->verticesCurrent[i].x - transformedPos.x;
            localPos.y = gpst_DX_stDD->verticesCurrent[i].y - transformedPos.y;
            localPos.z = gpst_DX_stDD->verticesCurrent[i].z - transformedPos.z;
            invLen = MATH_GetInverseSqrt(localPos.z * localPos.z + localPos.y * localPos.y + localPos.x * localPos.x);
            tmp = (localPos.z * gro->normals[i].z + localPos.y * gro->normals[i].y + localPos.x * gro->normals[i].x) * -1.9f;
            specularVecs[i].x = (tmp * gro->normals[i].x + localPos.x) * invLen;
            specularVecs[i].y = (tmp * gro->normals[i].y + localPos.y) * invLen;
            specularVecs[i].z = (tmp * gro->normals[i].z + localPos.z) * invLen;
        }
    }
    else
    {
        for (i = 0; i < gro->vertexNum; i++)
        {
            localPos.x = -gpst_DX_stDD->verticesCurrent[i].x - transformedPos.x;
            localPos.y = gpst_DX_stDD->verticesCurrent[i].y - transformedPos.y;
            localPos.z = gpst_DX_stDD->verticesCurrent[i].z - transformedPos.z;
            invLen = MATH_GetInverseSqrt(localPos.z * localPos.z + localPos.y * localPos.y + localPos.x * localPos.x);
            tmp = (localPos.z * gro->normals[i].z - localPos.x * gro->normals[i].x + localPos.y * gro->normals[i].y) * -1.9f;
            specularVecs[i].x = -((-tmp * gro->normals[i].x + localPos.x) * invLen);
            specularVecs[i].y =   ( tmp * gro->normals[i].y + localPos.y) * invLen;
            specularVecs[i].z =   ( tmp * gro->normals[i].z + localPos.z) * invLen;
        }
    }
#endif

    gpst_DX_stDD->bigBuffer->flags |= 0x1;
    PRO_QPC_RecordTimeDecRef(9);
}

Vec3* SOFT_pst_GetSpecularVectors()
{
    if ((gpst_DX_stDD->bigBuffer->flags & 1) == 0)
    {
        if (!gpst_DX_stDD->GROGEO)
            return NULL;
        SOFT_ComputeSpecularVectors(gpst_DX_stDD->GROGEO);
    }

    return (Vec3*)gpst_DX_stDD->bigBuffer->data8SpecularVectors;
}

void SOFT_ZList_Draw()
{
    tZListElem** ppCurrZElem, **ppLastZElem;
    tZListElem* pCurrZElem;
    tGameObjectMain* currGao;
    Mtx4x4* matricesBackup;
    tGEOGRO* groGeneric;
    tZlistStruct* const list = p_Current_SOFT_gst_ZList;
    uint32_t* const used = SOFT_l_Used(list);
    const int lastPlace = list->maxZ, bySteps = !VIT_gi_Ab || !used;

    PRO_QPC_StartTime(13);
    
    gpst_DX_stDD->flags |= 0x4;

    ppLastZElem = &p_Current_SOFT_gst_ZList->zElemGroup[p_Current_SOFT_gst_ZList->maxZ];

    if (p_Current_SOFT_gst_ZList->maxZ >= p_Current_SOFT_gst_ZList->minZ)
    {
        for (ppCurrZElem = &p_Current_SOFT_gst_ZList->zElemGroup[p_Current_SOFT_gst_ZList->minZ]; ppCurrZElem <= ppLastZElem; ppCurrZElem++)
        {
            if (!bySteps)
            {
                const int place = SOFT_l_NextUsed(used, (int)(ppCurrZElem - list->zElemGroup), lastPlace);

                if (place > lastPlace)
                    break;
                ppCurrZElem = &list->zElemGroup[place];
            }
            pCurrZElem = *ppCurrZElem;
            if (pCurrZElem)
            {
                do
                {
                    if ((char*)pCurrZElem->data >= (char*)zListData->objElems) // check type by offset in struct
                    {
                        if (ZList_V != GFX_gpst_Geo->vertices)
                        {
                            GFX_gpst_Geo->vertexNum = (uint32_t)(ZList_V - GFX_gpst_Geo->vertices);
                            GFX_gpst_Geo->uvNum = (uint32_t)(ZList_UVs - GFX_gpst_Geo->UVs);
                            GFX_gpst_Geo->triangleChunks->triangleNum = (uint32_t)(ZList_T - GFX_gpst_Geo->triangleChunks->triangleChunkElems);
                            gpst_DX_stDD->verticesCurrent = GFX_gpst_Geo->vertices;
                            SOFT_l_DrawSorted();
                            ZList_T = GFX_gpst_Geo->triangleChunks->triangleChunkElems;
                            ZList_V = GFX_gpst_Geo->vertices;
                            ZList_UVs = GFX_gpst_Geo->UVs;
                            ZList_RLIs = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
                        }

                        ++gpst_DX_stDD->rasters[11].valueFloat;

                        currGao = ((tZListObjElem*)(pCurrZElem->data))->gao;
                        gpst_DX_stDD->drawMaskAllowedStuffCurrent = pCurrZElem->renderingFlags;
                        SOFT_l_MatrixStack_Push(&gpst_DX_stDD->matrixStack, &(((tZListObjElem*)(pCurrZElem->data))->worldMtx));
                        gpst_DX_stDD->ct.cam.viewMtxPtr_setInGRORender = gpst_DX_stDD->matrixStack.actMatrixElem;
                        gpst_DX_stDD->bigBuffer->flags &= ~0x1;
                        gpst_DX_stDD->currTargetGao = currGao;
                        matricesBackup = currGao->matrices;
                        currGao->matrices = &(((tZListObjElem*)(pCurrZElem->data))->gaoMatrix);

                        if ((currGao->flags & 0x4000) != 0
                            && ((gpst_DX_stDD->extraMaterialToGeo = currGao->basic->extraMaterial,
                                groGeneric = (tGEOGRO*)((tGameObjectVisualObject*)(currGao->basic->actorObjectOrVisualObject))->GROGEOOrSomethingElse,
                                   groGeneric->intf->id == 8)
                                || groGeneric->intf->id == 1
                                || groGeneric->intf->id == 11))
                        {
                            gpst_DX_stDD->SetViewMatrix(&(((tZListObjElem*)(pCurrZElem->data))->worldMtx));
                            i_Identity = FALSE;
                            groGeneric->intf->Render(currGao);
                            COL_Drop();
                            ZList_T = GFX_gpst_Geo->triangleChunks->triangleChunkElems;
                            ZList_V = GFX_gpst_Geo->vertices;
                            ZList_UVs = GFX_gpst_Geo->UVs;
                            ZList_RLIs = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
                        }

                        gpst_DX_stDD->flags &= ~0x400;
                        SOFT_l_MatrixStack_Pop(&gpst_DX_stDD->matrixStack);
                        currGao->matrices = matricesBackup;
                    }
                    else
                    {

                        ++gpst_DX_stDD->rasters[12].valueFloat;

                        if (pCurrZElem->renderingFlags != gpst_DX_stDD->drawMaskAllowedStuffCurrent
                            || ZList_Mat != pCurrZElem->geomat
                            || ZList_V - GFX_gpst_Geo->vertices >= 768)
                        {
                            if (ZList_V != GFX_gpst_Geo->vertices)
                            {
                                GFX_gpst_Geo->vertexNum = (uint32_t)(ZList_V - GFX_gpst_Geo->vertices);
                                GFX_gpst_Geo->uvNum = (uint32_t)(ZList_UVs - GFX_gpst_Geo->UVs);
                                GFX_gpst_Geo->triangleChunks->triangleNum = (uint32_t)(ZList_T - GFX_gpst_Geo->triangleChunks->triangleChunkElems);
                                gpst_DX_stDD->verticesCurrent = GFX_gpst_Geo->vertices;
                                SOFT_l_DrawSorted();
                                ZList_T = GFX_gpst_Geo->triangleChunks->triangleChunkElems;
                                ZList_V = GFX_gpst_Geo->vertices;
                                ZList_UVs = GFX_gpst_Geo->UVs;
                                ZList_RLIs = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
                            }
                        }
                        gpst_DX_stDD->drawMaskAllowedStuffCurrent = pCurrZElem->renderingFlags;
                        ZList_Mat = pCurrZElem->geomat;

                        if (!i_Identity)
                        {
                            gpst_DX_stDD->SetViewMatrix(&MATH_gst_IdentityMatrix);
                            gpst_DX_stDD->RLIPtr = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
                            gpst_DX_stDD->bigBuffer->vertexColorArray = gpst_DX_stDD->RLIPtr;
                            gpst_DX_stDD->extraMaterialToGeo = NULL;
                            i_Identity = TRUE;
                        }

                        ZList_T->uv1 = (uint16_t)(ZList_V - GFX_gpst_Geo->vertices);
                        ZList_T->v1 = ZList_T->uv1;
                        ZList_T->uv2 = ZList_T->v1 + 1;
                        ZList_T->v2 = ZList_T->uv2;
                        ZList_T->uv3 = ZList_T->v1 + 2;
                        ZList_T->v3 = ZList_T->uv3;
                        ++ZList_T;
#ifdef __vita__
                        memcpy(&soft_batch[ZList_V - GFX_gpst_Geo->vertices], soft_was[pCurrZElem - zListData->elems], sizeof(soft_was[0]));
#endif
                        *(ZList_V++) = ((tZListMeshElem*)(pCurrZElem->data))[0].point;
                        *(ZList_V++) = ((tZListMeshElem*)(pCurrZElem->data))[1].point;
                        *(ZList_V++) = ((tZListMeshElem*)(pCurrZElem->data))[2].point;
                        ZList_UVs->u = ((tZListMeshElem*)(pCurrZElem->data))[0].uv.u;
                        ZList_UVs->v = ((tZListMeshElem*)(pCurrZElem->data))[0].uv.v;
                        ++ZList_UVs;
                        ZList_UVs->u = ((tZListMeshElem*)(pCurrZElem->data))[1].uv.u;
                        ZList_UVs->v = ((tZListMeshElem*)(pCurrZElem->data))[1].uv.v;
                        ++ZList_UVs;
                        ZList_UVs->u = ((tZListMeshElem*)(pCurrZElem->data))[2].uv.u;
                        ZList_UVs->v = ((tZListMeshElem*)(pCurrZElem->data))[2].uv.v;
                        ++ZList_UVs;
                        *ZList_RLIs++ = ((tZListMeshElem*)(pCurrZElem->data))[0].vertexColor;
                        *ZList_RLIs++ = ((tZListMeshElem*)(pCurrZElem->data))[1].vertexColor;
                        *ZList_RLIs++ = ((tZListMeshElem*)(pCurrZElem->data))[2].vertexColor;
                    }
                    if (pCurrZElem == pCurrZElem->currZElemGroup)
                        pCurrZElem->currZElemGroup = 0;
                    pCurrZElem = pCurrZElem->currZElemGroup;
                } while (pCurrZElem);
            }

            *ppCurrZElem = NULL;
            if (used)
                used[(ppCurrZElem - list->zElemGroup) >> 5] &= ~(1u << ((ppCurrZElem - list->zElemGroup) & 31));
        }
    }
    
    if (ZList_V != GFX_gpst_Geo->vertices)
    {
        GFX_gpst_Geo->vertexNum = (uint32_t)(ZList_V - GFX_gpst_Geo->vertices);
        GFX_gpst_Geo->uvNum = (uint32_t)(ZList_UVs - GFX_gpst_Geo->UVs);
        GFX_gpst_Geo->triangleChunks->triangleNum = (uint32_t)(ZList_T - GFX_gpst_Geo->triangleChunks->triangleChunkElems);
        gpst_DX_stDD->verticesCurrent = GFX_gpst_Geo->vertices;
        SOFT_l_DrawSorted();
        ZList_T = GFX_gpst_Geo->triangleChunks->triangleChunkElems;
        ZList_V = GFX_gpst_Geo->vertices;
        ZList_UVs = GFX_gpst_Geo->UVs;
        ZList_RLIs = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
    }

    gpst_DX_stDD->flags &= ~0x4;

    PRO_QPC_RecordTimeDecRef(13);
}

void SOFT_ZList_Send()
{
    int i;

    GAO_ModifierXMEN_DRAW_ALL();

    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[46]);

    i_Identity = FALSE;
    COL_Drop();
    SOFT_MatrixStack_Reset(&gpst_DX_stDD->matrixStack, &MATH_gst_IdentityMatrix);
    GFX_NeedGeom(768, 768, 256, 0);
    ZList_T = GFX_gpst_Geo->triangleChunks->triangleChunkElems;
    ZList_V = GFX_gpst_Geo->vertices;
    ZList_UVs = GFX_gpst_Geo->UVs;
    ZList_RLIs = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
    
    for (i = 8; i > 0; i--)
    {
        PC_AE_ZListHook(i - 1 - 4);
        p_Current_SOFT_gst_ZList = &SOFT_gpc_BigBufferZlists[i - 1];
        SOFT_ZList_Draw();
    }

    SOFT_ZList_Clear();

    PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[46]);
}

void SOFT_l_MatrixStack_Destroy(struct sMatrixStackStruct* mts)
{
    if (mts->elems)
        MEM_FreeAlign(mts->elems);
    mts->MaxElemNum = 0;
}

