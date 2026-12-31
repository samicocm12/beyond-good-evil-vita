/* See calculs.h. Four values at a time where the engine does one, and in
   single precision where the original program's wider intermediates never
   reach the picture. */
#define CALCULS_SANS_CONTROLE
#include "../common.h"
#include "../memory.h"
#include "../dbg.h"
#include "../math.h"
#include "../soft.h"
#include "../lights.h"
#include "../equipe.h"
#include "calculs.h"
#include <arm_neon.h>
extern int VIT_gi_Ab;           /* essai.c */
#include <math.h>
#ifdef CALCULS_VERIFIE
#include <stdlib.h>
#endif
#include <string.h>

typedef float32x4_t   f4;
typedef uint32x4_t    u4;
typedef float32x4x3_t v4;       /* four vectors: all x, all y, all z */

#define ALWAYS static inline __attribute__((always_inline))
#define F(x)   vdupq_n_f32(x)

ALWAYS v4 load(const Vec3* v) { return vld3q_f32(&v->x); }
ALWAYS v4 sub(v4 a, v4 b) { v4 r = { { vsubq_f32(a.val[0], b.val[0]), vsubq_f32(a.val[1], b.val[1]), vsubq_f32(a.val[2], b.val[2]) } }; return r; }
ALWAYS v4 all(const Vec3* v) { v4 r = { { F(v->x), F(v->y), F(v->z) } }; return r; }
ALWAYS f4 dot(v4 a, v4 b) { return vmlaq_f32(vmlaq_f32(vmulq_f32(a.val[0], b.val[0]), a.val[1], b.val[1]), a.val[2], b.val[2]); }

/* One over the square root: each step doubles the right digits, 8 bits at
   first. Nothing gives infinity, as one over it would. */
ALWAYS f4 rsqrt(f4 x, int steps)
{
    f4 e = vrsqrteq_f32(x);

    while (steps--)
        e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(e, e), x));
    return e;
}

/* ---- water ------------------------------------------------------------ */

/* Every value with the one to its right and the one below: none of the
   three has been written yet when it is read, so four at a time gives the
   same answer. */
ALWAYS void blur_row(float* p, const float* below, int cells)
{
    const f4 third = F(0.33333299f);
    const int num = cells * 3;
    int i = 0;

    for (; i + 4 <= num; i += 4)
        vst1q_f32(p + i, vmulq_f32(vaddq_f32(vaddq_f32(vld1q_f32(below + i), vld1q_f32(p + i + 3)), vld1q_f32(p + i)), third));
    for (; i < num; i++)
        p[i] = (below[i] + p[i + 3] + p[i]) * 0.33333299f;
}

/* The second pass follows the first one row behind: the rows are still in
   the cache, and it reads just what it would have read afterwards. */
void CAL_BlurNormal(Vec3* normals, int rowLength, int rowCount)
{
    const int rows = rowCount - 1, cells = rowLength - 1;
    float* const p = &normals->x;
    const int stride = rowLength * 3;
    int row;

    if (rows <= 0 || cells <= 0)
        return;
    for (row = 0; row < rows; row++)
    {
        blur_row(p + row * stride, p + (row + 1) * stride, cells);
        if (row)
            blur_row(p + (row - 1) * stride, p + row * stride, cells);
    }
    blur_row(p + (rows - 1) * stride, p + rows * stride, cells);
}

/* The position is so large that single precision loses the place inside
   the cell, unless the 40000 is taken out first, wide, once a row. */
void CAL_WaterLine(Vec3* out, tWtrStruct2* map, int sizeLog2, float tiling, Vec3* start, Vec3* step,
                   int count, float choppyScale, float heightScale)
{
    const int side = 1 << sizeLog2, rowStride = side + 1;
    const double cells = (double)side * tiling;
    const double base = 40000.0 * cells, whole = floor(base);
    const f4 cellsPerMetre = F((float)cells), within = F((float)(base - whole));
    const int32x4_t before = vdupq_n_s32((int)((long long)whole & (side - 1))), mask = vdupq_n_s32(side - 1);
    const float scaleValues[4] = { choppyScale, choppyScale, heightScale, 0.0f };
    const f4 scale = vld1q_f32(scaleValues);
    const f4 x0 = F(start->x), y0 = F(start->y), z0 = F(start->z);
    static const float firstFour[4] = { 0.0f, 1.0f, 2.0f, 3.0f };
    f4 at = vld1q_f32(firstFour);
    int i, k;

    for (i = 0; i < count; i += 4, at = vaddq_f32(at, F(4.0f)))
    {
        const int here = count - i < 4 ? count - i : 4;
        const f4 x = vmlaq_n_f32(x0, at, step->x), y = vmlaq_n_f32(y0, at, step->y), z = vmlaq_n_f32(z0, at, step->z);
        const f4 u = vmlaq_f32(within, x, cellsPerMetre), v = vmlaq_f32(within, y, cellsPerMetre);
        int32x4_t cellX = vcvtq_s32_f32(u), cellY = vcvtq_s32_f32(v);
        float fractionX[4], fractionY[4];
        int32_t corner[4];
        f4 position[4];

        /* towards minus infinity, where the conversion goes towards nought */
        cellX = vaddq_s32(cellX, vreinterpretq_s32_u32(vcltq_f32(u, vcvtq_f32_s32(cellX))));
        cellY = vaddq_s32(cellY, vreinterpretq_s32_u32(vcltq_f32(v, vcvtq_f32_s32(cellY))));
        vst1q_f32(fractionX, vsubq_f32(u, vcvtq_f32_s32(cellX)));
        vst1q_f32(fractionY, vsubq_f32(v, vcvtq_f32_s32(cellY)));
        cellX = vandq_s32(vaddq_s32(cellX, before), mask);
        cellY = vandq_s32(vaddq_s32(cellY, before), mask);
        vst1q_s32(corner, vmlaq_n_s32(cellX, cellY, rowStride));
        {
            const float32x4x2_t xz = vzipq_f32(x, z), y_ = vzipq_f32(y, F(0.0f));
            const float32x4x2_t low = vzipq_f32(xz.val[0], y_.val[0]), high = vzipq_f32(xz.val[1], y_.val[1]);

            position[0] = low.val[0]; position[1] = low.val[1]; position[2] = high.val[0]; position[3] = high.val[1];
        }
        for (k = 0; k < here; k++)
        {
            const float* const near = &map[corner[k]].displacementX;
            const float* const far = near + 4 * rowStride;
            const f4 bottom = vld1q_f32(near), top = vld1q_f32(far);
            const f4 across = vld1q_dup_f32(&fractionX[k]), along = vld1q_dup_f32(&fractionY[k]);
            const f4 low = vmlaq_f32(bottom, vsubq_f32(vld1q_f32(near + 4), bottom), across);
            const f4 high = vmlaq_f32(top, vsubq_f32(vld1q_f32(far + 4), top), across);
            const f4 moved = vmlaq_f32(position[k], vmlaq_f32(low, vsubq_f32(high, low), along), scale);

            /* three values and no more: the next one may be another core's */
            vst1_f32(&out[i + k].x, vget_low_f32(moved));
            vst1q_lane_f32(&out[i + k].z, moved, 2);
        }
    }
}

