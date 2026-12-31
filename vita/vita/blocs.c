/* See blocs.h. */
#pragma GCC optimize("O3")
#include <string.h>
#include <math.h>
#include "blocs.h"
#ifdef BLOCS_SEUL
#define EQP_Run(body, arg, count, atLeast) ((void)(atLeast), (body)((arg), 0, (count)))
#define EQP_Writes(data, bytes) ((void)0)
#else
#include "../equipe.h"
#endif

typedef unsigned char u8;

#ifndef BLC_TURNS
#define BLC_TURNS 2          /* rounds of least squares */
#endif
#define BLC_ROWS 512         /* of blocks: a texture 2048 high */
static int blc_error[BLC_ROWS];

/* For a block of one colour: the two ends whose first mix (two parts to
   one) comes closest to each value, on 5 bits and on 6. */
static u8 blc_one[2][256][2];
static int blc_ready;

static int BLC_l_Widen(int v, int bits)
{
    return bits == 5 ? (v << 3) | (v >> 2) : (v << 2) | (v >> 4);
}

static void BLC_l_Prepare(void)
{
    int six, v, a, b;

    for (six = 0; six < 2; six++)
        for (v = 0; v < 256; v++)
        {
            const int bits = 5 + six, top = (1 << bits) - 1, near = v >> (8 - bits);
            int best = 1 << 20;

            for (a = near > 4 ? near - 4 : 0; a <= top && a <= near + 4; a++)
                for (b = near > 4 ? near - 4 : 0; b <= top && b <= near + 4; b++)
                {
                    const int wa = BLC_l_Widen(a, bits), wb = BLC_l_Widen(b, bits);
                    int d = (2 * wa + wb) / 3 - v;

                    /* of two equal ones, the pair whose ends are closer:
                       not every chip mixes in quite the same way */
                    d = (d < 0 ? -d : d) * 256 + (a < b ? b - a : a - b);
                    if (d < best)
                    {
                        best = d;
                        blc_one[six][v][0] = (u8)a;
                        blc_one[six][v][1] = (u8)b;
                    }
                }
        }
    blc_ready = 1;
}

static inline int BLC_l_Round(float v, int top)
{
    const int i = (int)(v * (float)top * (1.0f / 255.0f) + 0.5f);

    return v <= 0.0f ? 0 : i > top ? top : i;
}

static inline unsigned BLC_l_Pack(const float* c)
{
    return (unsigned)(BLC_l_Round(c[2], 31) << 11 | BLC_l_Round(c[1], 63) << 5 | BLC_l_Round(c[0], 31));
}

/* The four colours of a pair of ends, and for each pixel the nearest:
   they are in line, so its place along the line is enough. Returns the
   sum of the squared distances. */
static int BLC_l_Match(const int px[16][3], unsigned c0, unsigned c1, unsigned* indices)
{
    static const u8 order[4] = { 0, 2, 3, 1 };   /* along the line from c0 to c1 */
    int pal[4][3], dir[3], k, i, error = 0;
    int first, step, half;
    unsigned bits = 0;

    for (k = 0; k < 2; k++)
    {
        const unsigned c = k ? c1 : c0;

        pal[k][0] = BLC_l_Widen(c & 31, 5);
        pal[k][1] = BLC_l_Widen(c >> 5 & 63, 6);
        pal[k][2] = BLC_l_Widen(c >> 11, 5);
    }
    for (k = 0; k < 3; k++)
    {
        pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3;
        pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3;
        dir[k] = pal[1][k] - pal[0][k];
    }
    first = pal[0][0] * dir[0] + pal[0][1] * dir[1] + pal[0][2] * dir[2];
    step = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
    half = step;                                /* six times: the borders are at 1/6, 3/6 and 5/6 */
    for (i = 0; i < 16; i++)
    {
        const int at = 6 * (px[i][0] * dir[0] + px[i][1] * dir[1] + px[i][2] * dir[2] - first);
        const int place = (at > half) + (at > 3 * half) + (at > 5 * half);
        const int which = order[place];
        const int b = px[i][0] - pal[which][0], g = px[i][1] - pal[which][1], r = px[i][2] - pal[which][2];

        error += b * b + g * g + r * r;
        bits |= (unsigned)which << (2 * i);
    }
    *indices = bits;
    return error;
}

