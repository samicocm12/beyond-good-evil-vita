/* See journal.h.
 *
 * Two texts of 64 KB: the threads that log add to one, and once a second it is handed to the writing thread while the
 * other takes its place. The writer never holds the lock, so a game that logs never waits for the card, nor for a thread
 * of low priority that has been turned out while it held something. Two exceptions, both in full on the card as before:
 * the last words before the program ends, and a text that fills up while the other one is still being written. */
#include "journal.h"
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROOM     (64 * 1024)
#define PRIORITY 170            /* below everything that draws, computes or mixes sound */
#define CORES    0x60000        /* 1 or 2, never the game's */
#define EVERY    1000000u       /* microseconds */

static FILE* file;
static char  texts[2][ROOM];
static int   used[2], front;            /* under the lock */
static volatile int writing;            /* the other text belongs to the writer */
static volatile unsigned handed;        /* when, for the last time */
static SceKernelLwMutexWork lock __attribute__((aligned(8)));
static SceUID wake = -1;
static int hasWriter;

static unsigned now_us(void) { return (unsigned)sceKernelGetSystemTimeWide(); }

static void put(int which)
{
    if (used[which])
    {
        fwrite(texts[which], 1, used[which], file);
        fflush(file);
    }
    used[which] = 0;
}

static int writer(SceSize size, void* p)
{
    (void)size; (void)p;
    for (;;)
    {
        sceKernelWaitSema(wake, 1, NULL);
        if (__atomic_load_n(&writing, __ATOMIC_ACQUIRE))
        {
            put(front ^ 1);             /* front does not move while this one is being written */
            __atomic_store_n(&writing, 0, __ATOMIC_RELEASE);
        }
    }
    return 0;
}

/* The three below: with the lock. */
static void wait_writer(void)
{
    while (__atomic_load_n(&writing, __ATOMIC_ACQUIRE))
        sceKernelDelayThread(200);
}

static void hand_over(void)
{
    handed = now_us();
    if (!hasWriter)
    {
        put(front);
        return;
    }
    front ^= 1;
    __atomic_store_n(&writing, 1, __ATOMIC_RELEASE);
    sceKernelSignalSema(wake, 1);
}

static void tick(void)
{
    if (now_us() - handed >= EVERY && !__atomic_load_n(&writing, __ATOMIC_ACQUIRE) && used[front])
        hand_over();
}

int JRN_Open(const char* path)
{
    SceUID thread;

    if (file)
        return 1;
    if (!(file = fopen(path, "w")))
        return 0;
    setvbuf(file, NULL, _IOFBF, 16384);
    sceKernelCreateLwMutex(&lock, "journal", 0, 0, NULL);
    wake = sceKernelCreateSema("journal", 0, 0, 1, NULL);
    thread = sceKernelCreateThread("journal", writer, PRIORITY, 16 * 1024, 0, CORES, NULL);
    hasWriter = wake >= 0 && thread >= 0 && sceKernelStartThread(thread, 0, NULL) >= 0;
    handed = now_us();
    atexit(JRN_Flush);
    return 1;
}

void JRN_Write(const char* text, int atOnce)
{
    const int n = (int)strlen(text);

    if (!file || n > ROOM)
        return;
    sceKernelLockLwMutex(&lock, 1, NULL);
    if (used[front] + n > ROOM)
    {
        wait_writer();
        hand_over();
    }
    memcpy(texts[front] + used[front], text, n);
    used[front] += n;
    if (atOnce)
    {
        wait_writer();
        put(front);
    }
    else
        tick();
    sceKernelUnlockLwMutex(&lock, 1);
}

void JRN_Tick(void)
{
    if (!file || now_us() - handed < EVERY)
        return;
    sceKernelLockLwMutex(&lock, 1, NULL);
    tick();
    sceKernelUnlockLwMutex(&lock, 1);
}

void JRN_Flush(void)
{
    if (!file)
        return;
    sceKernelLockLwMutex(&lock, 1, NULL);
    wait_writer();
    put(front);
    sceKernelUnlockLwMutex(&lock, 1);
}