void CAL_WaterShade(Vec3* vertices, Vec3* camera, Vec3* normalsOut, Vec3* reflectionOut, int* colorOut,
                    int rowLength, int* colorRamp)
{
    const int num = rowLength - 1;
    const v4 eye = all(camera);
    int i;

    for (i = 0; i < num; i += 4)
    {
        const int at = i < num - 4 ? i : num - 4;       /* the last four again, to end on the last */
        const v4 here = load(&vertices[at]);
        const v4 view = sub(here, eye);
        const v4 along = sub(load(&vertices[at + 1]), here), across = sub(load(&vertices[at + rowLength]), here);
        v4 n, r, kept;
        f4 length, facing, product, inverse, mirrored, distance, unit;
        uint32_t step[4];
        u4 there;

        n.val[0] = vmlsq_f32(vmulq_f32(across.val[1], along.val[2]), across.val[2], along.val[1]);
        n.val[1] = vmlsq_f32(vmulq_f32(across.val[2], along.val[0]), along.val[2], across.val[0]);
        n.val[2] = vmlsq_f32(vmulq_f32(along.val[1], across.val[0]), along.val[0], across.val[1]);
        length = dot(n, n);
        facing = vminq_f32(dot(view, n), F(0.0f));
        /* Rows or points on each other have no area: nought, as from the engine's table, not infinity times nought. */
        product = vmulq_f32(vmulq_f32(dot(view, view), length), length);
        inverse = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(rsqrt(product, 1)), vcgtq_f32(product, F(0.0f))));
        facing = vmulq_f32(inverse, facing);
        mirrored = vmulq_f32(facing, F(-2.0f));
        distance = vmulq_f32(inverse, length);
        r.val[0] = vmlaq_f32(vmulq_f32(n.val[0], mirrored), view.val[0], distance);
        r.val[1] = vmlaq_f32(vmulq_f32(n.val[1], mirrored), view.val[1], distance);
        r.val[2] = vmlaq_f32(vmulq_f32(n.val[2], mirrored), view.val[2], distance);
        vst3q_f32(&reflectionOut[at].x, r);

        vst1q_u32(step, vandq_u32(vcvtq_u32_f32(vmlaq_f32(F(256.0f), vmulq_f32(vmulq_f32(facing, facing), length), F(255.0f))), vdupq_n_u32(0x1FF)));

        there = vcgtq_f32(length, F(0.0f));
        unit = rsqrt(length, 2);
        kept = load(&normalsOut[at]);
        n.val[0] = vbslq_f32(there, vmulq_f32(n.val[0], unit), kept.val[0]);
        n.val[1] = vbslq_f32(there, vmulq_f32(n.val[1], unit), kept.val[1]);
        n.val[2] = vbslq_f32(there, vmulq_f32(n.val[2], unit), kept.val[2]);
        vst3q_f32(&normalsOut[at].x, n);

        colorOut[at] = colorRamp[step[0] + 1];
        colorOut[at + 1] = colorRamp[step[1] + 1];
        colorOut[at + 2] = colorRamp[step[2] + 1];
        colorOut[at + 3] = colorRamp[step[3] + 1];
    }
    colorOut[num] = colorOut[num - 1];
}

typedef struct { const tWms_Source* src; tWms_Vertex* out; } tVertexLoop;

static void vertex_rows(void* arg, int first, int end)
{
    const tWms_Source* const src = ((tVertexLoop*)arg)->src;
    const int columns = (int)src->columns;
    const v4 eye = all(&src->camera);
    int row, col;

    for (row = first; row < end; row++)
    {
        const Vec3* const pos = &src->positions[row * columns];
        const Vec3* const wave = &src->waves[row * columns];
        const unsigned int* const colors = &src->colors[row * columns];
        tWms_Vertex* const out = &((tVertexLoop*)arg)->out[row * columns];
        const f4 scale = F(WMS_f_RippleScale(row, src->rows));

        for (col = 0; col < columns; col += 4)
        {
            const int at = col < columns - 4 ? col : columns - 4;
            const v4 p = load(&pos[at]), w = load(&wave[at]), d = sub(p, eye);
            const f4 depth = vsubq_f32(d.val[2], vabsq_f32(vmulq_f32(vaddq_f32(w.val[1], w.val[0]), scale)));
            const uint8x16_t turned = vrev32q_u8(vreinterpretq_u8_u32(vld1q_u32(&colors[at])));
            const u4 color = vsriq_n_u32(vshlq_n_u32(vreinterpretq_u32_u8(turned), 24), vreinterpretq_u32_u8(turned), 8);
            /* four by four turned over, twice: x y z dx, then dy dz colour 0 */
            const float32x4x2_t a = vzipq_f32(p.val[0], p.val[2]), b = vzipq_f32(p.val[1], d.val[0]);
            const float32x4x2_t c = vzipq_f32(d.val[1], vreinterpretq_f32_u32(color)), e = vzipq_f32(depth, F(0.0f));
            const float32x4x2_t h0 = vzipq_f32(a.val[0], b.val[0]), h1 = vzipq_f32(a.val[1], b.val[1]);
            const float32x4x2_t t0 = vzipq_f32(c.val[0], e.val[0]), t1 = vzipq_f32(c.val[1], e.val[1]);
            float* const o = (float*)&out[at];

            vst1q_f32(o, h0.val[0]); vst1q_f32(o + 4, t0.val[0]);
            vst1q_f32(o + 8, h0.val[1]); vst1q_f32(o + 12, t0.val[1]);
            vst1q_f32(o + 16, h1.val[0]); vst1q_f32(o + 20, t1.val[0]);
            vst1q_f32(o + 24, h1.val[1]); vst1q_f32(o + 28, t1.val[1]);
        }
    }
}

