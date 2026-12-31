/* See ../couleurs.h. */
#include <arm_neon.h>
#define CALCULS_SANS_CONTROLE
#include "../common.h"
#include "../memory.h"
#include "../math.h"
#include "../gdi.h"
#include "../soft.h"
#include "../couleurs.h"
#include "../equipe.h"
#include "../geovertex.h"
#include "calculs.h"
#include "../dbg.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern int VIT_gi_Ab;       /* essai.c */
extern int VIT_gi_Equipe;   /* the same; 32: lamps added by the game's thread */

#define MOST 5000           /* what an array of the big buffer holds; past it the engine writes over the next */

/* The lamps of an object, in the area. */
#define LAMPS 16
#define PART 64
typedef struct
{
    const Vec3 *normals, *points;
    int num, turnX, turnYZ;
    tCol_Lamp lamps[];
} tLamps;

static struct
{
    const tGEOGRO* geo; const unsigned int* source; int num;
    const tLamps* lamps;    /* and these on it; NULL: none */
    int light, final;       /* the array is not written yet */
    int add; unsigned int ambient;
} now;

typedef struct
{
    unsigned int* out; const unsigned int* source;      /* none: `ambient` everywhere */
    const uint16_t* splitFrom;
    unsigned int mask, alpha, ambient;
    int add, num, all;
    const tLamps* lamps;
} tJob;

/* What a lamp reaches, and what moves, is in arrays that the next object writes over. The game's thread copies them here,
   in plain memory, and the other core does the slow part: from here to the graphics chip's. Used from the start again
   once all that was put aside is done. */
#define AREA (512 * 1024)
#define FEW 64              /* vertices; below, writing them at once costs no more */
static unsigned char area[AREA] __attribute__((aligned(64)));
static int areaUsed;
static struct { const tGEOGRO* geo; const int* from; const unsigned int* copy; } copied[4]; static int copiedNum;

void* COL_Room(int bytes)
{
    unsigned char* const to = area + areaUsed;

    if (bytes > AREA - areaUsed)
        return NULL;
    areaUsed += (bytes + 63) & ~63;
    return to;
}

static void* area_copy(const void* from, int bytes)
{
    void* const to = COL_Room(bytes);

    if (to)
        memcpy(to, from, bytes);
    return to;
}

static const unsigned int* colors_copy(const tGEOGRO* geo, const int* from)
{
    const unsigned int* to;
    int i;

    for (i = 0; i < copiedNum; i++)
        if (copied[i].geo == geo && copied[i].from == from)
            return copied[i].copy;
    to = area_copy(from, sizeof(int) * geo->vertexNum);
    if (to && copiedNum < 4)
    {
        copied[copiedNum].geo = geo; copied[copiedNum].from = from; copied[copiedNum++].copy = to;
    }
    return to;
}

static const Vec3* turning[64]; static int turningNum;     /* normals read where they are by what is put aside */

static void area_free(void)     /* everything put aside is done */
{
    areaUsed = copiedNum = turningNum = 0;
}

/* `n` vertices of an object, PART at most: from the one of number `first`, or those `pick` gives. LIGHT_Invert,
   LIGHT_l_AllBody. */
