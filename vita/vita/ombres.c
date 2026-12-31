/* See ombres.h. */
#include "ombres.h"
#include "../equipe.h"
#include <arm_neon.h>
#include <string.h>

#define VERTICES  10000     /* as many as the big buffer has colours */
#define TRIANGLES 24000
#define HITS      4096

/* for each vertex, a byte for each shadow: the six bits of a triangle's code (calculs.c) */
static unsigned char codes[VERTICES + 8][OMB_SHADOWS] __attribute__((aligned(16)));
static unsigned char masks[TRIANGLES + 8] __attribute__((aligned(16)));     /* for each triangle, a bit for each shadow */
tOmb_Hit OMB_g_Hits[HITS];
int OMB_gi_HitNum;

typedef struct { const tGEOGRO* geo; const Vec3* vertices; const tCal_Shadow* shadows; int num; } tLook;

/* The sums of shadow_four (calculs.c), step by step, for U, V and Z. How a shadow fades with the slope is left out: it
   only makes a colour smaller, so a bit may be there too many, never too few. */
static inline __attribute__((always_inline)) float32x4_t along(const float32x4x3_t* at, const Vec3* axis)
{
    return vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(at->val[2], axis->z), at->val[0], axis->x), at->val[1], axis->y);
}

static inline __attribute__((always_inline)) uint16x4_t bits_of(const float32x4x3_t* at, const tCal_Shadow* s)
{
    const int32x4_t u = vreinterpretq_s32_f32(vaddq_f32(along(at, &s->U), vdupq_n_f32(s->dist.x)));
    const int32x4_t v = vreinterpretq_s32_f32(vaddq_f32(along(at, &s->V), vdupq_n_f32(s->dist.y)));
    const float32x4_t color = vsubq_f32(along(at, &s->Z), vdupq_n_f32(s->dist.z));
    const int32x4_t zero = vdupq_n_s32(0), one = vdupq_n_s32(0x3F800000);
    uint32x4_t bits;

    bits = vbicq_u32(vdupq_n_u32(1), vcgeq_f32(color, vdupq_n_f32(1.0f)));
    bits = vorrq_u32(bits, vbicq_u32(vdupq_n_u32(2), vcleq_f32(color, vdupq_n_f32(0.02f))));
    bits = vorrq_u32(bits, vandq_u32(vcgeq_s32(u, zero), vdupq_n_u32(4)));
    bits = vorrq_u32(bits, vandq_u32(vcltq_s32(u, one), vdupq_n_u32(8)));
    bits = vorrq_u32(bits, vandq_u32(vcgeq_s32(v, zero), vdupq_n_u32(16)));
    bits = vorrq_u32(bits, vandq_u32(vcltq_s32(v, one), vdupq_n_u32(32)));
    return vmovn_u32(bits);
}

/* Vertices, eight by eight. */
static void vertices_body(void* arg, int first, int end)
{
    const tLook look = *(const tLook*)arg;
    const int vertexNum = (int)look.geo->vertexNum;
    int group, k;

    for (group = first; group < end; group++)
    {
        const Vec3* from = &look.vertices[group * 8];
        unsigned char* const to = codes[group * 8];
        Vec3 last[8];
        float32x4x3_t low, high;
        uint8x8_t row[8];
        uint8x8x2_t a, b, c, d;
        uint16x4x2_t e, f, g, h;
        uint32x2x2_t r;

        if (group * 8 + 8 > vertexNum)
        {
            memset(last, 0, sizeof(last));
            memcpy(last, from, sizeof(Vec3) * (vertexNum - group * 8));
            from = last;
        }
        else
            __builtin_prefetch(from + 24);
        low = vld3q_f32(&from[0].x);
        high = vld3q_f32(&from[4].x);
        for (k = 0; k < look.num; k++)
            row[k] = vmovn_u16(vcombine_u16(bits_of(&low, &look.shadows[k]), bits_of(&high, &look.shadows[k])));
        for (; k < 8; k++)
            row[k] = vdup_n_u8(0);
        /* a row is a shadow: turned, so that a row is a vertex */
        a = vtrn_u8(row[0], row[1]); b = vtrn_u8(row[2], row[3]); c = vtrn_u8(row[4], row[5]); d = vtrn_u8(row[6], row[7]);
        e = vtrn_u16(vreinterpret_u16_u8(a.val[0]), vreinterpret_u16_u8(b.val[0]));
        f = vtrn_u16(vreinterpret_u16_u8(a.val[1]), vreinterpret_u16_u8(b.val[1]));
        g = vtrn_u16(vreinterpret_u16_u8(c.val[0]), vreinterpret_u16_u8(d.val[0]));
        h = vtrn_u16(vreinterpret_u16_u8(c.val[1]), vreinterpret_u16_u8(d.val[1]));
#define TURN(x, y, i, j) \
        r = vtrn_u32(vreinterpret_u32_u16(x), vreinterpret_u32_u16(y)); \
        vst1_u8(to + 8 * (i), vreinterpret_u8_u32(r.val[0])); \
        vst1_u8(to + 8 * (j), vreinterpret_u8_u32(r.val[1]))
        TURN(e.val[0], g.val[0], 0, 4);
        TURN(f.val[0], h.val[0], 1, 5);
        TURN(e.val[1], g.val[1], 2, 6);
        TURN(f.val[1], h.val[1], 3, 7);
#undef TURN
    }
}