void CAL_WaterVertices(const tWms_Source* src, tWms_Vertex* out)
{
    tVertexLoop loop = { src, out };

    EQP_Writes(out, sizeof(*out) * src->columns * src->rows);
    EQP_Run(vertex_rows, &loop, src->rows, 8);
}

void CAL_WaterVerticesAlone(const tWms_Source* src, tWms_Vertex* out)
{
    tVertexLoop loop = { src, out };

    vertex_rows(&loop, 0, src->rows);
}

/* ---- shadows ---------------------------------------------------------- */

#define BLOCK 64        /* the vector part of a block, then its table look-ups */

uint32_t COLOR_ShadowColorMultiply(uint32_t color, float mult);

/* The color only depends on seven bits of the darkness, besides four
   cases of their own: 128 lit, 129 almost, 130 dark, 131 nothing. */
static unsigned int shadow_colors[132], shadow_for;
static unsigned char shadow_codes[132];
static int shadow_ready;

void CAL_ShadowColors(unsigned int baseColor)
{
    int i;

    if (shadow_ready && shadow_for == baseColor)
        return;
    for (i = 0; i < 128; i++)
    {
        /* the bits of i, laid where the function looks for them */
        const unsigned int c = baseColor;
        unsigned int sum = 0;

        if (i & 0x40) sum = (c >> 1) & 0x7F7F7F7F;
        if (i & 0x20) sum += (c >> 2) & 0x3F3F3F3F;
        if (i & 0x10) sum += (c >> 3) & 0x1F1F1F1F;
        if (i & 0x08) sum += (c >> 4) & 0x0F0F0F0F;
        if (i & 0x04) sum += (c >> 5) & 0x07070707;
        if (i & 0x02) sum += (c >> 6) & 0x03030303;
        if (i & 0x01) sum += (c >> 7) & 0x01010101;
        shadow_colors[i] = sum | 0x1000000;
    }
    shadow_colors[128] = baseColor | 0x2000000;
    shadow_colors[129] = baseColor | 0x1000000;
    shadow_colors[130] = 0x1000000;
    shadow_colors[131] = 0;
    for (i = 0; i < 132; i++)
        shadow_codes[i] = ((shadow_colors[i] & 0x1000000) ? 1 : 0) | ((shadow_colors[i] & 0xFFFFFF) ? 2 : 0);
    shadow_for = baseColor;
    shadow_ready = 1;
}

/* Which sides of the shadow's square a value is not beyond: `low` when it
   is not negative, `high` when it is less than one. */
ALWAYS u4 inside(f4 value, int low, int high)
{
    const int32x4_t bits = vreinterpretq_s32_f32(value);

    return vorrq_u32(vandq_u32(vcgeq_s32(bits, vdupq_n_s32(0)), vdupq_n_u32(low)),
                     vandq_u32(vcltq_s32(bits, vdupq_n_s32(0x3F800000)), vdupq_n_u32(high)));
}

ALWAYS void shadow_four(const tCal_Shadow* loop, const Vec3* vertices, const Vec3* normals, tGeoUVElem* uvs,
                        uint16x4_t* index, uint16x4_t* code)
{
    const v4 at = load(vertices);
    float32x4x2_t uv;
    f4 color;
    u4 which, where;

    uv.val[0] = vaddq_f32(vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(at.val[2], loop->U.z), at.val[0], loop->U.x), at.val[1], loop->U.y), F(loop->dist.x));
    uv.val[1] = vaddq_f32(vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(at.val[2], loop->V.z), at.val[0], loop->V.x), at.val[1], loop->V.y), F(loop->dist.y));
    color = vsubq_f32(vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(at.val[2], loop->Z.z), at.val[0], loop->Z.x), at.val[1], loop->Z.y), F(loop->dist.z));
    if (normals)
    {
        const v4 n = load(normals);
        const f4 dp = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(n.val[2], loop->shadow.z), n.val[1], loop->shadow.y), n.val[0], loop->shadow.x);
        const f4 away = vsubq_f32(F(1.0f), dp);
        const f4 faded = vmulq_f32(vsubq_f32(F(1.0f), vmulq_f32(away, away)), color);

        color = vbslq_f32(vcltq_f32(color, F(1.0f)), faded, color);
        color = vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(color), vcleq_f32(dp, F(0.0f))));
    }
    vst2q_f32(&uvs->u, uv);

    which = vshrq_n_u32(vandq_u32(vreinterpretq_u32_f32(vaddq_f32(color, F(49152.0f))), vdupq_n_u32(0xFF)), 1);
    which = vbslq_u32(vcgtq_f32(color, F(0.98000002f)), vdupq_n_u32(129), which);
    which = vbslq_u32(vcgeq_f32(color, F(1.0f)), vdupq_n_u32(128), which);
    which = vbslq_u32(vcleq_f32(color, F(0.02f)), vdupq_n_u32(130), which);
    which = vbslq_u32(vceqq_u32(vreinterpretq_u32_f32(color), vdupq_n_u32(0)), vdupq_n_u32(131), which);
    where = vorrq_u32(inside(uv.val[0], 4, 8), inside(uv.val[1], 16, 32));
    *index = vmovn_u32(which);
    *code = vmovn_u32(where);
}