static void light_part(const tLamps* l, const unsigned int* source, const uint16_t* pick, int first, int n, unsigned int* to)
{
    Vec3 normals[PART + 1], picked[PART];
    const Vec3* points = &l->points[first];
    const float x = l->turnX ? l->turnYZ ? 1.0f : -1.0f : l->turnYZ ? -1.0f : 1.0f, yz = l->turnYZ ? -1.0f : 1.0f;
    const float32x4_t turn[3] = { { x, yz, yz, x }, { yz, yz, x, yz }, { yz, x, yz, yz } };
    const tCol_Lamp* lamp;
    int i;

    if (pick)
    {
        for (i = 0; i < n; i++)
        {
            to[i] = source ? source[pick[i]] : 0;
            normals[i] = l->normals[pick[i]];
        }
        if (l->points)
        {
            for (i = 0; i < n; i++)
                picked[i] = l->points[pick[i]];
            points = picked;
        }
    }
    else
    {
        if (source) memcpy(to, &source[first], sizeof(int) * n); else memset(to, 0, sizeof(int) * n);
        memcpy(normals, &l->normals[first], sizeof(Vec3) * n);
    }
    for (i = 0; i < 3 * n; i += 12)
    {
        float* const f = &normals[0].x + i;

        vst1q_f32(f, vmulq_f32(vld1q_f32(f), turn[0]));
        if (i + 4 < 3 * n) vst1q_f32(f + 4, vmulq_f32(vld1q_f32(f + 4), turn[1]));
        if (i + 8 < 3 * n) vst1q_f32(f + 8, vmulq_f32(vld1q_f32(f + 8), turn[2]));
    }
    for (lamp = l->lamps; lamp < &l->lamps[l->num]; lamp++)
        if (lamp->point)
            CAL_LightPoint(&lamp->light, to, normals, points, &lamp->at, lamp->squaredNear, lamp->squaredFar, lamp->inverseSpan, n);
        else
            CAL_LightDirection(&lamp->light, to, normals, &lamp->at, lamp->inverseSpan, lamp->always, n);
}

void COL_Stale(void)
{
    copiedNum = 0;
}

typedef struct { Vec3* out; const Vec3* from; const uint16_t* splitFrom; int num, split; } tVectors;

static void write_vectors(const void* p)
{
    const tVectors* const j = p;
    int i;

    memcpy(j->out, j->from, sizeof(Vec3) * j->num);
    for (i = 0; i < j->split; i++)
        j->out[j->num + i] = j->from[j->splitFrom[i]];
}

static void write_job(const void* p)
{
    const tJob* const j = p;
    unsigned int some[256] __attribute__((aligned(16)));
    int i, k, n;

    if (j->lamps)
    {
        for (i = 0; i < j->all; i += n)
        {
            const int own = i < j->num;

            n = (own ? j->num : j->all) - i;
            n = n < PART ? n : PART;
            light_part(j->lamps, j->source, own ? NULL : &j->splitFrom[i - j->num], own ? i : 0, n, some);
            if (j->add)
                CAL_AddColor(j->ambient, some, n, some);
            CAL_DeviceColors(&j->out[i], (const int*)some, j->mask, j->alpha, n);
        }
        return;
    }
    if (!j->source)
    {
        CAL_FillColor(j->out, j->mask ^ (j->alpha | j->ambient), j->all);
        return;
    }
    for (i = 0; i < j->num; i += n)
    {
        const unsigned int* from = &j->source[i];

        n = j->num - i < 256 ? j->num - i : 256;
        if (j->add)
        {
            CAL_AddColor(j->ambient, from, n, some);
            from = some;
        }
        CAL_DeviceColors(&j->out[i], (const int*)from, j->mask, j->alpha, n);
    }
    for (; i < j->all; i += n)
    {
        n = j->all - i < 256 ? j->all - i : 256;
        for (k = 0; k < n; k++)
            some[k] = j->source[j->splitFrom[i + k - j->num]];
        if (j->add)
            CAL_AddColor(j->ambient, some, n, some);
        CAL_DeviceColors(&j->out[i], (const int*)some, j->mask, j->alpha, n);
    }
}

/* Somebody needs them in their array after all. */
static void lamps_body(void* arg, int first, int end)
{
    unsigned int* const to = arg;
    int i;

    for (i = first * PART; i < end * PART && i < now.num; i += PART)
        light_part(now.lamps, now.source, NULL, i, now.num - i < PART ? now.num - i : PART, &to[i]);
}

static void write_light(unsigned int* to)
{
    if (now.lamps)
    {
        EQP_Writes(to, sizeof(int) * now.num);
        EQP_Run(lamps_body, to, (now.num + PART - 1) / PART, 4);
    }
    else if (now.source) memcpy(to, now.source, sizeof(int) * now.num); else memset(to, 0, sizeof(int) * now.num);
}

