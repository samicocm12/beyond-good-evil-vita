#include "common.h"
#include "memory.h"
#include "gdi.h"
#include "profiler.h"
#include "time.h"
#include "animation.h"
#include "collision.h"
#include "soft.h"
#include "lights.h"
#include "equipe.h"
#include "couleurs.h"
#include "gfx.h"
#ifdef __vita__
#include "vita/calculs.h"
#endif

int NoLIGH = 0; // game doesn't init it explicitly

void LIGHT_List_Reset(struct sLightListStruct* lightList)
{
    lightList->actualLightNum = 0;
}

void LIGHT_List_AddLight(struct sLightListStruct* lightList, struct sGameObjectMain* gao)
{
    lightList->lights[lightList->actualLightNum] = gao;
    ++lightList->actualLightNum;

    if (lightList->actualLightNum >= lightList->maxLightsNum)
        lightList->actualLightNum = 0;
}

void LIGHT_List_Init(tLightListStruct* lightList, int maxLightsNum)
{
    if (lightList)
    {
        lightList->lights = (tGameObjectMain**)MEM_p_Alloc(sizeof(tGameObjectMain**) * maxLightsNum);
        lightList->maxLightsNum = maxLightsNum;
        lightList->actualLightNum = 0;
    }
}

void LIGHT_List_Free(struct sLightListStruct* lightList)
{
    if (lightList)
    {
        if (lightList->lights)
            MEM_Free(lightList->lights);
        lightList->maxLightsNum = 0;
        lightList->actualLightNum = 0;
        lightList->lights = NULL;
    }
}

int LIGHT_ul_MulColor(int color1, float factor)
{
    int ret;
    int colorFromTable;
    float hax;

    if (factor >= 0.98000002f)
        return color1;
    if (factor <= 0.02f)
        return 0;
    hax = (float)(factor + 49152.0);
    colorFromTable = LIGHT_gpul_CurrentTable[(*(char *)(&hax)) & 0xff];
    ret = 0;
    if ((colorFromTable & 0x80) != 0)
        ret =  ((unsigned int)color1 >> 1) & 0x7f7f7f7f;
    if ((colorFromTable & 0x40) != 0)
        ret += ((unsigned int)color1 >> 2) & 0x3f3f3f3f;
    if ((colorFromTable & 0x20) != 0)
        ret += ((unsigned int)color1 >> 3) & 0x1f1f1f1f;
    if ((colorFromTable & 0x10) != 0)
        ret += ((unsigned int)color1 >> 4) & 0xf0f0f0f;
    if ((colorFromTable & 8) != 0)
        ret += ((unsigned int)color1 >> 5) & 0x7070707;
    return ret;
}