void CAL_Shadow(const tCal_Shadow* loop, int first, int end)
{
    const tCal_Shadow given = *loop;
    int i, k;

    for (i = first; i < end; i += BLOCK)
    {
        const int num = end - i < BLOCK ? end - i : BLOCK;
        unsigned char index[BLOCK], code[BLOCK];
        unsigned int* const colors = (unsigned int*)given.colors + i;
        unsigned char* const codes = given.codes + i;

        for (k = 0; k + 8 <= num; k += 8)
        {
            uint16x4_t i0, i1, c0, c1;

            shadow_four(&given, &given.vertices[i + k], given.normals ? &given.normals[i + k] : NULL, &given.uvs[i + k], &i0, &c0);
            shadow_four(&given, &given.vertices[i + k + 4], given.normals ? &given.normals[i + k + 4] : NULL, &given.uvs[i + k + 4], &i1, &c1);
            vst1_u8(&index[k], vmovn_u16(vcombine_u16(i0, i1)));
            vst1_u8(&code[k], vmovn_u16(vcombine_u16(c0, c1)));
        }
        for (; k < num; k += 4)
        {
            /* the last ones by way of a copy: the places after them belong to another core */
            const int left = num - k < 4 ? num - k : 4;
            Vec3 vertices[4], normals[4];
            tGeoUVElem uvs[4];
            uint16x4_t i0, c0;
            unsigned char i8[8], c8[8];

            memset(vertices, 0, sizeof(vertices)); memset(normals, 0, sizeof(normals));
            memcpy(vertices, &given.vertices[i + k], sizeof(Vec3) * left);
            if (given.normals)
                memcpy(normals, &given.normals[i + k], sizeof(Vec3) * left);
            shadow_four(&given, vertices, given.normals ? normals : NULL, uvs, &i0, &c0);
            memcpy(&given.uvs[i + k], uvs, sizeof(tGeoUVElem) * left);
            vst1_u8(i8, vmovn_u16(vcombine_u16(i0, i0)));
            vst1_u8(c8, vmovn_u16(vcombine_u16(c0, c0)));
            memcpy(&index[k], i8, left);
            memcpy(&code[k], c8, left);
        }
        for (k = 0; k < num; k++)
        {
            colors[k] = shadow_colors[index[k]];
            codes[k] = code[k] | shadow_codes[index[k]];
        }
    }
}

/* ---- characters ------------------------------------------------------- */

typedef struct { const Vec3 *vertices, *normals; Vec3* out; Vec3 eye; int mirrored; } tSpecularLoop;

static void specular_body(void* arg, int first, int end)
{
    const tSpecularLoop loop = *(tSpecularLoop*)arg;
    const u4 turn = vdupq_n_u32(loop.mirrored ? 0x80000000u : 0);
    const v4 eye = all(&loop.eye);
    int i;

#define TURN(x) vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(x), turn))
    for (i = first; i < end; i += 4)
    {
        const int left = end - i;
        Vec3 copy[3][4];
        const Vec3 *vertices = &loop.vertices[i], *normals = &loop.normals[i];
        Vec3* out = &loop.out[i];
        v4 p, n, d;
        f4 along, inverse;

        if (left < 4)
        {
            memset(copy, 0, sizeof(copy));
            memcpy(copy[0], vertices, sizeof(Vec3) * left); memcpy(copy[1], normals, sizeof(Vec3) * left);
            vertices = copy[0]; normals = copy[1]; out = copy[2];
        }
        p = load(vertices); n = load(normals);
        p.val[0] = TURN(p.val[0]); n.val[0] = TURN(n.val[0]);
        d = sub(p, eye);
        inverse = rsqrt(dot(d, d), 1);
        along = vmulq_f32(dot(d, n), F(-1.9f));
        d.val[0] = TURN(vmulq_f32(vmlaq_f32(d.val[0], along, n.val[0]), inverse));
        d.val[1] = vmulq_f32(vmlaq_f32(d.val[1], along, n.val[1]), inverse);
        d.val[2] = vmulq_f32(vmlaq_f32(d.val[2], along, n.val[2]), inverse);
        vst3q_f32(&out->x, d);
        if (left < 4)
            memcpy(&loop.out[i], copy[2], sizeof(Vec3) * left);
    }
#undef TURN
}

void CAL_Specular(const Vec3* vertices, const Vec3* normals, Vec3* out, const Vec3* eye, int mirrored, int num)
{
    tSpecularLoop loop = { vertices, normals, out, *eye, mirrored };

    EQP_Writes(out, sizeof(*out) * num);
    EQP_Run(specular_body, &loop, num, 400);
}

/* The normals of a deformed mesh: every triangle's cross product added to
   its three corners, in the engine's order. The products are shared out;
   the sums are not, as each corner belongs to several triangles. */
#define TRIANGLES 8192
#define VERTICES  10000
static f4 crosses[TRIANGLES], sums[VERTICES];

typedef struct { struct sGEOGRO* geo; const Vec3* vertices; int mirrored; f4* out; } tNormalLoop;

ALWAYS f4 corner(const Vec3* v) { return vcombine_f32(vld1_f32(&v->x), vld1_lane_f32(&v->z, vdup_n_f32(0.0f), 0)); }