/* The shadows that may fall on a triangle: those where its three corners have the six bits between them. */
static inline __attribute__((always_inline)) uint8x8_t kept_by(const tGeoTriangleChunkElem* elem)
{
    const uint8x8_t any = vorr_u8(vorr_u8(vld1_u8(codes[elem->v1]), vld1_u8(codes[elem->v2])), vld1_u8(codes[elem->v3]));

    return vceq_u8(any, vdup_n_u8(CAL_SHADOW_ALL));
}

static void triangles_body(void* arg, int first, int end)
{
    static const unsigned char weight[8] = { 1, 2, 4, 8, 16, 32, 64, 128 };
    const tGEOGRO* const geo = ((const tLook*)arg)->geo;
    const uint8x8_t weights = vld1_u8(weight);
    const uint8x8_t nothing = vdup_n_u8(0);
    unsigned int i;
    int before = 0;

    for (i = 0; i < geo->triangleChunkCount && first < end; i++)
    {
        const int num = (int)geo->triangleChunks[i].triangleNum;

        if (first < before + num)
        {
            const int stop = end < before + num ? end : before + num;
            const tGeoTriangleChunkElem* elem = &geo->triangleChunks[i].triangleChunkElems[first - before];

            for (; first + 8 <= stop; first += 8, elem += 8)
            {
                uint8x8_t p, q;

                __builtin_prefetch((const char*)elem + 256); __builtin_prefetch((const char*)elem + 288);
                __builtin_prefetch((const char*)elem + 320); __builtin_prefetch((const char*)elem + 352);
                __builtin_prefetch((const char*)elem + 384);
#define TWO(n) vpadd_u8(vand_u8(kept_by(elem + (n)), weights), vand_u8(kept_by(elem + (n) + 1), weights))
                p = vpadd_u8(TWO(0), TWO(2));
                q = vpadd_u8(TWO(4), TWO(6));
#undef TWO
                vst1_u8(&masks[first], vpadd_u8(p, q));
            }
            for (; first < stop; first++, elem++)
            {
                uint8x8_t p = vpadd_u8(vand_u8(kept_by(elem), weights), nothing);

                p = vpadd_u8(p, nothing);
                masks[first] = vget_lane_u8(vpadd_u8(p, nothing), 0);
            }
        }
        before += num;
    }
}

int OMB_Look(const tGEOGRO* geo, const Vec3* vertices, const tCal_Shadow* shadows, int num)
{
    tLook look = { geo, vertices, shadows, num };
    const int groups = ((int)geo->vertexNum + 7) / 8;
    int triangles = 0, before = 0, at;
    unsigned int i;

    OMB_gi_HitNum = 0;
    if (geo->vertexNum > VERTICES)
        return 0;
    for (i = 0; i < geo->triangleChunkCount; i++)
        triangles += (int)geo->triangleChunks[i].triangleNum;
    if (triangles > TRIANGLES)
        return 0;
    if (!triangles || !groups)
        return 1;
    EQP_Writes(codes, sizeof(codes[0]) * 8 * groups);
    EQP_Run(vertices_body, &look, groups, 64);
    EQP_Writes(masks, triangles);
    EQP_Run(triangles_body, &look, triangles, 768);

    for (i = 0; i < geo->triangleChunkCount; i++)
    {
        const tGeoTriangleChunkElem* const elems = geo->triangleChunks[i].triangleChunkElems;
        const int end = before + (int)geo->triangleChunks[i].triangleNum;

        for (at = before; at < end; at++)
        {
            /* most are of no use to any: eight at a time */
            while (!(at & 7) && at + 8 <= end && !((unsigned int*)&masks[at])[0] && !((unsigned int*)&masks[at])[1])
                at += 8;
            if (at >= end)
                break;
            if (masks[at])
            {
                if (OMB_gi_HitNum == HITS)
                    return 0;
                OMB_g_Hits[OMB_gi_HitNum].elem = &elems[at - before];
                OMB_g_Hits[OMB_gi_HitNum++].shadows = masks[at];
            }
        }
        before = end;
    }
    return 1;
}

static unsigned short done[VERTICES / 8 + 1], turn;

void OMB_Start(void)
{
    if (!++turn)
    {
        memset(done, 0, sizeof(done));
        turn = 1;
    }
}

void OMB_Vertex(const tCal_Shadow* shadow, int vertex, int vertexNum)
{
    const int group = vertex / 8;

    if (done[group] == turn)
        return;
    done[group] = turn;
    CAL_Shadow(shadow, group * 8, group * 8 + 8 < vertexNum ? group * 8 + 8 : vertexNum);
}