void LIGHT_AddColor(unsigned int* retColor, unsigned int color2)
{
    *retColor = (((((((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 1) | 
                    (((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 2) | 
                  (((((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 1) | 
                    (((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080        | 
               (2 * (((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)))                    | 
              (((((((((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 1) | 
                    (((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 2) | 
                  (((((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 1) | 
                    (((color2 >> 1) & 0x7f7f7f7f) + ((*retColor >> 1) & 0x7f7f7f7f)) & 0x80808080) >> 4);
}

void LIGHT_SubColor(unsigned int* retColor, int color2)
{
    *retColor = ~*retColor;
    LIGHT_AddColor(retColor, color2);
    *retColor = ~*retColor;
}

#ifdef __vita__
static tCal_Light light_now;    /* the light being added, ready for the team */
#define LIGHT_READY() CAL_LightColors(&light_now, LIGHT_gul_Color, LIGHT_gpul_CurrentTable)
#else
#define LIGHT_READY() ((void)0)
#endif

/* What the loops over an object's vertices are given; see equipe.h. */
typedef struct { unsigned int* colors; Vec3* normals; } tLightLoop;

static void LIGHT_l_Spherical(unsigned int* colors, Vec3* normals, unsigned int first, unsigned int end)
{
    unsigned int i;
    float avgScale;
    float avgDist;
    float sqAvgDist;
    float invLSPosLen;
    float dpNeg;
    float currDistX, currDistY, currDistZ;
    float factor;
    Vec3 scales; 
    float invSqAvgDist;
    float sqAvgNear;
    float invAvgDist;
    float avgFar;
    float avgNear;
    float sqAvgFar;
    Vec3 invLSPos;
    Vec3 invLSPosNorm;
    Vec3 pointToLightSourceDist;
    float pointToLightDistSq;
    float pointToLightDist;
    float pointToLightDistLen;
    float dpSum;

    
    MATH_GetScale(&scales, &LIGHT_gst_NIM);
    avgScale = (scales.z + scales.y + scales.x) * 0.333f; // 1 / 3 = 0.333... [fast division]
    avgFar =  (avgScale * LIGHT_gpst_Cur->ffar);
    avgNear = (avgScale * LIGHT_gpst_Cur->fnear);
    avgDist = avgFar - avgNear;
    
    invAvgDist = avgDist;
    if (avgDist != 0.0f)
    {
        invAvgDist = MATH_GetInverse(invAvgDist);
    }

    sqAvgFar = avgFar * avgFar;
    sqAvgNear = avgNear * avgNear;
    sqAvgDist = sqAvgFar - sqAvgNear;
    
    invSqAvgDist = sqAvgDist;
    if (sqAvgDist != 0.0f)
    {
        invSqAvgDist = MATH_GetInverse(invSqAvgDist);
    }

    if ((LIGHT_gpst_Cur->flags & 0x80) == 0)
    {
        if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
        {
            for (i = first; i < end; i++)
            {
                MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);
                pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                    pointToLightSourceDist.z * pointToLightSourceDist.z;
                if (pointToLightDistSq <= sqAvgFar)
                {
                    pointToLightDistLen = MATH_GetSqrt(pointToLightDistSq);
                    if (pointToLightDistSq <= sqAvgNear)
                        factor = 1.0f;
                    else
                        factor = (avgFar - pointToLightDistLen) * invAvgDist;

                    LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                }
            }

        }
        else if ((LIGHT_gpst_Cur->flags & 0x100000) != 0)
        {
            MATH_VecInvert(&invLSPos, &LIGHT_LightSourceMatrix.Pos);
            
            invLSPosLen = MATH_VecLen(&invLSPos);

            if (invLSPosLen <= avgFar)
            {
                MATH_VecMultScalar(&invLSPosNorm, &invLSPos, (1.0f / invLSPosLen));

                invSqAvgDist = invLSPosLen <= avgNear ? 1.0f : ((sqAvgFar - invLSPosLen * invLSPosLen) * invSqAvgDist);

#ifdef __vita__
                CAL_LightDirection(&light_now, &colors[first], &normals[first], &invLSPosNorm, invSqAvgDist, 0, end - first);
                return;
#endif
                for (i = first; i < end; i++)
                {
                    if (normals[i].x != 0.0f || normals[i].y != 0.0f || normals[i].z != 0.0f)
                    {
                        dpNeg = -(normals[i].x * invLSPosNorm.x + normals[i].y * invLSPosNorm.y + normals[i].z * invLSPosNorm.z);
                        if (dpNeg > 0.0f)
                        {
                            LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, (invSqAvgDist * dpNeg)));
                        }
                    }
                }

            }
        }
        else
        {
#ifdef __vita__
            CAL_LightPoint(&light_now, &colors[first], &normals[first], &LIGHT_gpst_CurPointsBuffer[first],
                           &LIGHT_LightSourceMatrix.Pos, sqAvgNear, sqAvgFar, invSqAvgDist, end - first);
            return;
#endif
            for (i = first; i < end; i++)
            {
                if (normals[i].x != 0.0f || normals[i].y != 0.0f || normals[i].z != 0.0f)
                {
                    currDistX = LIGHT_gpst_CurPointsBuffer[i].x - LIGHT_LightSourceMatrix.Pos.x;
                    dpSum = currDistX * currDistX;
                    if (dpSum <= sqAvgFar)
                    {
                        currDistY = LIGHT_gpst_CurPointsBuffer[i].y - LIGHT_LightSourceMatrix.Pos.y;
                        dpSum += currDistY * currDistY;

                        if (dpSum <= sqAvgFar)
                        {
                            currDistZ = LIGHT_gpst_CurPointsBuffer[i].z - LIGHT_LightSourceMatrix.Pos.z;
                            dpSum += currDistZ * currDistZ;
                            if (dpSum <= sqAvgFar)
                            {
                                factor = -(normals[i].x * currDistX + normals[i].y * currDistY + normals[i].z * currDistZ);
                                if (factor > 0.0f)
                                {
                                    if (dpSum > sqAvgNear)
                                        factor = (sqAvgFar - dpSum) * invSqAvgDist * factor;

                                    factor = MATH_GetInverseSqrt(dpSum) * factor;
                                    LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    else if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
    {
        for (i = first; i < end; i++)
        {
            MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);

            pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                pointToLightSourceDist.z * pointToLightSourceDist.z;

            if (pointToLightDistSq <= sqAvgFar)
            {
                if (pointToLightDistSq <= sqAvgNear)
                    factor = 1.0f;
                else
                    factor = (avgFar - MATH_GetSqrt(pointToLightDistSq)) * invAvgDist;

                LIGHT_SubColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
            }
        }
    }
    else
    {
        for (i = first; i < end; i++)
        {
            MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);

            pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                pointToLightSourceDist.z * pointToLightSourceDist.z;

            if (pointToLightDistSq <= sqAvgFar)
            {
                factor = -(normals[i].x * pointToLightSourceDist.x + normals[i].y * pointToLightSourceDist.y + normals[i].z * pointToLightSourceDist.z);
                if (factor >= 0.0f)
                {
                    pointToLightDist = MATH_GetSqrt(pointToLightDistSq);
                    invSqAvgDist = MATH_GetInverse(pointToLightDist);
                    factor = invSqAvgDist * factor;

                    if (pointToLightDistSq > sqAvgNear)
                        factor = (avgFar - pointToLightDist) * invAvgDist * factor;

                    LIGHT_SubColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                }
            }
        }
    }

}

void LIGHT_Invert(Vec3* normals, int vertexNum, int vecComponentsSelected, int YZorX);
#ifdef __vita__
/* One launch of the team for all the lights of an object, where there was one for each: the usual kinds are noted here in
   their order, and each vertex then takes them in that order. The normals, turned over before the first light and back
   after the last, are turned in the same launch. A light of another kind has what is noted done first, and goes the old
   way. */
extern int VIT_gi_Ab;
#define LIGHT_OPS 16
typedef tCol_Lamp tLightOp;

static struct
{
    int on;                 /* this object is done this way */
    int num, turnX, turnYZ;
    int turned;             /* the normals are */
    int before, after;      /* turn them in this launch */
    tLightOp ops[LIGHT_OPS];
} light_all;

static void LIGHT_l_TurnNormals(int first, int end)
{
    LIGHT_Invert(LIGHT_gpst_CurObject->normals + first, end - first, light_all.turnX, light_all.turnYZ);
}

static void LIGHT_l_AllBody(void* arg, int first, int end)
{
    const tLightOp* op;

    (void)arg;
    if (light_all.before)
        LIGHT_l_TurnNormals(first, end);
    for (op = light_all.ops; op < &light_all.ops[light_all.num]; op++)
        if (op->point)
            CAL_LightPoint(&op->light, &op->colors[first], &op->normals[first], &LIGHT_gpst_CurPointsBuffer[first],
                           &op->at, op->squaredNear, op->squaredFar, op->inverseSpan, end - first);
        else
            CAL_LightDirection(&op->light, &op->colors[first], &op->normals[first], &op->at, op->inverseSpan, op->always, end - first);
    if (light_all.after)
        LIGHT_l_TurnNormals(first, end);
}

/* What is noted, done; the normals are left turned, or not. */
static void LIGHT_l_Flush(int turned)
{
    const int num = LIGHT_gpst_CurObject->vertexNum;

    if (!light_all.on)
        return;
    COL_Light();
    if (!light_all.num && light_all.turned == turned)
        return;
    COL_TurnNormals(LIGHT_gpst_CurObject->normals);
    /* a point where the normals are needed turned; between two launches they only change if they have to */
    light_all.before = light_all.num ? !light_all.turned : light_all.turned != turned;
    light_all.after = light_all.num && !turned;
    EQP_Writes(gpst_DX_stDD->bigBuffer->data1LightColors, sizeof(int) * num);
    EQP_Writes(gpst_DX_stDD->bigBuffer->data2SpecularColors, sizeof(int) * num);
    EQP_Writes(LIGHT_gpst_CurObject->normals, sizeof(Vec3) * num);
    EQP_Run(LIGHT_l_AllBody, NULL, num, light_all.num > 2 ? 400 / light_all.num : 200);
    light_all.num = 0;
    light_all.turned = turned;
}

/* All the lamps of the object noted for whoever makes its colours (couleurs.c); 0: they are to be added now. */
static int LIGHT_l_Later(const struct sGameObjectMain* gao)
{
    const tGEOGRO* const geo = LIGHT_gpst_CurObject;
    int i;

    if (light_all.turned)
        return 0;
    if (!light_all.num)
        return 1;
    for (i = 0; i < light_all.num; i++)
        if (light_all.ops[i].colors != (unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors)
            return 0;
    return COL_Lamps(geo, light_all.ops, light_all.num, geo->normals, LIGHT_gpst_CurPointsBuffer,
                     geo == GFX_gpst_Geo || geo->skinning || (gao->flags & 0x2000) != 0 || (gpst_DX_stDD->flags & 0x400) != 0
                     || LIGHT_gpst_CurPointsBuffer != geo->vertices, light_all.turnX, light_all.turnYZ);
}

static tLightOp* LIGHT_l_NewOp(unsigned int* colors, const Vec3* normals)
{
    tLightOp* op;

    if (light_all.num == LIGHT_OPS)
        LIGHT_l_Flush(1);
    op = &light_all.ops[light_all.num++];
    CAL_LightColors(&op->light, LIGHT_gul_Color, LIGHT_gpul_CurrentTable);
    op->colors = colors;
    op->normals = normals;
    return op;
}

/* The figures are those of LIGHT_l_Spherical. */
static int LIGHT_l_NoteSpherical(unsigned int* colors, Vec3* normals)
{
    Vec3 scales, back, direction;
    float avgScale, avgFar, avgNear, sqAvgFar, sqAvgNear, sqAvgDist, invSqAvgDist, length;
    tLightOp* op;

    if (!light_all.on)
        return 0;
    if ((LIGHT_gpst_Cur->flags & 0x90) != 0)
    {
        LIGHT_l_Flush(1);
        return 0;
    }
    MATH_GetScale(&scales, &LIGHT_gst_NIM);
    avgScale = (scales.z + scales.y + scales.x) * 0.333f;
    avgFar =  (avgScale * LIGHT_gpst_Cur->ffar);
    avgNear = (avgScale * LIGHT_gpst_Cur->fnear);
    sqAvgFar = avgFar * avgFar;
    sqAvgNear = avgNear * avgNear;
    sqAvgDist = sqAvgFar - sqAvgNear;
    invSqAvgDist = sqAvgDist;
    if (sqAvgDist != 0.0f)
        invSqAvgDist = MATH_GetInverse(invSqAvgDist);
    if ((LIGHT_gpst_Cur->flags & 0x100000) != 0)
    {
        MATH_VecInvert(&back, &LIGHT_LightSourceMatrix.Pos);
        length = MATH_VecLen(&back);
        if (!(length <= avgFar))
            return 1;
        MATH_VecMultScalar(&direction, &back, (1.0f / length));
        op = LIGHT_l_NewOp(colors, normals);
        op->point = op->always = 0;
        op->at = direction;
        op->inverseSpan = length <= avgNear ? 1.0f : ((sqAvgFar - length * length) * invSqAvgDist);
        return 1;
    }
    op = LIGHT_l_NewOp(colors, normals);
    op->point = 1;
    op->at = LIGHT_LightSourceMatrix.Pos;
    op->squaredNear = sqAvgNear;
    op->squaredFar = sqAvgFar;
    op->inverseSpan = invSqAvgDist;
    return 1;
}

/* LIGHT_LightSourceMatrix.v2 is turned over already. */
static int LIGHT_l_NoteSpot(unsigned int* colors, Vec3* normals)
{
    tLightOp* op;

    if (!light_all.on)
        return 0;
    if ((LIGHT_gpst_Cur->flags & 0x90) != 0)
    {
        LIGHT_l_Flush(1);
        return 0;
    }
    op = LIGHT_l_NewOp(colors, normals);
    op->point = 0;
    op->always = 1;
    op->at = LIGHT_LightSourceMatrix.v2;
    op->inverseSpan = 1.0f;
    return 1;
}
#else
#define LIGHT_l_Flush(turned) ((void)0)
#define LIGHT_l_NoteSpherical(colors, normals) 0
#define LIGHT_l_NoteSpot(colors, normals) 0
#endif

static void LIGHT_l_SphericalBody(void* arg, int first, int end)
{
    tLightLoop* const loop = arg;

    LIGHT_l_Spherical(loop->colors, loop->normals, first, end);
}

void LIGHT_SendObjectToSpherical(unsigned int* colors, Vec3* normals)
{
    tLightLoop loop = { colors, normals };

    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[20]);
    gpst_DX_stDD->rasters[6].valueFloat += LIGHT_gpst_CurObject->vertexNum;
    if (LIGHT_l_NoteSpherical(colors, normals))
    {
        PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[20]);
        return;
    }
    EQP_Writes(colors, sizeof(*colors) * LIGHT_gpst_CurObject->vertexNum);
    LIGHT_READY();
    EQP_Run(LIGHT_l_SphericalBody, &loop, LIGHT_gpst_CurObject->vertexNum, 200);
    PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[20]);
}

static void LIGHT_l_Direct(unsigned int* colors, Vec3* normals, unsigned int first, unsigned int end)
{
    float sqNearFarDist;
    float sinDiff;
    float dpNeg;
    float invPointToLightDist;
    float pointToLightDistSq;
    float is8Min;
    float densitySin; 
    float sqNear; 
    float invSinDiff; 
    float invNearFarDist; 
    float is8Sin; 
    float sqFar; 
    float factor; 
    Vec3 pointToLightSourceDist;
    Vec3 distCP;
    unsigned int i;


    sqFar = LIGHT_gpst_Cur->fnear * LIGHT_gpst_Cur->fnear;
    sqNear = LIGHT_gpst_Cur->ffar * LIGHT_gpst_Cur->ffar;
    sqNearFarDist = sqNear - sqFar;
    
    invNearFarDist = sqNearFarDist;
    if (sqNearFarDist != 0.0f) {
        invNearFarDist = MATH_GetInverse(invNearFarDist);
    }

    densitySin = MATH_GetSin(LIGHT_gpst_Cur->density);
    is8Sin = MATH_GetSin(LIGHT_gpst_Cur->i8);
    sinDiff = is8Sin - densitySin;
    
    invSinDiff = (float)sinDiff;
    if (sinDiff != 0.0f) {
        invSinDiff = MATH_GetInverse(invSinDiff);
    }

    if ((LIGHT_gpst_Cur->flags & 0x80) == 0)
    {
        if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
        {

                for (i = first; i < end; i++)
                {
                    MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);

                    if (pointToLightSourceDist.x * LIGHT_LightSourceMatrix.v2.x
                        + pointToLightSourceDist.y * LIGHT_LightSourceMatrix.v2.y
                        + pointToLightSourceDist.z * LIGHT_LightSourceMatrix.v2.z <= 0.0f)
                    {
                        pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y + 
                                             pointToLightSourceDist.z * pointToLightSourceDist.z;
                        if (pointToLightDistSq <= sqNear)
                        {
                            factor = 1.0f;
                            if (pointToLightDistSq > sqFar)
                                factor = (1.0f - (pointToLightDistSq - sqFar) * invNearFarDist);
                            MATH_CrossProduct(&distCP, &LIGHT_LightSourceMatrix.v2, &pointToLightSourceDist);
                            is8Min = MATH_VecLen(&distCP) / MATH_GetSqrt(pointToLightDistSq);
                            if (is8Min <= is8Sin)
                            {
                                if (is8Min > densitySin)
                                    factor = (is8Sin - is8Min) * factor * invSinDiff;
                                LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                            }
                        }
                    }
                }
        }
        else
        {
            for (i = first; i < end; i++)            
            {
                MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);
                if (pointToLightSourceDist.x * LIGHT_LightSourceMatrix.v2.x
                    + pointToLightSourceDist.y * LIGHT_LightSourceMatrix.v2.y
                    + pointToLightSourceDist.z * LIGHT_LightSourceMatrix.v2.z <= 0.0f)
                {
                    pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                                         pointToLightSourceDist.z * pointToLightSourceDist.z;

                    if (pointToLightDistSq <= sqNear)
                    {
                        dpNeg = -(normals[i].x * pointToLightSourceDist.x + normals[i].y * pointToLightSourceDist.y + normals[i].z * pointToLightSourceDist.z);
                        if (dpNeg > 0.0f)
                        {
                            invPointToLightDist = 1.0f / MATH_GetSqrt(pointToLightDistSq);
                            factor = dpNeg * invPointToLightDist;

                            if (pointToLightDistSq > sqFar)
                                factor = (1.0f - (pointToLightDistSq - sqFar) * invNearFarDist) * factor;

                            MATH_CrossProduct(&distCP, &LIGHT_LightSourceMatrix.v2, &pointToLightSourceDist);

                            is8Min = MATH_VecLen(&distCP) * invPointToLightDist;
                            if (is8Min <= is8Sin)
                            {
                                if (is8Min > densitySin)
                                    factor = (is8Sin - is8Min) * factor * invSinDiff;
                                LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                            }
                        }
                    }
                }
            }
        }
    }
    else if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
    {
        for (i = first; i < end; i++)
        {
            MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);
            if (pointToLightSourceDist.x * LIGHT_LightSourceMatrix.v2.x
                + pointToLightSourceDist.y * LIGHT_LightSourceMatrix.v2.y
                + pointToLightSourceDist.z * LIGHT_LightSourceMatrix.v2.z <= 0.0f)
            {
                pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                    pointToLightSourceDist.z * pointToLightSourceDist.z;

                if (pointToLightDistSq <= sqNear)
                {
                    factor = 1.0f;
                    if (pointToLightDistSq > sqFar)
                        factor = (float)(1.0f - (pointToLightDistSq - sqFar) * invNearFarDist);

                    MATH_CrossProduct(&distCP, &LIGHT_LightSourceMatrix.v2, &pointToLightSourceDist);
                    is8Min = MATH_VecLen(&distCP) / MATH_GetSqrt(pointToLightDistSq);
                    if (is8Min <= is8Sin)
                    {
                        if (is8Min > densitySin)
                            factor = (is8Sin - is8Min) * factor * invSinDiff;
                        LIGHT_SubColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                    }
                }
            }
        }
    }
    else 
    {
        for (i = first; i < end; i++)
        {
            MATH_SubstractVec(&pointToLightSourceDist, &LIGHT_gpst_CurPointsBuffer[i], &LIGHT_LightSourceMatrix.Pos);
            if (pointToLightSourceDist.x * LIGHT_LightSourceMatrix.v2.x
                + pointToLightSourceDist.y * LIGHT_LightSourceMatrix.v2.y
                + pointToLightSourceDist.z * LIGHT_LightSourceMatrix.v2.z <= 0.0f)
            {
                pointToLightDistSq = pointToLightSourceDist.x * pointToLightSourceDist.x + pointToLightSourceDist.y * pointToLightSourceDist.y +
                    pointToLightSourceDist.z * pointToLightSourceDist.z;
                if (pointToLightDistSq <= sqNear)
                {
                    dpNeg = -(normals[i].x * LIGHT_gpst_CurPointsBuffer[i].x + normals[i].y * LIGHT_gpst_CurPointsBuffer[i].y + normals[i].z * LIGHT_gpst_CurPointsBuffer[i].z);
                    if (dpNeg > 0.0f)
                    {
                        invPointToLightDist = 1.0f / MATH_GetSqrt(pointToLightDistSq);
                        factor = dpNeg * invPointToLightDist;
                        if (pointToLightDistSq > sqFar)
                            factor = (1.0f - (pointToLightDistSq - sqFar) * invNearFarDist) * factor;
                        MATH_CrossProduct(&distCP, &LIGHT_LightSourceMatrix.v2, &pointToLightSourceDist);
                        is8Min = MATH_VecLen(&distCP) * invPointToLightDist;
                        if (is8Min <= is8Sin)
                        {
                            if (is8Min > densitySin)
                                factor = (is8Sin - is8Min) * factor * invSinDiff;
                            LIGHT_SubColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
                        }
                    }
                }
            }
        }
    }
    
}

static void LIGHT_l_DirectBody(void* arg, int first, int end)
{
    tLightLoop* const loop = arg;

    LIGHT_l_Direct(loop->colors, loop->normals, first, end);
}

void LIGHT_SendObjectToDirect(unsigned int* colors, Vec3* normals)
{
    tLightLoop loop = { colors, normals };

    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[21]);
    gpst_DX_stDD->rasters[7].valueFloat += LIGHT_gpst_CurObject->vertexNum;
    LIGHT_l_Flush(1);
    EQP_Writes(colors, sizeof(*colors) * LIGHT_gpst_CurObject->vertexNum);
    EQP_Run(LIGHT_l_DirectBody, &loop, LIGHT_gpst_CurObject->vertexNum, 200);
    PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[21]);
}

static void LIGHT_l_Spot(unsigned int* colors, Vec3* normals, unsigned int first, unsigned int end)
{
    unsigned int i;
    float factor;



    if ((LIGHT_gpst_Cur->flags & 0x80) == 0)
    {
        if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
        {
            for (i = first; i < end; i++) 
            {
                LIGHT_AddColor(&colors[i], LIGHT_gul_Color);
            }
        }
        else
        {
#ifdef __vita__
            CAL_LightDirection(&light_now, &colors[first], &normals[first], &LIGHT_LightSourceMatrix.v2, 1.0f, 1, end - first);
            return;
#endif
            for (i = first; i < end; i++) 
            {                
                factor = -(normals[i].x * LIGHT_LightSourceMatrix.v2.x +
                           normals[i].y * LIGHT_LightSourceMatrix.v2.y +
                           normals[i].z * LIGHT_LightSourceMatrix.v2.z);
                
                if (factor < 0.0f)
                    factor = 0.0f;

                LIGHT_AddColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
            }            
        }
    }
    else if ((LIGHT_gpst_Cur->flags & 0x10) != 0)
    {
        for (i = first; i < end; i++) 
        {
            LIGHT_SubColor(&colors[i], LIGHT_gul_Color);
        }               
    }
    else 
    {
        for (i = first; i < end; i++) 
        {
            factor = -(normals[i].x * LIGHT_LightSourceMatrix.v2.x +
                       normals[i].y * LIGHT_LightSourceMatrix.v2.y +
                       normals[i].z * LIGHT_LightSourceMatrix.v2.z);
            if (factor < 0.0f)
                factor = 0.0f;

            LIGHT_SubColor(&colors[i], LIGHT_ul_MulColor(LIGHT_gul_Color, factor));
        }
    }


}

static void LIGHT_l_SpotBody(void* arg, int first, int end)
{
    tLightLoop* const loop = arg;

    LIGHT_l_Spot(loop->colors, loop->normals, first, end);
}

void LIGHT_SendObjectToSpot(unsigned int* colors, Vec3* normals)
{
    tLightLoop loop = { colors, normals };

    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[22]);
    gpst_DX_stDD->rasters[8].valueFloat += LIGHT_gpst_CurObject->vertexNum;
    MATH_VecInvert(&LIGHT_LightSourceMatrix.v2, &LIGHT_LightSourceMatrix.v2);
    if (LIGHT_l_NoteSpot(colors, normals))
    {
        MATH_VecInvert(&LIGHT_LightSourceMatrix.v2, &LIGHT_LightSourceMatrix.v2);
        PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[22]);
        return;
    }
    EQP_Writes(colors, sizeof(*colors) * LIGHT_gpst_CurObject->vertexNum);
    LIGHT_READY();
    EQP_Run(LIGHT_l_SpotBody, &loop, LIGHT_gpst_CurObject->vertexNum, 200);
    MATH_VecInvert(&LIGHT_LightSourceMatrix.v2, &LIGHT_LightSourceMatrix.v2);
    PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[22]);
}

BOOL LIGHT_l_IsNodeLighted(tGameObjectMain* baseGao, tGameObjectMain* gao, tLIGHT* light, int checkBV)
{
    Vec3* gaoPos;
    Vec3 tmpVec; 

    if ((baseGao->flags2 & 8) != 0)
    {
        if ((light->flags & 0x100) == 0)
            return FALSE;
    }
    else if ((light->flags & 0x200) == 0)
    {
        return FALSE;
    }

    if (light->lightGao && light->lightGao != ANI_pst_GetReferenceInit(baseGao))
        return FALSE;

    if (checkBV && baseGao->boundingVolume && ((light->flags & 7) == 0 || (light->flags & 7) == 2))
    {
        if ((baseGao->flags & 0x600001) == 0x600001 && (baseGao->basic->multiPartData->elemNum > 1)
            && baseGao->basic->mtx->refGao2 != NULL)
        {
            MATH_TransformVertex(&tmpVec, OBJ_pst_GetAbsoluteMatrix(baseGao->basic->mtx->refGao2), &baseGao->basic->mtx->mtx.Pos);
            gaoPos = &tmpVec;
        }
        else
        {
            gaoPos = &baseGao->matrices->Pos;
        }

        MATH_SubstractVec(&tmpVec, &gao->matrices->Pos, gaoPos);
                
        if (!INT_SphereAABBox(&tmpVec, light->ffar, &baseGao->boundingVolume->BVMin, &baseGao->boundingVolume->BVMax))
            return FALSE;
    }
    return TRUE;
}

void LIGHT_Invert(Vec3* normals, int vertexNum, int vecComponentsSelected, int YZorX)
{
    int i;

    if (vecComponentsSelected)
    {
        if (YZorX)
        {
            for (i = 0; i < vertexNum; i++) {
                normals[i].y = -normals[i].y;
                normals[i].z = -normals[i].z;
            }
        }
        else {
            for (i = 0; i < vertexNum; i++) {
                normals[i].x = -normals[i].x;
            }
        }                        
    } else if (YZorX)
    {
        for (i = 0; i < vertexNum; i++) {
            normals[i].x = -normals[i].x;
            normals[i].y = -normals[i].y;
            normals[i].z = -normals[i].z;
        }
    }
}

/* The vectors of the shiny part are worked out from the normals, turned over. */
static Vec3* LIGHT_l_SpecularVectors(void)
{
#ifdef __vita__
    if (light_all.on && !light_all.turned && (gpst_DX_stDD->bigBuffer->flags & 1) == 0)
        LIGHT_l_Flush(1);
#endif
    return SOFT_pst_GetSpecularVectors();
}

#ifdef LUMIERES_VERIFIE
static void LIGHT_l_Send(struct sLightListStruct* lls, struct sGameObjectMain* gao)
#else
void LIGHT_SendObjectToLight(struct sLightListStruct* lls, struct sGameObjectMain* gao)
#endif
{
    int i;
    int initObjBVCenter;
    int checkBVOnLitTest;
    float lightMultiplicationFactor;
    int vecComponentsSelected, YZorX;
    tGameObjectVisualObject* gaovo;
    Vec3 objectBVCenter, objBVInWorldSpace;
    BOOL attenuationOn;

    if (NoLIGH) return;

    LIGHT_gpst_Bump = NULL;

    if (!lls->actualLightNum) return;

    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[19]);
    PRO_QPC_StartTime(1);

    YZorX = ((gpst_DX_stDD->drawMaskAllowedStuffCurrent >> 13) & 1) == 0;
    vecComponentsSelected = FALSE;
    
    if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x8000) == 0)
    {
        vecComponentsSelected = TRUE;
        YZorX = ((gpst_DX_stDD->drawMaskAllowedStuffCurrent >> 13) & 1) != 0;
    }
    
    initObjBVCenter = TRUE;
    gpst_DX_stDD->bigBuffer->solidVertexColor = 0x00000000;
    LIGHT_gpst_CurObject = (tGEOGRO*)((tGameObjectVisualObject*)(gao->basic->actorObjectOrVisualObject))->GROGEOOrSomethingElse;
    LIGHT_gpst_CurPointsBuffer = gpst_DX_stDD->verticesCurrent;
    
    GEO_UseNormals(LIGHT_gpst_CurObject);

    if (!LIGHT_gpst_CurObject->normals) return;

    checkBVOnLitTest = gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x200000;
    attenuationOn = ((gpst_DX_stDD->drawMaskAllowedStuffCurrent >> 30) & 1) == 0;

    if (attenuationOn)
        lightMultiplicationFactor = ((127.0f - (float)((tGameObjectVisualObject*)(gao->basic->actorObjectOrVisualObject))->vmilyenDistanceLightAttenuationFactor)
              * 0.0078740157f * (1.0f - gpst_DX_stDD->lightAttenuationFactor));

    for (i = 0; i < lls->actualLightNum; i++)
    {
        LIGHT_gpst_Cur = (tLIGHT*)(lls->lights[i]->extended->light);

        if (!LIGHT_l_IsNodeLighted(gao, lls->lights[i], LIGHT_gpst_Cur, checkBVOnLitTest))
            continue;

        if ((LIGHT_gpst_Cur->flags & 0x10000000) != 0)
            LIGHT_gpst_Bump = lls->lights[i];

        if ((LIGHT_gpst_Cur->flags & 7) == 4)
        {
            if (!gpst_DX_stDD->extraMaterialToGeo)
            {
                if (lls->lights[i]->basic != NULL && (gaovo = lls->lights[i]->basic->actorObjectOrVisualObject) != NULL && gaovo->GROMAT != NULL)
                {
                    if ((LIGHT_gpst_Cur->flags & 0x2000000) != 0 ? COL_b_BVIn(lls->lights[i], gao) : COL_b_BVOverlap(gao, lls->lights[i], TRUE, TRUE, FALSE))
                    {
                        gpst_DX_stDD->extraMaterialToGeo = (tGEOMAT*)(((tGameObjectVisualObject*)(lls->lights[i]->basic->actorObjectOrVisualObject))->GROMAT);
                        if ((LIGHT_gpst_Cur->flags & 0x1000000) != 0)
                            gpst_DX_stDD->drawMaskAllowedStuffCurrent &= ~0x100000;
                        if (gpst_DX_stDD->extraMaterialToGeo->intf->id == 4)
                            gpst_DX_stDD->extraMaterialToGeo = gpst_DX_stDD->extraMaterialToGeo->multiMaterialPtrIfType4ThenDiffuseColor[(*(int32_t*)&(LIGHT_gpst_Cur->fnear)) % gpst_DX_stDD->extraMaterialToGeo->multiMaterialNumIfType4ThenAmbiantColor];
                    }
                }
            }
            continue;
        }

        if (initObjBVCenter)
        {
            initObjBVCenter = FALSE;
#ifdef __vita__
            if (!VIT_gi_Ab)
#endif
            COL_Light();
            MATH_InvertMatrix(&LIGHT_gst_NIM, gao->matrices);
            if (gao->boundingVolume != NULL)
            {
                MATH_VecAddVec(&objBVInWorldSpace, &gao->boundingVolume->BVMin, &gao->boundingVolume->BVMax);
                MATH_VecMultScalar(&objBVInWorldSpace, &objBVInWorldSpace, 0.5f);
                MATH_TransformVector(&objectBVCenter, &LIGHT_gst_NIM, &objBVInWorldSpace);
            }
            else
            {
                objectBVCenter.x = 0.0f;
                objectBVCenter.y = 0.0f;
                objectBVCenter.z = 0.0f;
            }
#ifdef __vita__
            light_all.on = VIT_gi_Ab;
            light_all.num = light_all.turned = 0;
            light_all.turnX = vecComponentsSelected;
            light_all.turnYZ = YZorX;
            if (!light_all.on)
                COL_TurnNormals(LIGHT_gpst_CurObject->normals);
            if (!light_all.on)
#endif
            LIGHT_Invert(LIGHT_gpst_CurObject->normals, LIGHT_gpst_CurObject->vertexNum, vecComponentsSelected, YZorX);
        }

        MATH_MulMatrixMatrix(&LIGHT_LightSourceMatrix, lls->lights[i]->matrices, &LIGHT_gst_NIM);

        if ((LIGHT_gpst_Cur->flags & 0x100007) == 0x100000)
        {
            MATH_SubstractVec(&LIGHT_LightSourceMatrix.Pos, &LIGHT_LightSourceMatrix.Pos, &objectBVCenter);
        }
        LIGHT_gul_Color = LIGHT_gpst_Cur->color;

        if ((LIGHT_gpst_Cur->flags & 0x20) == 0)
            LIGHT_gul_Color &= 0xff000000;

        if ((LIGHT_gpst_Cur->flags & 0x40) == 0)
            LIGHT_gul_Color &= 0x00ffffff;

        if (attenuationOn && (LIGHT_gpst_Cur->flags & 0x200000) == 0)
        {
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_gul_Color = LIGHT_ul_MulColor(LIGHT_gul_Color, lightMultiplicationFactor);
        }

        if ((LIGHT_gpst_Cur->flags & 0x1000) != 0 && (gpst_DX_stDD->bigBuffer->flags & 4) == 0)
        {
            SOFT_pst_InitSpecularColors(LIGHT_gpst_CurObject->vertexNum);
        }

        switch (LIGHT_gpst_Cur->flags & 0x1007) {
        case 0:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToSpherical((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        case 1:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToSpot((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        case 2:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToDirect((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        case 0x1000:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_ExponantTable;
            LIGHT_gpst_Cur->ffar = LIGHT_gpst_Cur->ffar + LIGHT_gpst_Cur->ffar;
            LIGHT_gpst_Cur->fnear = LIGHT_gpst_Cur->fnear * 0.25f;
            LIGHT_SendObjectToSpherical((unsigned int*)gpst_DX_stDD->bigBuffer->data2SpecularColors, LIGHT_l_SpecularVectors());
            LIGHT_gpst_Cur->ffar = LIGHT_gpst_Cur->ffar * 0.5f;
            LIGHT_gpst_Cur->fnear = LIGHT_gpst_Cur->fnear * 4.0f;
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToSpherical((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        case 0x1001:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_ExponantTable;
            LIGHT_SendObjectToSpot((unsigned int*)gpst_DX_stDD->bigBuffer->data2SpecularColors, LIGHT_l_SpecularVectors());
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToSpot((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        case 0x1002:
            LIGHT_gpul_CurrentTable = LIGHT_gaul_ExponantTable;
            LIGHT_gpst_Cur->ffar = LIGHT_gpst_Cur->ffar + LIGHT_gpst_Cur->ffar;
            LIGHT_SendObjectToDirect((unsigned int*)gpst_DX_stDD->bigBuffer->data2SpecularColors, LIGHT_l_SpecularVectors());
            LIGHT_gpst_Cur->ffar = LIGHT_gpst_Cur->ffar * 0.5f;
            LIGHT_gpul_CurrentTable = LIGHT_gaul_LinearTable;
            LIGHT_SendObjectToDirect((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors, LIGHT_gpst_CurObject->normals);
            break;
        default:
            break;
        }
    }

#ifdef __vita__
    if (!initObjBVCenter && light_all.on)
    {
        if (!LIGHT_l_Later(gao))
            LIGHT_l_Flush(0);
#ifdef COULEURS_VERIFIE
        COL_LampsAdded();
#endif
        light_all.on = 0;
    }
    else
#endif
    if (!initObjBVCenter)
        LIGHT_Invert(LIGHT_gpst_CurObject->normals, LIGHT_gpst_CurObject->vertexNum, vecComponentsSelected, YZorX);
    
    PRO_QPC_RecordTimeDecRef(1);
    PRO_RecordTimeDecRef(&gpst_DX_stDD->rasters[19]);
}

#ifdef LUMIERES_VERIFIE
#include <stdlib.h>
void DBG_OutputDebugString(const char* format, ...);

/* Check build: every object lit both ways from the same start, and everything they write compared. */
void LIGHT_SendObjectToLight(struct sLightListStruct* lls, struct sGameObjectMain* gao)
{
    static unsigned objects, wrong, lit;
    tGEOGRO* const geogro = (tGEOGRO*)((tGameObjectVisualObject*)(gao->basic->actorObjectOrVisualObject))->GROGEOOrSomethingElse;
    const int num = geogro ? (int)geogro->vertexNum : 0, colors = sizeof(int) * num, vectors = sizeof(Vec3) * num;
    char* const all = num ? malloc(6 * colors + 5 * vectors) : NULL;
    char* const old = all + 2 * colors + 2 * vectors;
    int* bufferFlags;
    int flags, oldFlags;

    if (!all)
    {
        LIGHT_l_Send(lls, gao);
        return;
    }
    GEO_UseNormals(geogro);
    COL_Light();        /* what another core was to write later is compared here, so it is written now */
#define PARTS(out) \
    memcpy(out, gpst_DX_stDD->bigBuffer->data1LightColors, colors); \
    memcpy(out + colors, gpst_DX_stDD->bigBuffer->data2SpecularColors, colors); \
    memcpy(out + 2 * colors, gpst_DX_stDD->bigBuffer->data8SpecularVectors, vectors); \
    if (geogro->normals) memcpy(out + 2 * colors + vectors, geogro->normals, vectors); else memset(out + 2 * colors + vectors, 0, vectors)
    bufferFlags = (int*)&gpst_DX_stDD->bigBuffer->flags;
    PARTS(all);
    flags = *bufferFlags;
    VIT_gi_Ab = 0;
    LIGHT_l_Send(lls, gao);
    VIT_gi_Ab = 1;
    PARTS(old);
    oldFlags = *bufferFlags;
    *bufferFlags = flags;
    memcpy(gpst_DX_stDD->bigBuffer->data1LightColors, all, colors);
    memcpy(gpst_DX_stDD->bigBuffer->data2SpecularColors, all + colors, colors);
    memcpy(gpst_DX_stDD->bigBuffer->data8SpecularVectors, all + 2 * colors, vectors);
    LIGHT_l_Send(lls, gao);
    COL_Light();
    lit += memcmp(all, gpst_DX_stDD->bigBuffer->data1LightColors, colors) != 0;
    {
        const int a = memcmp(old, gpst_DX_stDD->bigBuffer->data1LightColors, colors) != 0, b = memcmp(old + colors, gpst_DX_stDD->bigBuffer->data2SpecularColors, colors) != 0;
        const int c = memcmp(old + 2 * colors, gpst_DX_stDD->bigBuffer->data8SpecularVectors, vectors) != 0;
        const int d = geogro->normals && (memcmp(old + 2 * colors + vectors, geogro->normals, vectors) || memcmp(all + 2 * colors + vectors, geogro->normals, vectors));

        if ((a || b || c || d || oldFlags != *bufferFlags) && wrong++ < 30)
            DBG_OutputDebugString("LUMIERES difference : couleurs %d %d, vecteurs %d, normales %d, drapeaux %x %x\n", a, b, c, d, oldFlags, *bufferFlags);
    }
    free(all);
    if (++objects % 5000 == 1)
        DBG_OutputDebugString("LUMIERES %u objets compares dont %u eclaires, %u differences\n", objects, lit, wrong);
}
#endif

unsigned int LIGHT_ul_Interpol2Colors(int color1, int color2, float factor)
{
    unsigned int tmpColor;
    unsigned int colorToAdd;
    float hax;

    if (factor >= 0.98000002f)
        return color2;
    if (factor <= 0.02f)
        return color1;

    hax = (float)(factor + 49152.0);
    tmpColor = color2;
    if (((*(char *)(&hax)) & 0x80) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 1) & 0x7f7f7f7f);
    tmpColor = color2;
    if (((*(char*)(&hax)) & 0x40) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 2) & 0x3f3f3f3f) + colorToAdd;
    tmpColor = color2;
    if (((*(char*)(&hax)) & 0x20) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 3) & 0x1f1f1f1f) + colorToAdd;
    tmpColor = color2;
    if (((*(char*)(&hax)) & 0x10) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 4) & 0x0f0f0f0f) + colorToAdd;
    tmpColor = color2;
    if (((*(char*)(&hax)) & 8) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 5) & 0x07070707) + colorToAdd;
    tmpColor = color2;
    if (((*(char*)(&hax)) & 4) == 0)
        tmpColor = color1;
    colorToAdd = ((tmpColor >> 6) & 0x03030303) + colorToAdd;
    if (((*(char*)(&hax)) & 2) != 0)
        tmpColor = ((unsigned int)color2 >> 7) & 0x01010101;
    else
        tmpColor = ((unsigned int)color1 >> 7) & 0x01010101;
    return tmpColor + colorToAdd;
}

uint32_t COLOR_ul_Mul(uint32_t color, float mult)
{
    int ret = 0;
    float test;

    if (mult >= 0.98000002f)
        return color;
    if (mult <= 0.02f)
        return 0;

    test = (float)(mult + 49152.0);                            // 32768.0 + 16384.0
    if (((*(uint8_t*)(&test)) & 0x80) != 0)
        ret = ((unsigned int)color >> 1) & 0x7f7f7f7f;
    if (((*(uint8_t*)(&test)) & 0x40) != 0)
        ret += ((unsigned int)color >> 2) & 0x3f3f3f3f;
    if (((*(uint8_t*)(&test)) & 0x20) != 0)
        ret += ((unsigned int)color >> 3) & 0x1f1f1f1f;
    if (((*(uint8_t*)(&test)) & 0x10) != 0)
        ret += ((unsigned int)color >> 4) & 0x0f0f0f0f;
    if (((*(uint8_t*)(&test)) & 8) != 0)
        ret += ((unsigned int)color >> 5) & 0x07070707;
    return ret;
}

// MMX-es kód van a játékban, azt nem használom, itt egy sima implementáció
void LIGHT_ColorAdd(uint32_t colorToAdd, uint32_t* src, int num, uint32_t* dest)
{
    unsigned int b1, b2, b3, b4;
    unsigned int b1d, b2d, b3d, b4d;
    int i;

#ifdef __vita__
    CAL_AddColor(colorToAdd, src, num, dest);
    return;
#endif
    b1 = (colorToAdd & 0xff);
    b2 = ((colorToAdd >> 8) & 0xff);
    b3 = ((colorToAdd >> 16) & 0xff);
    b4 = ((colorToAdd >> 24) & 0xff);

    for (i = 0; i < num; i++) {
        b1d = (*src & 0xff);
        b2d = ((*src >> 8) & 0xff);
        b3d = ((*src >> 16) & 0xff);
        b4d = ((*src >> 24) & 0xff);

        b1d = min(b1 + b1d, 255);
        b2d = min(b2 + b2d, 255);
        b3d = min(b3 + b3d, 255);
        b4d = min(b4 + b4d, 255);

        *dest = (b1d & 0xff) | ((b2d & 0xff) << 8) | ((b3d & 0xff) << 16) | ((b4d & 0xff) << 24);

        src++;
        dest++;
    }
}

#ifdef __vita__
void D3D_ColorsChanged(void);       /* platform/d3drender.c */
#endif

void LIGHT_ComputeVertexColor(int vertexNum)
{
    int i;
    int vertexNumLimited = vertexNum;
    unsigned int* srcColorArr, *destColorArr;
    int selectedAmbientColor;
#ifdef __vita__
    D3D_ColorsChanged();
#endif

    gpst_DX_stDD->rasters[5].valueFloat += vertexNum;
    PRO_PerfCounterStartBlock(&gpst_DX_stDD->rasters[18]);

    if (vertexNum > 5000)
        vertexNumLimited = 5000;

    gpst_DX_stDD->bigBuffer->vertexColorArray = (int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;
    srcColorArr = (unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors;
    destColorArr = (unsigned int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow;

    if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x100) != 0)
    {
        if ((gpst_DX_stDD->drawMaskAllowedStuffCurrent & 0x400000) != 0)
            selectedAmbientColor = gpst_DX_stDD->CurrentWorld->ambientColor1;
        else
            selectedAmbientColor = gpst_DX_stDD->CurrentWorld->ambientColor2;
#ifdef __vita__
        if (!COL_Final(1, selectedAmbientColor & 0xffffff))
#endif
        LIGHT_ColorAdd(selectedAmbientColor & 0xffffff, srcColorArr, vertexNumLimited, destColorArr);
    }
    else
#ifdef __vita__
    if (!COL_Final(0, 0))
#endif
    {
        for (i = 0; i < vertexNumLimited; i++) {
            *destColorArr++ = *srcColorArr++;
        }
    }

    PRO_PerfCounterEndBlock(&gpst_DX_stDD->rasters[18]);
}