static void cross_body(void* arg, int first, int end)
{
    const tNormalLoop loop = *(tNormalLoop*)arg;
    const uint32_t turnValues[4] = { 0, loop.mirrored ? 0x80000000u : 0, loop.mirrored ? 0x80000000u : 0, 0 };
    const u4 turn = vld1q_u32(turnValues);
    unsigned int i;
    int base = 0;

    for (i = 0; i < loop.geo->triangleChunkCount && base < end; i++)
    {
        const int num = (int)loop.geo->triangleChunks[i].triangleNum;
        const int stop = end - base < num ? end - base : num;
        const tGeoTriangleChunkElem* const elems = loop.geo->triangleChunks[i].triangleChunkElems;
        int j = first > base ? first - base : 0;

        for (; j < stop; j++)
        {
            const f4 p = corner(&loop.vertices[elems[j].v1]);
            const f4 a = vsubq_f32(p, corner(&loop.vertices[elems[j].v2])), b = vsubq_f32(p, corner(&loop.vertices[elems[j].v3]));
            /* y z x of each: a x b = (a * b.yzx - a.yzx * b).yzx */
            const f4 ay = vcombine_f32(vext_f32(vget_low_f32(a), vget_high_f32(a), 1), vget_low_f32(a));
            const f4 by = vcombine_f32(vext_f32(vget_low_f32(b), vget_high_f32(b), 1), vget_low_f32(b));
            const f4 r = vsubq_f32(vmulq_f32(a, by), vmulq_f32(ay, b));
            const f4 c = vcombine_f32(vext_f32(vget_low_f32(r), vget_high_f32(r), 1), vget_low_f32(r));

            loop.out[base + j] = vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(c), turn));
        }
        base += num;
    }
}

/* Four sums, to a length of one. */
ALWAYS void four_normals(const f4* from, Vec3* to)
{
    const float32x4x4_t four = vld4q_f32((const float*)from);
    const v4 n = { { four.val[0], four.val[1], four.val[2] } };
    const f4 length = dot(n, n);
    /* one with no length stays as it was: nought */
    const f4 unit = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(rsqrt(length, 2)), vcgtq_f32(length, F(0.0f))));
    const v4 r = { { vmulq_f32(n.val[0], unit), vmulq_f32(n.val[1], unit), vmulq_f32(n.val[2], unit) } };

    vst3q_f32(&to->x, r);
}

/* The same sums by vertex instead of by triangle, so that they are shared out too: each vertex has the list of its
   triangles, in the engine's order, which gives the same bits. Kept with the mesh; made again if the mesh is not the
   same size any more. */
typedef struct sCal_Around
{
    const void* elems;                  /* the first list of triangles it was made from */
    int triangleNum, vertexNum;
    unsigned short from[];              /* vertexNum + 1 places in the list that follows */
} tAround;

static const tAround* triangles_around(struct sGEOGRO* geo, int num)
{
    const int vertexNum = (int)geo->vertexNum;
    tAround* around = geo->around;
    unsigned short *from, *list;
    unsigned int i;
    int j, k, triangle = 0;

    if (!geo->skinning || geo->mrm || !num)
        return NULL;
    if (around && around->elems == geo->triangleChunks[0].triangleChunkElems && around->triangleNum == num && around->vertexNum == vertexNum)
        return around;
    if (around)
        MEM_Free(around);
    geo->around = around = MEM_p_Alloc(sizeof(tAround) + sizeof(*from) * (vertexNum + 1 + 3 * num));
    if (!around)
        return NULL;
    around->elems = geo->triangleChunks[0].triangleChunkElems; around->triangleNum = num; around->vertexNum = vertexNum;
    from = around->from; list = from + vertexNum + 1;
    memset(from, 0, sizeof(*from) * (vertexNum + 1));
    for (i = 0; i < geo->triangleChunkCount; i++)
        for (j = 0; j < (int)geo->triangleChunks[i].triangleNum; j++)
        {
            const tGeoTriangleChunkElem* const t = &geo->triangleChunks[i].triangleChunkElems[j];

            from[t->v1]++; from[t->v2]++; from[t->v3]++;
        }
    /* where each list ends, then back to where it starts as it is filled from its last triangle */
    for (k = 1; k <= vertexNum; k++)
        from[k] += from[k - 1];
    for (triangle = num, i = geo->triangleChunkCount; i--;)
        for (j = (int)geo->triangleChunks[i].triangleNum; j--;)
        {
            const tGeoTriangleChunkElem* const t = &geo->triangleChunks[i].triangleChunkElems[j];

            triangle--;
            list[--from[t->v3]] = triangle; list[--from[t->v2]] = triangle; list[--from[t->v1]] = triangle;
        }
    return around;
}

typedef struct { const tAround* around; Vec3* out; const f4* crosses; } tSumLoop;

static void sum_body(void* arg, int first, int end)
{
    const tSumLoop loop = *(const tSumLoop*)arg;
    const unsigned short* const from = loop.around->from;
    const unsigned short* const list = from + loop.around->vertexNum + 1;
    const int last = loop.around->vertexNum - 4;

    for (; first < end; first++)
    {
        const int at = first * 4 < last ? first * 4 : last;
        f4 four[4];
        int i, k;

        for (i = 0; i < 4; i++)
        {
            f4 sum = vdupq_n_f32(0.0f);

            for (k = from[at + i]; k < from[at + i + 1]; k++)
                sum = vaddq_f32(sum, loop.crosses[list[k]]);
            four[i] = sum;
        }
        four_normals(four, &loop.out[at]);
    }
}

extern int VIT_gi_Ab;       /* essai.c */

/* The same for a mesh prepared ahead (geo.c), by one helper alone, with products of its own; only where the
   lists have been made already (0: not yet, or not this mesh). */
int CAL_NormalsCanBeAhead(struct sGEOGRO* geo)
{
    unsigned int i;
    int num = 0;

    for (i = 0; i < geo->triangleChunkCount; i++)
        num += (int)geo->triangleChunks[i].triangleNum;
    return num <= TRIANGLES && geo->around && geo->around->elems == geo->triangleChunks[0].triangleChunkElems && geo->around->triangleNum == num && geo->around->vertexNum == (int)geo->vertexNum;
}

void CAL_NormalsAhead(struct sGEOGRO* geo, const Vec3* vertices, int mirrored, Vec3* out)
{
    static f4 each[2][TRIANGLES]; static volatile int busy;      /* the two helpers may each have one */
    const int second = __atomic_exchange_n(&busy, 1, __ATOMIC_SEQ_CST);
    f4* const products = each[second];
    const tAround* const around = geo->around;
    tNormalLoop loop = { geo, vertices, mirrored, products };
    tSumLoop sumLoop = { around, out, products };

    cross_body(&loop, 0, around->triangleNum);
    sum_body(&sumLoop, 0, (around->vertexNum + 3) / 4);
    if (!second)
        __atomic_store_n(&busy, 0, __ATOMIC_SEQ_CST);
}

