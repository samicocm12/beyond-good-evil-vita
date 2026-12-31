/* An empty renderer: answers the whole interface and draws nothing. The first builds use it to check that the engine
   links and runs on the Vita, and to measure the cost of the game alone. Generated from platform/glrender.h. */
#include "../common.h"
#include "../gdi.h"
#include "../platform/glrender.h"

static int s_z = 1;
unsigned VID_g_appels;

int GL_b_Available(void) { return 0; }       /* never instead of the Direct3D row, whatever engine.ini asks for */
void* GL_p_CreateDevice(void) { static int etat[1024]; return etat; }
void GL_DestroyDevice(void* rendererState) {  }
int GL_Init(HWND hwnd, struct sGdi_DisplayData* dd) { return 0; }
int GL_Close(void) { return 0; }
int GL_ReadaptDisplay(HWND hwnd, struct sGdi_DisplayData* dd) { return 0; }
void GL_Clear(int which, int color) {  }
void GL_Flip(void) {  }
void GL_PC_AE(struct sWorld* world) {  }
void GL_GetDrawingSize(int* width, int* height) { if (width) *width = 960; if (height) *height = 544; }
void GL_SetZEnable(int on) { s_z = on; }
int GL_i_ZEnable(void) { return s_z; }
void GL_SetZWriteEnable(int on) {  }
int GL_b_CanDiffuse2x(void) { return 0; }
int GL_b_WantsNoFlare(void) { return 0; }
int GL_b_NoZonAlpha(void) { return 0; }
int GL_b_DepthBlurOn(void) { return 0; }
void GL_SetCanDiffuse2x(int on) {  }
void GL_SetWantsNoFlare(int on) {  }
void GL_SetNoZonAlpha(int on) {  }
int GL_b_Ready(void) { return 1; }
const char* GL_sz_Name(void) { return "affichage vide"; }
int GL_b_GeometryHasCache(struct sGEOGRO* gro) { return 0; }
void GL_DiscardGeometryCache(struct sGEOGRO* gro) {  }
void GL_BuildGeometryCaches(struct sWorld* world) {  }
void GL_RebuildDepthBlurRamp(void) {  }
void GL_BeginScene(void) {  }
void GL_OverlayBegin(void) {  }
void GL_OverlayDrawQuads(const void* vertices, int triangleCount) {  }
void GL_OverlayEnd(void) {  }
int GL_SetViewMatrix(Mtx4x4* mtxptr) { return 0; }
void GL_SetProjectionMatrix(tDDCamStruct* a1) {  }
int GL_DrawElementIndexedTriangles(struct sGeoTriangleChunks* a1, Vec3* a2, struct sGeoUVElem* a3, int a4) { VID_g_appels++; return 0; }
int GL_Request(int type, void* param) { return 0; }
void GL_TextureInit(int a1, int a2, char a3) {  }
int GL_DrawSprites(tGeoSprites* a1, Vec3* a2, int num) { return 0; }
int GL_TextureStore(struct sGdi_DisplayData* a1, int a2) { return 0; }
void GL_PaletteLoad(struct sGdi_DisplayData* a1, struct sEngTexListElemStruct* a2, struct sEngTexIntermediateStruct* a3, int a4) {  }
int GL_SetTexturePalette(struct sGdi_DisplayData* a1, struct sEngTexListElemStruct* a2, struct sEngTexIntermediateStruct* a3, int a4) { return 0; }
void GL_TextureUnload(struct sGdi_DisplayData* a1, struct sEngPaletteElem *a2, int a3) {  }
void GL_SetTextureTarget(struct sGdi_DisplayData* a1, int a2, int a3, int a4) {  }
void GL_ReleaseTextures(struct sGdi_DisplayData* dd) {  }
void GL_SetRenderTargetAndBackupPreviousSDW(int textureID, int clear) {  }
void GL_SetViewMatrixSDW(Mtx4x4* mtxptr, float* unused) {  }
void GL_SetTexCoordIndex(int stage, int source) {  }
void GL_SetTexCoordMatrix(int stage, const Mtx4x4* matrix) {  }
void GL_SetTextureTransformFlags(int stage, int transform) {  }
int GL_b_VideoDisplayCreate(int width, int height) { return 0; }
void GL_VideoDisplayClose(void) {  }
int GL_b_VideoFrameLock(void** bits, int* pitch, int* height) { return 0; }
void GL_VideoFrameUnlock(void) {  }
void GL_VideoFramePresent(int width, int height, int fit) {  }
void* GL_p_SunSamplerCreate(void) { return 0; }
void GL_SunSamplerDestroy(void* sampler) {  }
int GL_b_SunSamplerReady(void* sampler) { return 0; }
int GL_b_SunSamplingNow(void* sampler) { return 0; }
void GL_SunSampleQueue(void* sampler, const int* x, const int* y, int num, int pointMask, float cameraZ) {  }
int GL_b_SunSampleRead(void* sampler, int* outBlocked) { return 0; }
void GL_SunEffectOnOff(void* sampler, int on) {  }
void* GL_p_CreateAlphaTexture(int width, int height, const uint8_t* coverage) { static int t; return &t; }
void GL_DestroyAlphaTexture(void* texture) {  }
void GL_OverlayDrawTexturedQuads(void* texture, const void* vertices, int triangleCount) {  }
void GL_PrepareWaterRendering(void) {  }
void GL_DrawWater(struct sWaterParamsGlobalStruct* water) {  }
