#include "geosprite.h"

#include "sprites.h"
#include "math.h"
#include "time.h"

/* The index the explode generator puts in the first element to say
   that this list is its own: positions and sizes together rather than
   positions alone, and an offset in the second element. See
   GFX_SetNumberOfSprites in gfxexplode.c. */
#define GSP_C0DE 0xC0DE

int GSP_i_QuadCount(const struct sGeoSprites* sprites)
{
    return sprites ? (int)sprites->num : 0;
}

void GSP_Walk(const struct sGeoSprites* sprites, const tGsp_Source* src,
              GSP_pfn_Emit emit, void* user)
{
    tGdi_SpriteQuad        quad;
    tGdi_SpriteQuad* const out = &quad;
    const tGeoSpriteElem*  elem;
    const tGeoSpriteElem*  elemEnd;
    const int*             colors;
    const int*             second;
    int                    color;
    float rightX, rightY, rightZ;
    float upX, upY, upZ;
    float c1x, c1y, c1z;
    float c2x, c2y, c2z;
    float c3x, c3y, c3z;
    float c4x, c4y, c4z;

    if (!sprites || !src || !src->matrix || !emit)
        return;

    colors = src->colors;
    second = src->second;
    color = src->mask ^ (src->alpha | (int)src->solidColor);

    /* The two axes a corner is built along, out of the matrix's first
       two columns -- so a sprite faces whatever the matrix faces. The
       right-hand axis is negated and carries the batch's aspect
       ratio; the up axis carries only the size. Both are as the other
       renderer computes them. */
    rightX = -(src->matrix->v1.x * sprites->globalSize * sprites->globalRatio);
    rightY = -(src->matrix->v2.x * sprites->globalSize * sprites->globalRatio);
    rightZ = -(src->matrix->v3.x * sprites->globalSize * sprites->globalRatio);
    upX = src->matrix->v1.y * sprites->globalSize;
    upY = src->matrix->v2.y * sprites->globalSize;
    upZ = src->matrix->v3.y * sprites->globalSize;

    c1x = -rightX - upX;
    c1y = -rightY - upY;
    c1z = -rightZ - upZ;
    c2x = rightX - upX;
    c2y = rightY - upY;
    c2z = rightZ - upZ;
    c3x = upX + rightX;
    c3y = upY + rightY;
    c3z = upZ + rightZ;
    c4x = upX - rightX;
    c4y = upY - rightY;
    c4z = upZ - rightZ;

    elem = sprites->spriteElems;
    elemEnd = &elem[sprites->num];

    if (elem->idx == GSP_C0DE)
    {
        /* The explode generator's layout: the second element holds an
           offset into the positions and the colours, and each position
           carries its own size beside it. */
        int                     offset = elem[1].idx;
        const tSpriteC0DEData*  c0de;
        const tSpriteC0DEData*  c0deEnd;

        c0de = &((const tSpriteC0DEData*)src->positions)[offset];
        c0deEnd = &c0de[sprites->num];
        if (colors)
            colors = &colors[offset];
        if (second)
            second += offset;

        for (; c0de < c0deEnd; c0de++)
        {
            double size;

            if (colors)
            {
                color = src->mask ^ (src->alpha | *colors);
                /* Preserved: elem still points at the sentinel, so
                   this reads the second colour set at index 0xC0DE
                   rather than at this sprite's own. */
                if (second)
                    color = second[elem->idx] | color & 0xFFFFFF;
                colors++;
            }
            else if (second)
            {
                color = second[elem->idx] | color & 0xFFFFFF;
            }
            out->color = color;

            /* Preserved: a double, so each corner is worked out at
               double precision and rounded once on the way into the
               float. */
            size = c0de->f1;
            out->v1.x = (float)(c1x * size + c0de->v1.x);
            out->v1.y = (float)(c1y * size + c0de->v1.y);
            out->v1.z = (float)(c1z * size + c0de->v1.z);
            out->v2.x = (float)(c2x * size + c0de->v1.x);
            out->v2.y = (float)(c2y * size + c0de->v1.y);
            out->v2.z = (float)(c2z * size + c0de->v1.z);
            out->v3.x = (float)(c3x * size + c0de->v1.x);
            out->v3.y = (float)(c3y * size + c0de->v1.y);
            out->v3.z = (float)(c3z * size + c0de->v1.z);
            out->v4.x = (float)(c4x * size + c0de->v1.x);
            out->v4.y = (float)(c4y * size + c0de->v1.y);
            out->v4.z = (float)(c4z * size + c0de->v1.z);
            emit(user, out);
        }
        return;
    }

    {
        /* Counts the sprites for the wobble's phase, and starts at one
           rather than nought because it is stepped before it is
           used. */
        float wave = 0.0f;

        for (; elem < elemEnd; ++elem)
        {
            double      size;
            const Vec3* base;

            wave = wave + 1.0f;
            if (colors)
            {
                int idx = elem->idx;

                color = src->mask ^ (src->alpha | colors[idx]);
                if (second)
                    color = second[idx] | color & 0xFFFFFF;
            }
            else if (second)
            {
                color = second[elem->idx] | color & 0xFFFFFF;
            }
            out->color = color;

            size = elem->size;
            base = &(((const Vec3*)src->positions)[elem->idx]);
            out->v1.x = (float)(c1x * size + base->x);
            out->v1.y = (float)(c1y * size + base->y);
            out->v1.z = (float)(c1z * size + base->z);
            out->v2.x = (float)(c2x * size + base->x);
            out->v2.y = (float)(c2y * size + base->y);
            out->v2.z = (float)(c2z * size + base->z);
            out->v3.x = (float)(c3x * size + base->x);
            out->v3.y = (float)(c3y * size + base->y);
            out->v3.z = (float)(c3z * size + base->z);
            out->v4.x = (float)(c4x * size + base->x);
            out->v4.y = (float)(c4y * size + base->y);
            out->v4.z = (float)(c4z * size + base->z);

            if (src->waveSprite)
            {
                /* Two of the four corners only, which is what makes
                   this a shear rather than a shift: the quad leans
                   instead of moving. */
                double sine = MATH_GetSin(wave);
                double wobble = sine
                                * MATH_GetSin((float)(sine * TIM_gul_TicksCount
                                                      * 2.5))
                                * 0.2;

                out->v1.x = (float)(out->v1.x + wobble);
                out->v2.x = (float)(wobble + out->v2.x);
            }
            emit(user, out);
        }
    }
}

