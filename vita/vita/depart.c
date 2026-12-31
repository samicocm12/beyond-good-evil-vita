/* What a Vita program declares about itself, and the few system calls it does not have. */
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>

/* The engine takes one 40 MB arena; the rest is mostly the Direct3D layer's copies of textures and buffers. */
int          _newlib_heap_size_user     = 200 * 1024 * 1024;
unsigned int sceUserMainThreadStackSize = 2 * 1024 * 1024;

/* The shell never runs a game twice, so the lock is always free. */
int flock(int fd, int operation) { (void)fd; (void)operation; return 0; }

void SDL_SetMainReady(void);

__attribute__((constructor)) static void depart(void)
{
    SDL_SetMainReady();
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
}

/* The console writes its own crash dumps (ux0:data/psp2core-*). */
void        CRD_InitModule(void) {}
const char* CRD_pc_DumpDir(void) { return ""; }
