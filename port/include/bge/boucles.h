#ifndef BGE_BOUCLES_H_
#define BGE_BOUCLES_H_

// Native versions of the heaviest vertex loops of the game. proto/natifs.py inserts the calls into the translated
// code. Each function returns false when the loop has been done (the translated loop is then skipped) and true when
// the translated loop must run: unsupported case, or check mode of the PC bench (BANC_CONTROLE=1), where end()
// compares the memory written by both versions.

#include <x86.h>

namespace boucles
{
using x86::reg32;

bool expandTriangles(reg32 tri, reg32 out, reg32 colour, reg32 ebp);
bool swizzleColours(reg32 mesh, reg32 ebp, reg32 colours, reg32 xorMask);
bool environmentUv(reg32 matrix, reg32 pos, reg32 end, reg32 depth, reg32 uv);
bool environmentLight(reg32 dir, reg32 pos, reg32 end, reg32 normals, reg32 depth);
bool environmentColour(reg32 values, reg32 end, reg32 colour);
bool vertexNormals(reg32 elements, reg32 elementsEnd, reg32 pos, reg32 normals, reg32 normalsEnd);
bool pointLight(reg32 frame, reg32 pos, reg32 colours, reg32 normals);
bool directionalLight(reg32 flags, reg32 normals, reg32 end, reg32 colours);
bool reflections(reg32 flags, reg32 centre, reg32 normals, reg32 end, reg32 pos, reg32 out);
bool skinPositions(reg32 matrix, reg32 weights, reg32 end, reg32 source, reg32 out);
bool transformVector(reg32 matrix, reg32 source, reg32 out);
bool multiplyMatrix(reg32 b, reg32 a, reg32 out);
bool sprites(reg32 esp, reg32 pos, reg32 end, reg32 alphas, reg32 header, reg32 colour);
bool indexedSprites(reg32 esp, reg32 list, reg32 end, reg32 alphas, reg32 colour);
bool waterRow(reg32 esp, reg32 ebp, reg32 row, reg32 table);
bool waterLight(reg32 esp, reg32 pos, reg32 below, reg32 eye, reg32 colours, reg32 reflected);
bool waterVertices(reg32 esp, reg32 pos, reg32 normals, reg32 colours);

// sub_b36c20, _ftol2: whole part of a double, called everywhere.
#ifdef __vita__
inline void end() {}
inline bool fastTruncate() { return true; }
inline void truncated(double, reg32, reg32) {}
#else
void end();
bool fastTruncate();
void truncated(double v, reg32 low, reg32 high);
#endif
}

#endif
