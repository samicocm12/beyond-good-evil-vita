/* The heavy loops of a frame, written for the Vita's vector unit.

   Each one replaces a loop of the engine, which stays where it was as the
   reference: the build with CALCULS_VERIFIE runs both on what the game
   really gives them and reports the largest difference
   (ref/outils_tmp/calculs.sh). What only makes the picture may differ in
   the last digits; what the game decides from is the same to the bit. */
#ifndef CALCULS_H
#define CALCULS_H

#include "../water.h"
#include "../watermesh.h"
#include "../geovertex.h"
#include "../graphicsobjects/geo.h"

#if defined(CALCULS_VERIFIE) && !defined(CALCULS_SANS_CONTROLE)
/* controle/calculs.c: both versions, compared */
#define CAL_BlurNormal VER_BlurNormal
#define CAL_WaterLine VER_WaterLine
#define CAL_WaterShade VER_WaterShade
#define CAL_WaterVertices VER_WaterVertices
#define CAL_Shadow VER_Shadow
#define CAL_Specular VER_Specular
#define CAL_LightDirection VER_LightDirection
#define CAL_LightPoint VER_LightPoint
#define CAL_AddColor VER_AddColor
#define CAL_Normals VER_Normals
#define CAL_Triangles VER_Triangles
#define CAL_DeviceColors VER_DeviceColors
#endif

/* water.c, watermesh.c */
void CAL_BlurNormal(Vec3* normals, int rowLength, int rowCount);
void CAL_WaterLine(Vec3* out, tWtrStruct2* map, int sizeLog2, float tiling, Vec3* start, Vec3* step,
                   int count, float choppyScale, float heightScale);
void CAL_WaterShade(Vec3* vertices, Vec3* camera, Vec3* normalsOut, Vec3* reflectionOut, int* colorOut,
                    int rowLength, int* colorRamp);
void CAL_WaterVertices(const tWms_Source* src, tWms_Vertex* out);
void CAL_WaterVerticesAlone(const tWms_Source* src, tWms_Vertex* out);      /* on the calling thread, whichever it is */

/* shadow.c: where each vertex falls in the shadow and how dark it gets.
   A triangle is worth drawing when the codes of its three corners, put
   together, have all six bits. */
#define CAL_SHADOW_ALL 63
typedef struct
{
    const Vec3* vertices;
    const Vec3* normals;
    tGeoUVElem* uvs;
    float* colors;
    Vec3 U, V, Z, dist, shadow;
    unsigned int baseColor;
    unsigned char* codes;
} tCal_Shadow;
void CAL_ShadowColors(unsigned int baseColor);      /* before the team starts */
void CAL_Shadow(const tCal_Shadow* loop, int first, int end);

/* soft.c */
void CAL_Specular(const Vec3* vertices, const Vec3* normals, Vec3* out, const Vec3* eye, int mirrored, int num);

/* lights.c */
typedef struct
{
    unsigned int color;             /* what a full light adds */
    const int* curve;               /* LIGHT_gpul_CurrentTable */
    unsigned int added[34];
} tCal_Light;
void CAL_LightColors(tCal_Light* light, unsigned int color, const int* curve);
void CAL_LightDirection(const tCal_Light* light, unsigned int* colors, const Vec3* normals, const Vec3* direction,
                        float scale, int always, int num);
void CAL_LightPoint(const tCal_Light* light, unsigned int* colors, const Vec3* normals, const Vec3* points,
                    const Vec3* at, float squaredNear, float squaredFar, float inverseSpan, int num);
void CAL_AddColor(unsigned int color, const unsigned int* src, int num, unsigned int* dest);
/* LIGHT_SubColor, from src into dest. */
void CAL_SubColor(unsigned int* dest, const unsigned int* src, int num, unsigned int color);

/* graphicsobjects/geo.c: 0 when the object is left to the engine's loop */
int CAL_Normals(struct sGEOGRO* geo, Vec3* vertices, int mirrored);
int CAL_NormalsCanBeAhead(struct sGEOGRO* geo);
void CAL_NormalsAhead(struct sGEOGRO* geo, const Vec3* vertices, int mirrored, Vec3* out);

/* geovertex.c, platform/d3drender.c */
void CAL_Triangles(tGdi_TexturedVertex* out, const struct sGeoTriangleChunks* chunks, const tGvx_Source* src);
void CAL_DeviceColors(unsigned int* out, const int* colors, unsigned int mask, unsigned int alpha, int num);
void CAL_FillColor(unsigned int* out, unsigned int color, int num);      /* the same one everywhere, as CAL_DeviceColors turns it */

#endif