static void write_final(unsigned int* to)
{
    write_light(to);
    if (now.add) CAL_AddColor(now.ambient, to, now.num, to);
}

#ifdef COULEURS_VERIFIE
/* Check build: the engine writes everything as it always did, and each thing made here is compared with it. */
void DBG_OutputDebugString(const char* format, ...);
static unsigned int posts, corners, needs, wrong, late, copies, vectors, full;
static struct { unsigned int *out, *want; int num; const void* geo; } kept[4096]; static int keptNum;

static void compare_array(const void* there, void (*write)(unsigned int*), const char* name)
{
    unsigned int mine[MOST];

    write(mine);
    needs++;
    if (memcmp(mine, there, sizeof(int) * now.num) && wrong++ < 30)
        DBG_OutputDebugString("COULEURS AILLEURS difference: tableau %s, objet %p, %d\n", name, (void*)now.geo, now.num);
}

static void compare_kept(void)
{
    static unsigned int said;
    int i;

    for (i = 0; i < keptNum; i++)
    {
        if (memcmp(kept[i].out, kept[i].want, sizeof(int) * kept[i].num) && wrong++ < 30)
            DBG_OutputDebugString("COULEURS AILLEURS difference: objet %p, %d sommets\n", kept[i].geo, kept[i].num);
        free(kept[i].want);
    }
    keptNum = 0;
    if (posts - said >= 100000 || !said && posts)
    {
        said = posts;
        DBG_OutputDebugString("COULEURS AILLEURS %u jeux (%u milliers de sommets), %u tableaux, %u differences, %u restes ; %u copies, %u jeux de sommets, %u sans place\n", posts, corners / 1000, needs, wrong, late, copies, vectors, full);
    }
}
#define ALWAYS_WRITTEN 0
#else
#define ALWAYS_WRITTEN 1
#endif

int COL_Begin(const tGEOGRO* geo, const int* source, int num)
{
    COL_Drop();
    if (!VIT_gi_Ab || num <= 0 || num > MOST)
        return 0;
    now.geo = geo; now.source = (const unsigned int*)source; now.num = num; now.lamps = NULL;
    now.light = 1;
    return ALWAYS_WRITTEN;
}

#ifdef COULEURS_VERIFIE
static tLamps* noted;
static unsigned int lampObjects, lampVertices, lampNow, lampMoving, lampFull, lampTurned;

/* The engine has lit it as it always did. */
void COL_LampsAdded(void)
{
    if (!noted)
        return;
    now.lamps = noted; now.light = 1; now.final = 0;
    noted = NULL;
    if (++lampObjects % 5000 == 0)
        DBG_OutputDebugString("COULEURS LAMPES %u objets (%u milliers de sommets), %u relus tout de suite, %u copies, %u sans place, %u attentes ; place prise %d\n",
                              lampObjects, lampVertices / 1000, lampNow, lampMoving, lampFull, lampTurned, areaUsed);
}
#define LAMPS_NOW() (lampNow += now.lamps != NULL)
#define LAMPS_FULL() (lampFull++)
#define LAMPS_TURNED() (lampTurned++)
#else
#define LAMPS_NOW() ((void)0)
#define LAMPS_FULL() ((void)0)
#define LAMPS_TURNED() ((void)0)
#endif