/* ------------------------------------------------ the array form */

static void GSP_l_Append(void* user, const tGdi_SpriteQuad* quad)
{
    tGdi_SpriteQuad** next = (tGdi_SpriteQuad**)user;

    **next = *quad;
    (*next)++;
}

void GSP_BuildQuads(tGdi_SpriteQuad* out, const struct sGeoSprites* sprites,
                    const tGsp_Source* src)
{
    tGdi_SpriteQuad* next = out;

    if (!out)
        return;
    GSP_Walk(sprites, src, GSP_l_Append, &next);
}

#ifdef __vita__
#include <arm_neon.h>
#include "couleurs.h"
#include "equipe.h"
extern int VIT_gi_Equipe;       /* vita/equipe.c; 16: every corner written by the game's thread */
#define GSP_WAVES 256

/* The wobble of the first num sprites of a batch. It hangs on the sprite's
   rank and on the clock alone, and every batch of a picture used to work it
   out again, two sines a sprite. */
static const double* GSP_l_Waves(int num)
{
    static double waves[GSP_WAVES];
    static int known;
    static float at;

    if (at != TIM_gul_TicksCount)
    {
        at = TIM_gul_TicksCount;
        known = 0;
    }
    for (; known < num; known++)
    {
        double sine = MATH_GetSin((float)(known + 1));

        waves[known] = sine * MATH_GetSin((float)(sine * TIM_gul_TicksCount * 2.5)) * 0.2;
    }
    return waves;
}

typedef struct { float x, y, z; unsigned int color; float uv[2]; } tGspCorner;
typedef struct { Vec3 base; float size; unsigned int color; } tGspSprite;
typedef struct
{
    tGspCorner* out; const tGspSprite* from; const double* wave;
    float c1[3], c2[3];
    unsigned int mask, alpha, rounding;
    int num;
} tGspJob;