/* The ends that suit a given share-out best (least squares). */
static int BLC_l_Refine(const int px[16][3], unsigned indices, unsigned* c0, unsigned* c1)
{
    static const int part[4] = { 3, 0, 2, 1 };  /* thirds of c0 */
    int aa = 0, ab = 0, bb = 0, sa[3] = { 0, 0, 0 }, sb[3] = { 0, 0, 0 };
    float a[3], b[3], inv;
    int i, k, det;

    for (i = 0; i < 16; i++, indices >>= 2)
    {
        const int u = part[indices & 3], v = 3 - u;

        aa += u * u; ab += u * v; bb += v * v;
        for (k = 0; k < 3; k++)
        {
            sa[k] += u * px[i][k];
            sb[k] += v * px[i][k];
        }
    }
    det = aa * bb - ab * ab;
    if (!det)
        return 0;
    inv = 3.0f / (float)det;
    for (k = 0; k < 3; k++)
    {
        a[k] = (float)(sa[k] * bb - sb[k] * ab) * inv;
        b[k] = (float)(sb[k] * aa - sa[k] * ab) * inv;
    }
    *c0 = BLC_l_Pack(a);
    *c1 = BLC_l_Pack(b);
    return 1;
}

/* Returns the sum of the squared errors. */
static int BLC_l_Colour(const u8 block[16][4], u8* out)
{
    int px[16][3], sum[3] = { 0, 0, 0 }, low[3] = { 255, 255, 255 }, high[3] = { 0, 0, 0 };
    int i, k, turn, error = 0, tried;
    unsigned c0, c1, indices, n0, n1, nindices;

    for (i = 0; i < 16; i++)
        for (k = 0; k < 3; k++)
        {
            const int v = block[i][k];

            px[i][k] = v;
            sum[k] += v;
            if (v < low[k]) low[k] = v;
            if (v > high[k]) high[k] = v;
        }

    if (low[0] == high[0] && low[1] == high[1] && low[2] == high[2])
    {
        c0 = (unsigned)(blc_one[0][low[2]][0] << 11 | blc_one[1][low[1]][0] << 5 | blc_one[0][low[0]][0]);
        c1 = (unsigned)(blc_one[0][low[2]][1] << 11 | blc_one[1][low[1]][1] << 5 | blc_one[0][low[0]][1]);
        indices = 0xaaaaaaaau;
    }
    else
    {
        float cov[6] = { 0, 0, 0, 0, 0, 0 }, mean[3], v[3], from[3], to[3], least = 1e9f, most = -1e9f, len;

        for (k = 0; k < 3; k++)
        {
            mean[k] = (float)sum[k] * (1.0f / 16.0f);
            v[k] = (float)(high[k] - low[k]);
        }
        for (i = 0; i < 16; i++)
        {
            const float b = (float)px[i][0] - mean[0], g = (float)px[i][1] - mean[1], r = (float)px[i][2] - mean[2];

            cov[0] += b * b; cov[1] += b * g; cov[2] += b * r;
            cov[3] += g * g; cov[4] += g * r; cov[5] += r * r;
        }
        /* the diagonal of the box, with the slopes that the pixels have */
        if (cov[1] < 0.0f) v[0] = -v[0];
        if (cov[4] < 0.0f) v[2] = -v[2];
        for (turn = 0; turn < 4; turn++)
        {
            const float b = cov[0] * v[0] + cov[1] * v[1] + cov[2] * v[2];
            const float g = cov[1] * v[0] + cov[3] * v[1] + cov[4] * v[2];
            const float r = cov[2] * v[0] + cov[4] * v[1] + cov[5] * v[2];
            const float big = fmaxf(fabsf(b), fmaxf(fabsf(g), fabsf(r)));

            if (big < 1e-3f)
                break;
            v[0] = b / big; v[1] = g / big; v[2] = r / big;
        }
        len = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
        if (len < 1e-6f)
        {
            v[0] = v[1] = v[2] = 1.0f;
            len = 3.0f;
        }
        for (i = 0; i < 16; i++)
        {
            const float at = ((float)px[i][0] - mean[0]) * v[0] + ((float)px[i][1] - mean[1]) * v[1]
                           + ((float)px[i][2] - mean[2]) * v[2];

            if (at < least) least = at;
            if (at > most) most = at;
        }
        for (k = 0; k < 3; k++)
        {
            from[k] = mean[k] + v[k] * most / len;
            to[k] = mean[k] + v[k] * least / len;
        }
        c0 = BLC_l_Pack(from);
        c1 = BLC_l_Pack(to);
        error = BLC_l_Match(px, c0, c1, &indices);
        for (turn = 0; turn < BLC_TURNS && error; turn++)
        {
            nindices = indices;
            if (!BLC_l_Refine(px, indices, &n0, &n1) || (n0 == c0 && n1 == c1))
                break;
            tried = BLC_l_Match(px, n0, n1, &nindices);
            if (tried >= error)
                break;
            error = tried;
            c0 = n0; c1 = n1; indices = nindices;
        }
    }

    /* c0 > c1 says "four colours" */
    if (c0 < c1)
    {
        const unsigned c = c0;

        c0 = c1;
        c1 = c;
        indices ^= 0x55555555u;
    }
    else if (c0 == c1)
        indices = 0;
    out[0] = (u8)c0; out[1] = (u8)(c0 >> 8);
    out[2] = (u8)c1; out[3] = (u8)(c1 >> 8);
    out[4] = (u8)indices; out[5] = (u8)(indices >> 8);
    out[6] = (u8)(indices >> 16); out[7] = (u8)(indices >> 24);
    return error;
}