int COL_Lamps(const tGEOGRO* geo, const tCol_Lamp* lamps, int num, const Vec3* normals, const Vec3* points, int moving, int turnX, int turnYZ)
{
    const int vertices = (int)geo->vertexNum, before = areaUsed;
    const unsigned int* source = now.source;
    tLamps* l;
    int i, reached = 0;

    if (!VIT_gi_Ab || (VIT_gi_Equipe & 32) || vertices < FEW || vertices > MOST || num > LAMPS || now.light && (now.geo != geo || now.num != vertices))
        return 0;
    for (i = 0; i < num; i++)
        reached |= lamps[i].point;
    l = COL_Room(sizeof(*l) + sizeof(tCol_Lamp) * num);
    if (l && !now.light)    /* its own colours are in the array already, and nowhere else */
        source = area_copy(gpst_DX_stDD->bigBuffer->data1LightColors, sizeof(int) * vertices);
    if (l && moving)
    {
        normals = area_copy(normals, sizeof(Vec3) * vertices);
        if (reached)
            points = area_copy(points, sizeof(Vec3) * vertices);
    }
    if (!l || !now.light && !source || !normals || reached && !points || !moving && turningNum == 64)
    {
        areaUsed = before;
        LAMPS_FULL();
        return 0;
    }
    if (!moving)
    {
        for (i = 0; i < turningNum && turning[i] != normals; i++)
            ;
        if (i == turningNum)
            turning[turningNum++] = normals;
    }
    l->normals = normals; l->points = reached ? points : NULL;
    l->num = num; l->turnX = turnX; l->turnYZ = turnYZ;
    memcpy(l->lamps, lamps, sizeof(tCol_Lamp) * num);
    now.geo = geo; now.num = vertices;
#ifdef COULEURS_VERIFIE
    if (!now.light)
        now.lamps = NULL;
    now.source = source;
    noted = l; lampVertices += vertices; lampMoving += moving != 0;
    return 0;
#else
    now.source = source; now.lamps = l; now.light = 1; now.final = 0;
    return 1;
#endif
}

void COL_TurnNormals(const Vec3* normals)
{
    int i;

    for (i = 0; i < turningNum; i++)
        if (turning[i] == normals)
        {
            LAMPS_TURNED();
            EQP_FinishPosts();
            return;
        }
}

int COL_Final(int add, unsigned int ambient)
{
    if (!now.light)
        return 0;
    now.add = add; now.ambient = add ? ambient : 0;
    now.final = 1;
    return ALWAYS_WRITTEN;
}

void COL_Light(void)
{
    if (!now.light)
        return;
    LAMPS_NOW();
#ifdef COULEURS_VERIFIE
    compare_array(gpst_DX_stDD->bigBuffer->data1LightColors, write_light, "lampes");
#else
    write_light((unsigned int*)gpst_DX_stDD->bigBuffer->data1LightColors);
#endif
    now.light = 0;
}