int CAL_Normals(struct sGEOGRO* geo, Vec3* vertices, int mirrored)
{
    tNormalLoop loop = { geo, vertices, mirrored, crosses };
    const int vertexNum = (int)geo->vertexNum;
    const f4* cross = crosses;
    const tAround* around;
    Vec3* out = geo->normals;
    unsigned int i;
    int num = 0, k;

    for (i = 0; i < geo->triangleChunkCount; i++)
        num += (int)geo->triangleChunks[i].triangleNum;
    if (num > TRIANGLES || vertexNum > VERTICES || vertexNum < 4)
        return 0;
    EQP_Writes(crosses, sizeof(*crosses) * num);
    EQP_Run(cross_body, &loop, num, 300);

    if (VIT_gi_Ab && (around = triangles_around(geo, num)) != NULL)
    {
        tSumLoop sumLoop = { around, geo->normals, crosses };

        EQP_Writes(geo->normals, sizeof(Vec3) * vertexNum);
        EQP_Run(sum_body, &sumLoop, (vertexNum + 3) / 4, 60);
#ifdef NORMALES_VERIFIE
        static Vec3 before[VERTICES];
        out = before;
#else
        return 1;
#endif
    }
    memset(sums, 0, sizeof(*sums) * vertexNum);
    for (i = 0; i < geo->triangleChunkCount; i++)
    {
        const tGeoTriangleChunkElem* tri = geo->triangleChunks[i].triangleChunkElems;
        const tGeoTriangleChunkElem* const end = tri + geo->triangleChunks[i].triangleNum;

        for (; tri < end; tri++, cross++)
        {
            const f4 c = *cross;

            sums[tri->v1] = vaddq_f32(sums[tri->v1], c);
            sums[tri->v2] = vaddq_f32(sums[tri->v2], c);
            sums[tri->v3] = vaddq_f32(sums[tri->v3], c);
        }
    }
    for (k = 0; k < vertexNum; k += 4)
    {
        const int at = k < vertexNum - 4 ? k : vertexNum - 4;

        four_normals(&sums[at], &out[at]);
    }
#ifdef NORMALES_VERIFIE
    if (out != geo->normals)
    {
        static unsigned int objects, all, wrong;

        if (memcmp(out, geo->normals, sizeof(Vec3) * vertexNum) && wrong++ < 30)
            DBG_OutputDebugString("NORMALES difference: objet %p, %d sommets, %d triangles\n", (void*)geo, vertexNum, num);
        all += vertexNum;
        if (++objects % 5000 == 1)
            DBG_OutputDebugString("NORMALES %u objets compares (%u sommets), %u differences\n", objects, all, wrong);
    }
#endif
    return 1;
}

/* ---- lights ----------------------------------------------------------- */

/* A light's color times a strength only takes 32 values, by the five top
   bits of its curve, besides the whole color (32) and none (33). */
void CAL_LightColors(tCal_Light* light, unsigned int color, const int* curve)
{
    int i;

    light->color = color;
    light->curve = curve;
    for (i = 0; i < 32; i++)
    {
        unsigned int sum = 0;

        if (i & 16) sum = (color >> 1) & 0x7F7F7F7F;
        if (i & 8)  sum += (color >> 2) & 0x3F3F3F3F;
        if (i & 4)  sum += (color >> 3) & 0x1F1F1F1F;
        if (i & 2)  sum += (color >> 4) & 0x0F0F0F0F;
        if (i & 1)  sum += (color >> 5) & 0x07070707;
        light->added[i] = sum;
    }
    light->added[32] = color;
    light->added[33] = 0;
}

/* LIGHT_AddColor: halves added, and a channel that overflows filled. */
ALWAYS u4 add_halves(u4 a, u4 b)
{
    const u4 half = vaddq_u32(vandq_u32(vshrq_n_u32(b, 1), vdupq_n_u32(0x7F7F7F7F)), vandq_u32(vshrq_n_u32(a, 1), vdupq_n_u32(0x7F7F7F7F)));
    const u4 over = vandq_u32(half, vdupq_n_u32(0x80808080));
    const u4 two = vorrq_u32(vshrq_n_u32(over, 1), over);
    const u4 four = vorrq_u32(vshrq_n_u32(two, 2), two);

    return vorrq_u32(vorrq_u32(four, vaddq_u32(half, half)), vshrq_n_u32(four, 4));
}

/* The strength's place in the curve; 256 for the whole color, 257 for none. */
ALWAYS u4 curve_place(f4 factor)
{
    u4 place = vandq_u32(vreinterpretq_u32_f32(vaddq_f32(factor, F(49152.0f))), vdupq_n_u32(0xFF));

    place = vbslq_u32(vcgeq_f32(factor, F(0.98000002f)), vdupq_n_u32(256), place);
    return vbslq_u32(vcleq_f32(factor, F(0.02f)), vdupq_n_u32(257), place);
}

ALWAYS void add_light(const tCal_Light* light, unsigned int* colors, const unsigned short* place, int num)
{
    unsigned int added[BLOCK + 4];
    int k;

    for (k = 0; k < num; k++)
    {
        const unsigned int p = place[k];

        added[k] = light->added[p < 256 ? (light->curve[p] & 0xFF) >> 3 : p - 224];
    }
    for (k = 0; k + 4 <= num; k += 4)
        vst1q_u32(&colors[k], add_halves(vld1q_u32(&colors[k]), vld1q_u32(&added[k])));
    for (; k < num; k++)
        LIGHT_AddColor(&colors[k], added[k]);
}

ALWAYS void add_one(const tCal_Light* light, unsigned int* color, unsigned int p)
{
    LIGHT_AddColor(color, light->added[p < 256 ? (light->curve[p] & 0xFF) >> 3 : p - 224]);
}

