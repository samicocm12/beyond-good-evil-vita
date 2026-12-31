/* The colours of what no lamp reaches, worked out by another core while the game's thread goes on.
 *
 * An object's colours went through three arrays: its own, the same with the lamps' light, the same with the world's
 * light, and then the graphics chip's memory. Where no lamp shines, the last can be made from the first alone, and
 * the first stays as it is until the end of the picture: what is noted here is where it is, and the two arrays in
 * between are only written for who reads them.
 *
 * COL_Begin    the start colours are `source` (none: black); returns 0 where they have to be written now
 * COL_Final    the world's light is `ambient` (add: 0, none); the same
 * COL_Light    the array with the lamps' light is about to be read or added to
 * COL_Need     the final array is about to be read
 * COL_Drop     both arrays are about to be written by somebody else
 * COL_Post     has the colours of a mesh written to `out`; returns 0 where the caller has to
 * COL_Vectors  has the places of a mesh's vertices written to `out`, the added ones after them; the same
 * COL_Pose     the vertices of a deformed object are at `from`: returns 1 where the picture between two of the game's needs others,
 *              half way from `was` to `now`, both good until the picture is handed over
 * COL_PoseVectors  has them written to `out`, the frame's own then those of the picture between; `later`: by another core
 * COL_Stale    the arrays of the big buffer have changed: what was copied from them is not taken again
 * COL_Room     plain memory for what an EQP_Post reads, good until they are all done; NULL: none left
 * COL_Lamps    the lamps that shine on the object, for it to be lit where its colours are made; returns 0 where they have to be
 *              added now. `normals` and `points` are copied where `moving`; else they stay as they are until the end of the
 *              picture, but for COL_TurnNormals
 * COL_TurnNormals  the normals at `normals` are about to be turned over in their place
 * COL_Finish   something they are made from is about to change or go: they are all done on return */
#ifndef COULEURS_H
#define COULEURS_H

struct sGEOGRO;

#ifdef __vita__
#include "vita/calculs.h"
typedef struct
{
    tCal_Light light;
    int point, always;
    unsigned int* colors; const Vec3* normals;      /* lights.c: what it is added to, now */
    Vec3 at;                /* the light, or its direction */
    float squaredNear, squaredFar, inverseSpan;     /* inverseSpan: the strength, for a direction */
} tCol_Lamp;
int COL_Lamps(const struct sGEOGRO* geo, const tCol_Lamp* lamps, int num, const Vec3* normals, const Vec3* points, int moving, int turnX, int turnYZ);
void COL_TurnNormals(const Vec3* normals);
#ifdef COULEURS_VERIFIE
void COL_LampsAdded(void);
#endif
int COL_Begin(const struct sGEOGRO* geo, const int* source, int num);
int COL_Final(int add, unsigned int ambient);
void COL_Light(void);
void COL_Need(void);
void COL_Drop(void);
int COL_Post(const struct sGEOGRO* geo, const int* colors, unsigned int mask, unsigned int alpha, int solid, unsigned int* out, int num);
int COL_Vectors(const struct sGEOGRO* geo, const void* from, void* out);
int COL_Pose(const void* gao, const struct sGEOGRO* geo, const Vec3* from, const Vec3** now, const Vec3** was);
void COL_PoseVectors(const struct sGEOGRO* geo, const Vec3* now, const Vec3* was, void* out, int later);
void* COL_Room(int bytes);
void COL_Stale(void);
void COL_Finish(void);
#else
#define COL_Light() ((void)0)
#define COL_Need() ((void)0)
#define COL_Drop() ((void)0)
#define COL_Finish() ((void)0)
#define COL_TurnNormals(normals) ((void)0)
#endif

#endif
