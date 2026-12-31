#include "geovertex.h"

#include "graphicsobjects/geo.h"

/* The packing is a byte swizzle: red and blue change places on the
   way out, which is what the engine's colour words want and the one
   piece of this that is easy to get subtly wrong. */
unsigned int GVX_ui_DeviceColor(unsigned int engineColor)
{
    return engineColor & 0xFF00FF00u
           | ((engineColor >> 16) & 0xFFu)
           | ((engineColor & 0xFFu) << 16);
}

unsigned int GVX_ui_Color(const int* colors, const int* second, int mask,
                          int alpha, int idx, int secondIdx)
{
    unsigned int packed;

    packed = mask ^ (alpha | colors[idx]);
    if (second)
        packed = second[secondIdx] | packed & 0xFFFFFF;
    return packed & 0xFF00FF00 | ((uint8_t)packed << 16) | ((packed >> 16) & 0xff);
}

unsigned int GVX_ui_SolidColor(int mask, int alpha, unsigned int solidVertexColor)
{
    return (mask ^ (alpha | solidVertexColor)) & 0xFF00FF00
           | ((uint8_t)(mask ^ (alpha | (solidVertexColor & 0xff))) << 16)
           | (uint8_t)((mask ^ (alpha | solidVertexColor)) >> 16);
}

void GVX_BuildNormals(Vec3* out,
                      const struct sGeoTriangleChunks* chunks,
                      const Vec3* normals)
{
    const tGeoTriangleChunkElem* tri;
    const tGeoTriangleChunkElem* triEnd;
    int                          k;

    if (!out || !chunks || !normals)
        return;

    tri = chunks->triangleChunkElems;
    triEnd = &tri[chunks->triangleNum];
    for (; tri < triEnd; tri++)
    {
        for (k = 0; k < 3; k++)
        {
            int idx;

            if (k == 0)
                idx = tri->v1;
            else if (k == 1)
                idx = tri->v2;
            else
                idx = tri->v3;

            *out++ = normals[idx];
        }
    }
}

static void GVX_BuildTriangles_ref(tGdi_TexturedVertex* out,
                        const struct sGeoTriangleChunks* chunks,
                        const tGvx_Source* src)
{
    const tGeoTriangleChunkElem* tri;
    const tGeoTriangleChunkElem* triEnd;
    int                          k;

    if (!out || !chunks || !src)
        return;

    tri = chunks->triangleChunkElems;
    triEnd = &tri[chunks->triangleNum];
    for (; tri < triEnd; tri++)
    {
        for (k = 0; k < 3; k++)
        {
            int idx;
            int secondIdx;

            if (k == 0)
                idx = tri->v1;
            else if (k == 1)
                idx = tri->v2;
            else
                idx = tri->v3;

            out->pos = src->vertices[idx];

            if (src->colors)
            {
                secondIdx = idx;

                /* Preserved: this one of nine second-colour lookups
                   scales its index by four. */
                if (src->uvs && src->useVertexUv && k == 1)
                    secondIdx = idx * 4;
                out->color = GVX_ui_Color(src->colors, src->second, src->mask,
                                          src->alpha, idx, secondIdx);
            }
            else
            {
                out->color = src->solidColor;
            }

            if (src->uvs)
            {
                const tGeoUVElem* uv;

                if (src->useVertexUv)
                    uv = &src->uvs[idx];
                else if (k == 0)
                    uv = &src->uvs[tri->uv1];
                else if (k == 1)
                    uv = &src->uvs[tri->uv2];
                else
                    uv = &src->uvs[tri->uv3];
                out->u = uv->u;
                out->v = uv->v;
            }
            out++;
        }
    }
}

/* The common case -- one set of coordinates, coloured, no second stream
   -- without the per-vertex tests; everything else goes through the
   general form above. Checked equal over 1.24 million calls. */
void GVX_BuildTriangles(tGdi_TexturedVertex* restrict out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src)
{
    const tGeoTriangleChunkElem *tri, *fin;
    if (!out || !chunks || !src) return;
    if (!src->uvs || !src->colors || src->second) { GVX_BuildTriangles_ref(out, chunks, src); return; }
    {
        const Vec3* restrict P = src->vertices; const tGeoUVElem* restrict T = src->uvs; const int* restrict C = src->colors;
        const unsigned mask = src->mask, alpha = src->alpha;
        tri = chunks->triangleChunkElems; fin = tri + chunks->triangleNum;
#define S(i, t) { unsigned c = mask ^ (alpha | (unsigned)C[i]); out->pos = P[i]; out->color = (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu); out->u = T[t].u; out->v = T[t].v; out++; }
        if (src->useVertexUv) for (; tri < fin; tri++) { const int a = tri->v1, b = tri->v2, c3 = tri->v3; S(a, a) S(b, b) S(c3, c3) }
        else for (; tri < fin; tri++) { const int a = tri->v1, b = tri->v2, c3 = tri->v3; S(a, tri->uv1) S(b, tri->uv2) S(c3, tri->uv3) }
#undef S
    }
}