/* Four of them, those whose place is 258 left as they are. */
ALWAYS void add_four(const tCal_Light* light, unsigned int* colors, uint16x4_t places)
{
    const uint16x4_t out = vceq_u16(places, vdup_n_u16(258));
    const uint64_t none = vget_lane_u64(vreinterpret_u64_u16(out), 0);
    unsigned short place[4];
    unsigned int added[4];
    u4 was;
    int k;

    if (none == ~0ull)
        return;
    vst1_u16(place, places);
    for (k = 0; k < 4; k++)
    {
        const unsigned int p = place[k];

        added[k] = light->added[p < 256 ? (light->curve[p] & 0xFF) >> 3 : p == 256 ? 32 : 33];
    }
    was = vld1q_u32(colors);
    vst1q_u32(colors, vbslq_u32(vreinterpretq_u32_s32(vmovl_s16(vreinterpret_s16_u16(out))), was, add_halves(was, vld1q_u32(added))));
}

void CAL_LightDirection(const tCal_Light* light, unsigned int* colors, const Vec3* normals, const Vec3* direction,
                        float scale, int always, int num)
{
    int i, k;

    for (i = 0; i < num; i += BLOCK)
    {
        const int here = num - i < BLOCK ? num - i : BLOCK;
        unsigned short place[BLOCK + 4];

        for (k = 0; k < here; k += 4)
        {
            const int left = here - k;
            Vec3 copy[4];
            const Vec3* from = &normals[i + k];
            v4 n;
            f4 factor;
            u4 faces, where;

            if (left < 4)
            {
                memset(copy, 0, sizeof(copy));
                memcpy(copy, from, sizeof(Vec3) * left);
                from = copy;
            }
            n = load(from);
            factor = vnegq_f32(vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(n.val[0], direction->x), n.val[1], direction->y), n.val[2], direction->z));
            faces = vcgtq_f32(factor, F(0.0f));
            where = curve_place(vmulq_n_f32(factor, scale));
            if (!always)        /* 258: this one is not touched at all */
                where = vbslq_u32(faces, where, vdupq_n_u32(258));
            vst1_u16(&place[k], vmovn_u32(where));
        }
        if (always)
            add_light(light, &colors[i], place, here);
        else
        {
            for (k = 0; k + 4 <= here; k += 4)
                add_four(light, &colors[i + k], vld1_u16(&place[k]));
            for (; k < here; k++)
                if (place[k] != 258)
                    add_one(light, &colors[i + k], place[k]);
        }
    }
}

void CAL_LightPoint(const tCal_Light* light, unsigned int* colors, const Vec3* normals, const Vec3* points,
                    const Vec3* at, float squaredNear, float squaredFar, float inverseSpan, int num)
{
    const v4 source = all(at);
    int i, k;

    for (i = 0; i < num; i += 4)
    {
        const int left = num - i < 4 ? num - i : 4;
        Vec3 copy[2][4];
        const Vec3 *n4 = &normals[i], *p4 = &points[i];
        v4 n, d;
        f4 squared, factor, weakened;
        u4 reached;
        uint32x2_t any;
        unsigned short place[4];

        if (left < 4)
        {
            memset(copy, 0, sizeof(copy));
            memcpy(copy[0], n4, sizeof(Vec3) * left); memcpy(copy[1], p4, sizeof(Vec3) * left);
            n4 = copy[0]; p4 = copy[1];
        }
        n = load(n4);
        d = sub(load(p4), source);
        squared = dot(d, d);
        factor = vnegq_f32(dot(n, d));
        reached = vandq_u32(vcleq_f32(squared, F(squaredFar)), vcgtq_f32(factor, F(0.0f)));
        any = vorr_u32(vget_low_u32(reached), vget_high_u32(reached));
        if (!vget_lane_u32(vpmax_u32(any, any), 0))
            continue;
        weakened = vmulq_f32(vmulq_f32(vsubq_f32(F(squaredFar), squared), F(inverseSpan)), factor);
        factor = vbslq_f32(vcgtq_f32(squared, F(squaredNear)), weakened, factor);
        factor = vmulq_f32(rsqrt(squared, 1), factor);
        if (left == 4)
        {
            add_four(light, &colors[i], vmovn_u32(vbslq_u32(reached, curve_place(factor), vdupq_n_u32(258))));
            continue;
        }
        vst1_u16(place, vmovn_u32(vbslq_u32(reached, curve_place(factor), vdupq_n_u32(258))));
        for (k = 0; k < left; k++)
            if (place[k] != 258)
                add_one(light, &colors[i + k], place[k]);
    }
}

void CAL_AddColor(unsigned int color, const unsigned int* src, int num, unsigned int* dest)
{
    const uint8x16_t more = vreinterpretq_u8_u32(vdupq_n_u32(color));
    int i = 0;

    for (; i + 4 <= num; i += 4)
        vst1q_u32(&dest[i], vreinterpretq_u32_u8(vqaddq_u8(vreinterpretq_u8_u32(vld1q_u32(&src[i])), more)));
    for (; i < num; i++)
        dest[i] = vget_lane_u32(vreinterpret_u32_u8(vqadd_u8(vreinterpret_u8_u32(vdup_n_u32(src[i])), vget_low_u8(more))), 0);
}

void CAL_SubColor(unsigned int* dest, const unsigned int* src, int num, unsigned int color)
{
    int i = 0;
#ifdef CALCULS_VERIFIE
    static unsigned int done, wrong, said; int k; unsigned int* const want = malloc(sizeof(int) * (num + 1));

    for (k = 0; k < num; k++) { want[k] = src[k]; LIGHT_SubColor(&want[k], color); }
#endif

    for (; i + 4 <= num; i += 4)
        vst1q_u32(&dest[i], vmvnq_u32(add_halves(vmvnq_u32(vld1q_u32(&src[i])), vdupq_n_u32(color))));
    for (; i < num; i++)
    {
        dest[i] = src[i];
        LIGHT_SubColor(&dest[i], color);
    }
#ifdef CALCULS_VERIFIE
    for (k = 0; k < num; k++) wrong += want[k] != dest[k];
    free(want);
    if ((done += num) - said >= 2000000) { said = done; DBG_OutputDebugString("CALCULS couleurs otees : %u, %u differentes\n", done, wrong); }
#endif
}

