/* Which triangles of an object the shadows near it may fall on.

   The engine asked every vertex and every triangle of every object near a shadow, for each shadow: 9 000 vertices and
   13 000 triangles a picture at the lighthouse, to keep about a hundred and to find most shadows fall on nothing. Here
   the object is gone through once for up to eight shadows, which only says which triangles may be kept: the engine's own
   sums and its own test are then done for those, in the same order, so what is drawn is the same to the bit. */
#ifndef OMBRES_H
#define OMBRES_H
#include "calculs.h"

#define OMB_SHADOWS 8

typedef struct { const tGeoTriangleChunkElem* elem; unsigned int shadows; /* bit k: the k-th may fall on it */ } tOmb_Hit;
extern tOmb_Hit OMB_g_Hits[];
extern int OMB_gi_HitNum;

/* Of each shadow, only U, V, Z and dist are read. 0: too large an object, nothing is said of it. */
int OMB_Look(const tGEOGRO* geo, const Vec3* vertices, const tCal_Shadow* shadows, int num);
/* Before the first of the vertices of one shadow is asked for; then for each corner. */
void OMB_Start(void);
void OMB_Vertex(const tCal_Shadow* shadow, int vertex, int vertexNum);
#endif
