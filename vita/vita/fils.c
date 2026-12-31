/* Every thread of the program is created through here (build.sh, --wrap=sceKernelCreateThread).
   SDL asks for no core in particular, and a priority just above the game's: its sound mixing, about 94 times a second,
   then lands on the game's core and turns the game out of it. The sound's threads get the two other cores. */
#include <psp2/kernel/threadmgr.h>
#include <string.h>

#ifndef SON_COEURS
#define SON_COEURS 0x60000      /* core 1 or 2, whichever is free; 0 leaves SDL's choice */
#endif

SceUID __real_sceKernelCreateThread(const char* name, SceKernelThreadEntry entry, int priority, SceSize stack, SceUInt attr, int cores, const SceKernelThreadOptParam* option);
void FILS_Note(SceUID thread, const char* name) __attribute__((weak));     /* measuring build: controle/attente.c */

SceUID __wrap_sceKernelCreateThread(const char* name, SceKernelThreadEntry entry, int priority, SceSize stack, SceUInt attr, int cores, const SceKernelThreadOptParam* option)
{
    SceUID thread;

    if (!cores && name && (!strncmp(name, "SDLAudio", 8) || !strncmp(name, "irisEng s", 9)))      /* its two threads: sndbackend.c */
        cores = SON_COEURS;
    thread = __real_sceKernelCreateThread(name, entry, priority, stack, attr, cores, option);
    if (FILS_Note && thread >= 0)
        FILS_Note(thread, name);
    return thread;
}
/* The speaker plays one block while the next is made: a call that comes later than a block lasts left it nothing to
   play. Measured here, for the log (sndplatform.c); the measuring build has its own (controle/attente.c). */
#ifndef ATTENTE
#include <psp2/audioout.h>
unsigned FILS_gu_Late, FILS_gu_Longest, FILS_gu_Lasts;
int __real_sceAudioOutOutput(int port, const void* data);

int __wrap_sceAudioOutOutput(int port, const void* data)
{
    static SceInt64 since;
    int r;

    if (since)
    {
        const unsigned us = (unsigned)(sceKernelGetSystemTimeWide() - since);

        if (us > FILS_gu_Longest)
            FILS_gu_Longest = us;
        if (FILS_gu_Lasts && us > FILS_gu_Lasts)
            __atomic_fetch_add(&FILS_gu_Late, 1, __ATOMIC_RELAXED);
    }
    r = __real_sceAudioOutOutput(port, data);
    since = sceKernelGetSystemTimeWide();
    return r;
}
#else
unsigned FILS_gu_Late, FILS_gu_Longest, FILS_gu_Lasts;
#endif