/* ---- what is handed to the graphics chip ------------------------------- */

/* Red and blue change places. */
ALWAYS unsigned int turned(unsigned int c) { const unsigned int r = __builtin_bswap32(c); return r >> 8 | r << 24; }

enum { UV_NONE, UV_VERTEX, UV_CORNER, COLOR_ONE = 0, COLOR_EACH, COLOR_SECOND };

/* `out` is the chip's own memory, written in order and never read. */
ALWAYS void triangles(tGdi_TexturedVertex* restrict out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src, int uvs, int kind)
{
    const Vec3* restrict const vertices = src->vertices;
    const tGeoUVElem* restrict const uv = src->uvs;
    const unsigned int* restrict const colors = (const unsigned int*)src->colors;
    const unsigned int* restrict const second = (const unsigned int*)src->second;
    const unsigned int mask = src->mask, alpha = src->alpha, one = src->solidColor;
    const tGeoTriangleChunkElem* restrict tri = chunks->triangleChunkElems;
    const tGeoTriangleChunkElem* const end = tri + chunks->triangleNum;

#define CORNER(v, t, s) \
    { \
        const uint32_t* const p = (const uint32_t*)&vertices[v]; \
        const uint32_t a = p[0], b = p[1], c = p[2]; \
        const uint32_t color = kind == COLOR_ONE ? one : kind == COLOR_EACH ? turned(mask ^ (alpha | colors[v])) \
            : turned(second[s] | ((mask ^ (alpha | colors[v])) & 0xFFFFFF)); \
        const uint32_t* const q = (const uint32_t*)&uv[uvs == UV_VERTEX ? v : t]; \
        uint32_t* const o = (uint32_t*)out; \
        o[0] = a; o[1] = b; o[2] = c; o[3] = color; \
        o[4] = uvs == UV_NONE ? 0 : q[0]; o[5] = uvs == UV_NONE ? 0 : q[1]; \
        out++; \
    }
    for (; tri < end; tri++)
    {
        const int v1 = tri->v1, v2 = tri->v2, v3 = tri->v3;

        __builtin_prefetch((const char*)tri + 96);
        CORNER(v1, tri->uv1, v1)
        /* preserved: this one of nine second colors is looked up four times too far */
        CORNER(v2, tri->uv2, uvs == UV_VERTEX ? v2 * 4 : v2)
        CORNER(v3, tri->uv3, v3)
    }
#undef CORNER
}

static void CAL_l_Triangles(tGdi_TexturedVertex* out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src);

typedef struct { tGdi_TexturedVertex* out; const struct sGeoTriangleChunks* chunks; const tGvx_Source* src; } tTriangleLoop;
static void triangle_body(void* arg, int first, int end)
{
    const tTriangleLoop* const loop = arg;
    struct sGeoTriangleChunks some = *loop->chunks;

    some.triangleChunkElems += first; some.triangleNum = end - first;
    CAL_l_Triangles(loop->out + 3 * first, &some, loop->src);
    __asm__ volatile("dsb" : : : "memory");         /* the graphics chip reads it */
}

void CAL_Triangles(tGdi_TexturedVertex* out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src)
{
    tTriangleLoop loop = { out, chunks, src };

    if (VIT_gi_Ab)
    {
        EQP_Writes(out, sizeof(*out) * 3 * chunks->triangleNum);
        EQP_Run(triangle_body, &loop, chunks->triangleNum, 300);
    }
    else
        CAL_l_Triangles(out, chunks, src);
}

static void CAL_l_Triangles(tGdi_TexturedVertex* out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src)
{
    const int uvs = !src->uvs ? UV_NONE : src->useVertexUv ? UV_VERTEX : UV_CORNER;
    const int kind = !src->colors ? COLOR_ONE : src->second ? COLOR_SECOND : COLOR_EACH;

    switch (uvs * 3 + kind)
    {
    case 0: triangles(out, chunks, src, UV_NONE, COLOR_ONE); break;
    case 1: triangles(out, chunks, src, UV_NONE, COLOR_EACH); break;
    case 2: triangles(out, chunks, src, UV_NONE, COLOR_SECOND); break;
    case 3: triangles(out, chunks, src, UV_VERTEX, COLOR_ONE); break;
    case 4: triangles(out, chunks, src, UV_VERTEX, COLOR_EACH); break;
    case 5: triangles(out, chunks, src, UV_VERTEX, COLOR_SECOND); break;
    case 6: triangles(out, chunks, src, UV_CORNER, COLOR_ONE); break;
    case 7: triangles(out, chunks, src, UV_CORNER, COLOR_EACH); break;
    case 8: triangles(out, chunks, src, UV_CORNER, COLOR_SECOND); break;
    }
}

void CAL_DeviceColors(unsigned int* out, const int* colors, unsigned int mask, unsigned int alpha, int num)
{
    const u4 m = vdupq_n_u32(mask), a = vdupq_n_u32(alpha);
    int i = 0;

    for (; i + 4 <= num; i += 4)
    {
        const u4 c = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(veorq_u32(vorrq_u32(vld1q_u32((const uint32_t*)&colors[i]), a), m))));

        vst1q_u32(&out[i], vsriq_n_u32(vshlq_n_u32(c, 24), c, 8));
    }
    for (; i < num; i++)
        out[i] = turned(mask ^ (alpha | (unsigned int)colors[i]));
}

void CAL_FillColor(unsigned int* out, unsigned int color, int num)
{
    const unsigned int one = turned(color);
    const u4 all = vdupq_n_u32(one);
    int i = 0;

    for (; i + 4 <= num; i += 4)
        vst1q_u32(&out[i], all);
    for (; i < num; i++)
        out[i] = one;
}