/* The nearest of `steps` + 1 levels between from and to (in that order:
   0, 2, 3 ... 1), and 0 and 255 besides when there are only six. */
static int BLC_l_AlphaMatch(const int* a, const int* levels, int steps, int* which)
{
    const int from = levels[0], span = levels[1] - from;
    const int scale = span ? (steps << 16) / span : 0;
    int i, error = 0;

    for (i = 0; i < 16; i++)
    {
        int place = ((a[i] - from) * scale + 0x8000) >> 16, k, d;

        place = place < 0 ? 0 : place > steps ? steps : place;
        k = place == 0 ? 0 : place == steps ? 1 : place + 1;
        d = (a[i] - levels[k]) * (a[i] - levels[k]);
        if (steps == 5)
        {
            if (a[i] * a[i] < d)
            {
                d = a[i] * a[i];
                k = 6;
            }
            if ((255 - a[i]) * (255 - a[i]) < d)
            {
                d = (255 - a[i]) * (255 - a[i]);
                k = 7;
            }
        }
        which[i] = k;
        error += d;
    }
    return error;
}

static void BLC_l_Alpha(const u8 block[16][4], u8* out)
{
    int a[16], levels[8], which[16], other[16], low = 255, high = 0, inLow = 255, inHigh = 0;
    int i, k, a0, a1, error;
    unsigned long long bits = 0;

    for (i = 0; i < 16; i++)
    {
        const int v = a[i] = block[i][3];

        if (v < low) low = v;
        if (v > high) high = v;
        if (v > 0 && v < 255)
        {
            if (v < inLow) inLow = v;
            if (v > inHigh) inHigh = v;
        }
    }
    a0 = high;
    a1 = low;
    if (low == high)
    {
        out[0] = out[1] = (u8)low;
        memset(out + 2, 0, 6);
        return;
    }
    /* eight steps from the highest to the lowest */
    levels[0] = a0;
    levels[1] = a1;
    for (k = 2; k < 8; k++)
        levels[k] = ((8 - k) * a0 + (k - 1) * a1) / 7;
    error = BLC_l_AlphaMatch(a, levels, 7, which);
    if (error && (low == 0 || high == 255))
    {
        /* or six between the others, with 0 and 255 besides */
        if (inLow > inHigh)
            inLow = inHigh = 128;
        levels[0] = inLow;
        levels[1] = inHigh;
        for (k = 2; k < 6; k++)
            levels[k] = ((6 - k) * inLow + (k - 1) * inHigh) / 5;
        levels[6] = 0;
        levels[7] = 255;
        if (BLC_l_AlphaMatch(a, levels, 5, other) < error)
        {
            a0 = inLow;
            a1 = inHigh;
            memcpy(which, other, sizeof(which));
        }
    }
    for (i = 0; i < 16; i++)
        bits |= (unsigned long long)which[i] << (3 * i);
    out[0] = (u8)a0;
    out[1] = (u8)a1;
    for (i = 0; i < 6; i++)
        out[2 + i] = (u8)(bits >> (8 * i));
}