void COL_Need(void)
{
    if (!now.final)
        return;
    LAMPS_NOW();
#ifdef COULEURS_VERIFIE
    compare_array(gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow, write_final, "final");
#else
    write_final((unsigned int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow);
#endif
    now.final = 0;
}

void COL_Drop(void)
{
    now.light = now.final = 0;
    now.geo = NULL; now.lamps = NULL;
}

int COL_Post(const tGEOGRO* geo, const int* colors, unsigned int mask, unsigned int alpha, int solid, unsigned int* out, int num)
{
    tJob j;
    int made = 0;       /* from what is noted, with or without colours of its own */

    if (!VIT_gi_Ab || num <= 0)
        return 0;
    j.out = out; j.mask = mask; j.alpha = alpha; j.all = num; j.num = geo->vertexNum;
    j.splitFrom = geo->splitFrom; j.add = 0; j.ambient = 0; j.source = NULL; j.lamps = NULL;
    if (!colors)
        j.ambient = solid;
    else if (colors == (const int*)gpst_DX_stDD->bigBuffer->data3FinalColorWithShadow)
    {
        if (now.final && now.geo == geo && now.num >= j.num)
        {
            j.source = now.source; j.add = now.add; j.ambient = now.ambient; j.lamps = now.lamps;
            made = 1;
        }
        else if (now.final)     /* not written yet */
        {
#ifdef COULEURS_VERIFIE
            late++;
#endif
            return 0;
        }
    }
    else if (now.geo == geo && now.num >= j.num && colors == (const int*)now.source)
        j.source = now.source;
    if (colors && !j.source && !made)
    {
        if (j.num < FEW || !(j.source = colors_copy(geo, colors)))
        {
#ifdef COULEURS_VERIFIE
            full += j.num >= FEW;
#endif
            return 0;
        }
#ifdef COULEURS_VERIFIE
        copies++;
#endif
    }
#ifdef COULEURS_VERIFIE
    if (keptNum < 4096)
    {
        unsigned int* const want = malloc(sizeof(int) * num);
        const unsigned int one = GVX_ui_SolidColor(mask, alpha, solid);
        int i;

        for (i = 0; i < num; i++)
        {
            const unsigned int packed = colors ? mask ^ (alpha | colors[i < j.num ? i : geo->splitFrom[i - j.num]]) : 0;

            want[i] = colors ? packed & 0xFF00FF00 | ((uint8_t)packed << 16) | ((packed >> 16) & 0xff) : one;
        }
        kept[keptNum].out = out; kept[keptNum].want = want; kept[keptNum].num = num; kept[keptNum++].geo = geo;
        posts++; corners += num;
    }
#endif
    if (num < 24)
        write_job(&j);
    else
        EQP_Post(write_job, &j, sizeof(j), j.lamps ? num * (2 + 2 * j.lamps->num) : num);
    return 1;
}

int COL_Vectors(const tGEOGRO* geo, const void* from, void* out)
{
    tVectors j;

    if (!VIT_gi_Ab || (int)geo->vertexNum < FEW || !(j.from = area_copy(from, sizeof(Vec3) * geo->vertexNum)))
        return 0;
    j.out = out; j.splitFrom = geo->splitFrom; j.num = geo->vertexNum; j.split = geo->splitNum;
#ifdef COULEURS_VERIFIE
    if (keptNum < 4096)
    {
        Vec3* const want = malloc(sizeof(Vec3) * (j.num + j.split));
        int i;

        memcpy(want, from, sizeof(Vec3) * j.num);
        for (i = 0; i < j.split; i++)
            want[j.num + i] = ((const Vec3*)from)[geo->splitFrom[i]];
        kept[keptNum].out = out; kept[keptNum].want = (unsigned int*)want; kept[keptNum].num = 3 * (j.num + j.split); kept[keptNum++].geo = geo;
        vectors++;
    }
#endif
    EQP_Post(write_vectors, &j, sizeof(j), j.num);
    return 1;
}

/* The picture between two of the game's (gxm_render.cpp) has each object half way, by its matrix. A character's limbs are not
   in its matrix but in its vertices, made here once a frame of the game: it slid at 60 pictures a second with legs that moved
   at 30. What each deformed object's vertices were is kept, by object and by mesh, and that picture gets the middle. */
#define POSES 256
#define POSE_VERTICES (16 * 1024)       /* of a picture */
#define POSE_JUMP 0.75f                 /* metres in one picture: another pose, not a movement */
#define POSE_STILL 0.0005f
typedef struct { const void* gao; const tGEOGRO* geo; int num; const Vec3* at; } tPose;
static tPose poses[2][POSES];
static Vec3 poseAt[2][POSE_VERTICES] __attribute__((aligned(16)));
static int poseNum[2], poseUsed[2], poseSide, posePicture;
static struct { int pictures, seen, moved, jumps, none, full, vertices; float farthest; } poseCount;
extern volatile int pf_between_off;

int COL_Pose(const void* gao, const tGEOGRO* geo, const Vec3* from, const Vec3** now, const Vec3** was)
{
    const int picture = gpst_DX_stDD->rasters[4].kind, num = geo->vertexNum, bytes = sizeof(Vec3) * num;
    const int step = num > 64 ? num / 64 : 1;
    tPose* p;
    float most = 0.0f;
    int i;

    *now = *was = NULL;
    if (picture != posePicture)
    {
        poseSide ^= 1;
        poseNum[poseSide] = poseUsed[poseSide] = 0;
        if (picture != posePicture + 1)
            poseNum[poseSide ^ 1] = 0;
        posePicture = picture;
        if (++poseCount.pictures == 300)
        {
            DBG_OutputDebugString("POSES: sur 300 images, %d objets deformes, %d a mi-chemin (au plus %d mm), %d sauts, %d nouveaux, %d sans place, %d sommets par image\n",
                                  poseCount.seen, poseCount.moved, (int)(poseCount.farthest * 500.0f), poseCount.jumps, poseCount.none,
                                  poseCount.full, poseCount.vertices / 300);
            memset(&poseCount, 0, sizeof(poseCount));
        }
    }
    if (pf_between_off || num <= 0)
        return 0;
    for (p = poses[poseSide]; p < &poses[poseSide][poseNum[poseSide]]; p++)
        if (p->gao == gao && p->geo == geo && p->num == num && !memcmp(p->at, from, bytes))
            break;                      /* once more in this picture: a reflection, another layer */
    if (p == &poses[poseSide][poseNum[poseSide]])
    {
        poseCount.seen++; poseCount.vertices += num;
        if (poseNum[poseSide] == POSES || poseUsed[poseSide] + num > POSE_VERTICES)
        {
            poseCount.full++;
            return 0;
        }
        p->gao = gao; p->geo = geo; p->num = num;
        p->at = memcpy(&poseAt[poseSide][poseUsed[poseSide]], from, bytes);
        poseUsed[poseSide] += (num + 3) & ~3;       /* the next one aligned too */
        poseNum[poseSide]++;
    }
    *now = p->at;
    for (p = poses[poseSide ^ 1], i = poseNum[poseSide ^ 1]; i > 0 && (p->gao != gao || p->geo != geo || p->num != num); i--)
        p++;
    if (i <= 0)
    {
        poseCount.none++;
        return 0;
    }
    for (i = 0; i < num; i += step)
    {
        const float x = p->at[i].x - (*now)[i].x, y = p->at[i].y - (*now)[i].y, z = p->at[i].z - (*now)[i].z;
        const float far = x * x + y * y + z * z;

        most = far > most ? far : most;
    }
    if (!(most < POSE_JUMP * POSE_JUMP))
    {
        poseCount.jumps++;
        return 0;
    }
    if (most < POSE_STILL * POSE_STILL)
        return 0;
    if (sqrtf(most) > poseCount.farthest)
        poseCount.farthest = sqrtf(most);
    poseCount.moved++;
    *was = p->at;
    return 1;
}

typedef struct { Vec3* out; const Vec3 *now, *was; const uint16_t* splitFrom; int num, split; } tPoseJob;

static void write_pose(const void* arg)
{
    const tPoseJob* const j = arg;
    const float *a = &j->now->x, *b = &j->was->x;
    float* out = &j->out->x;
    int n = 3 * j->num, i;

    memcpy(out, a, sizeof(Vec3) * j->num);
    out += n;
    for (i = 0; i < j->split; i++, out += 3)
        memcpy(out, &j->now[j->splitFrom[i]], sizeof(Vec3));
    for (; n >= 4; n -= 4, a += 4, b += 4, out += 4)
        vst1q_f32(out, vmulq_n_f32(vaddq_f32(vld1q_f32(a), vld1q_f32(b)), 0.5f));
    for (; n > 0; n--)
        *out++ = 0.5f * (*a++ + *b++);
    for (i = 0; i < j->split; i++, out += 3)
    {
        const Vec3 *const x = &j->now[j->splitFrom[i]], *const y = &j->was[j->splitFrom[i]];

        out[0] = 0.5f * (x->x + y->x); out[1] = 0.5f * (x->y + y->y); out[2] = 0.5f * (x->z + y->z);
    }
}

void COL_PoseVectors(const tGEOGRO* geo, const Vec3* now, const Vec3* was, void* out, int later)
{
    const tPoseJob j = { out, now, was, geo->splitFrom, geo->vertexNum, geo->splitNum };

    if (later && VIT_gi_Ab && j.num >= FEW)
        EQP_Post(write_pose, &j, sizeof(j), 2 * j.num);
    else
        write_pose(&j);
}

void COL_Finish(void)
{
    COL_Drop();
    EQP_FinishPosts();
    area_free();
}

/* Before a picture is handed over (port/src/lib/winapi/d3d9_device.cpp). */
void VIT_BeforeSubmit(void)
{
    EQP_FinishPosts();
    area_free();
#ifdef COULEURS_VERIFIE
    compare_kept();
#endif
}