static void GSP_l_WriteBody(const void* p)
{
    const tGspJob* const job = (const tGspJob*)p;
    const float32x2_t uv11 = vdup_n_f32(1.0f), uv00 = vdup_n_f32(0.0f);
    const float32x2_t uv01 = vset_lane_f32(1.0f, uv00, 1), uv10 = vset_lane_f32(1.0f, uv00, 0);
    const double c1x = job->c1[0], c1y = job->c1[1], c1z = job->c1[2], c2x = job->c2[0], c2y = job->c2[1], c2z = job->c2[2];
    const unsigned int mask = job->mask, alpha = job->alpha;
    const double* wave = job->wave;
    const tGspSprite* from = job->from;
    const tGspSprite* const end = from + job->num;
    tGspCorner* o = job->out;
    unsigned int mine;

    __asm__ volatile("vmrs %0, fpscr" : "=r"(mine));
    __asm__ volatile("vmsr fpscr, %0" : : "r"(job->rounding) : "memory");
    for (; from < end; from++, o += 6)
    {
        /* A product of two floats is exact in a double, so taking it away is
           adding the opposite corner's. */
        const double size = from->size;
        const double x = from->base.x, y = from->base.y, z = from->base.z;
        const double p1x = c1x * size, p1y = c1y * size, p1z = c1z * size;
        const double p2x = c2x * size, p2y = c2y * size, p2z = c2z * size;
        float v1x = (float)(x + p1x), v2x = (float)(x + p2x);
        const float v1y = (float)(y + p1y), v1z = (float)(z + p1z);
        const float v3x = (float)(x - p1x), v3y = (float)(y - p1y), v3z = (float)(z - p1z);
        unsigned int color = mask ^ (alpha | from->color);

        color = color & 0xFF00FF00 | ((color >> 16) & 0xff) | ((color & 0xff) << 16);
        if (wave)
        {
            v1x = (float)(v1x + *wave);
            v2x = (float)(*wave + v2x);
            wave++;
        }
        o[0].x = v1x; o[0].y = v1y; o[0].z = v1z; o[0].color = color; vst1_f32(o[0].uv, uv11);
        o[1].x = v2x; o[1].y = (float)(y + p2y); o[1].z = (float)(z + p2z); o[1].color = color; vst1_f32(o[1].uv, uv01);
        o[2].x = v3x; o[2].y = v3y; o[2].z = v3z; o[2].color = color; vst1_f32(o[2].uv, uv00);
        o[3].x = v1x; o[3].y = v1y; o[3].z = v1z; o[3].color = color; vst1_f32(o[3].uv, uv11);
        o[4].x = v3x; o[4].y = v3y; o[4].z = v3z; o[4].color = color; vst1_f32(o[4].uv, uv00);
        o[5].x = (float)(x - p2x); o[5].y = (float)(y - p2y); o[5].z = (float)(z - p2z); o[5].color = color; vst1_f32(o[5].uv, uv10);
    }
    __asm__ volatile("vmsr fpscr, %0" : : "r"(mine) : "memory");
}

int GSP_b_WriteTriangles(void* out, const struct sGeoSprites* sprites,
                         const tGsp_Source* src, int later)
{
    const Vec3* const positions = (const Vec3*)src->positions;
    const int* const colors = src->colors;
    const int num = (int)sprites->num;
    const tGeoSpriteElem* elem = sprites->spriteElems;
    float rightX, rightY, rightZ, upX, upY, upZ;
    tGspSprite* to;
    tGspJob job;
    int i;

    if (!out || !src->matrix || src->second || (src->waveSprite && num > GSP_WAVES) || !num
        || elem->idx == GSP_C0DE)
        return 0;
    rightX = -(src->matrix->v1.x * sprites->globalSize * sprites->globalRatio);
    rightY = -(src->matrix->v2.x * sprites->globalSize * sprites->globalRatio);
    rightZ = -(src->matrix->v3.x * sprites->globalSize * sprites->globalRatio);
    upX = src->matrix->v1.y * sprites->globalSize;
    upY = src->matrix->v2.y * sprites->globalSize;
    upZ = src->matrix->v3.y * sprites->globalSize;
    job.c1[0] = -rightX - upX; job.c1[1] = -rightY - upY; job.c1[2] = -rightZ - upZ;
    job.c2[0] = rightX - upX; job.c2[1] = rightY - upY; job.c2[2] = rightZ - upZ;
    /* The third and fourth corners are the first two on the other side: the
       opposite of these to the bit, except that nought has no opposite. */
    for (i = 0; i < 3; i++)
        if (job.c1[i] == 0.0f || job.c2[i] == 0.0f)
            return 0;
    if (!(to = (tGspSprite*)COL_Room(num * (int)sizeof(*to))))
        return 0;
    /* What the next sprites write over, in one piece: the corners, seven times as much, are another core's. */
    job.from = to;
    for (i = 0; i < num; i++, elem++, to++)
    {
        to->base = positions[elem->idx];
        to->size = elem->size;
        to->color = colors ? (unsigned int)colors[elem->idx] : src->solidColor;
    }
    job.out = (tGspCorner*)out; job.num = num;
    job.mask = src->mask; job.alpha = src->alpha;
    job.wave = src->waveSprite ? GSP_l_Waves(num) : NULL;       /* stays until the clock moves: they are done by then */
    __asm__ volatile("vmrs %0, fpscr" : "=r"(job.rounding));
    if (later && num >= 8 && !(VIT_gi_Equipe & 16))
        EQP_Post(GSP_l_WriteBody, &job, sizeof(job), 32 * num);
    else
        GSP_l_WriteBody(&job);
    return 1;
}
#endif