typedef struct
{
    const u8* pixels;
    int       w, h, bc3;
    u8*       blocks;
    int       pitch;
} tBlcLoop;

static void BLC_l_Body(void* arg, int first, int end)
{
    const tBlcLoop loop = *(const tBlcLoop*)arg;
    const int across = (loop.w + 3) / 4;
    int bx, by, x, y;

    for (by = first; by < end; by++)
    {
        u8* out = loop.blocks + (size_t)by * loop.pitch;
        int error = 0;

        for (bx = 0; bx < across; bx++)
        {
            u8 block[16][4];

            for (y = 0; y < 4; y++)
            {
                const int py = by * 4 + y < loop.h ? by * 4 + y : loop.h - 1;
                const u8* row = loop.pixels + (size_t)py * loop.w * 4;

                if (bx * 4 + 4 <= loop.w)
                    memcpy(block[y * 4], row + bx * 16, 16);
                else
                    for (x = 0; x < 4; x++)
                        memcpy(block[y * 4 + x], row + 4 * (bx * 4 + x < loop.w ? bx * 4 + x : loop.w - 1), 4);
            }
            if (loop.bc3)
            {
                BLC_l_Alpha((const u8(*)[4])block, out);
                out += 8;
            }
            error += BLC_l_Colour((const u8(*)[4])block, out);
            out += 8;
        }
        blc_error[by] = error;
    }
}

int BLC_b_Opaque(const unsigned char* pixels, int num)
{
    unsigned all = 0xffffffffu;
    int i;

    for (i = 0; i < num; i++)
    {
        unsigned p;

        memcpy(&p, pixels + 4 * (size_t)i, 4);
        all &= p;
    }
    return all >> 24 == 255;
}

int BLC_Encode(const unsigned char* pixels, int w, int h, int bc3, unsigned char* blocks, int pitch)
{
    tBlcLoop loop = { pixels, w, h, bc3, blocks, pitch };
    const int rows = (h + 3) / 4;
    float error = 0.0f;
    int i;

    if (rows > BLC_ROWS)
        return 1 << 20;

    if (!blc_ready)
        BLC_l_Prepare();
    EQP_Writes(blocks, pitch * rows);
    EQP_Run(BLC_l_Body, &loop, rows, 2);
    for (i = 0; i < rows; i++)
        error += (float)blc_error[i];
    return (int)(error / (3.0f * 16.0f * (float)rows * (float)((w + 3) / 4)));
}

void BLC_Halve(unsigned char* pixels, int w, int h)
{
    const int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
    const int right = w > 1 ? 4 : 0, down = h > 1 ? w * 4 : 0;
    int x, y, c;

    for (y = 0; y < nh; y++)
    {
        const u8* from = pixels + (size_t)(h > 1 ? 2 * y : y) * w * 4;
        u8* to = pixels + (size_t)y * nw * 4;

        for (x = 0; x < nw; x++, from += w > 1 ? 8 : 4, to += 4)
        {
            u8 p[4];

            for (c = 0; c < 4; c++)
                p[c] = (u8)((from[c] + from[c + right] + from[c + down] + from[c + right + down] + 2) >> 2);
            memcpy(to, p, 4);
        }
    }
}
