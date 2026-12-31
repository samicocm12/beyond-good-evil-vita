#include "fileio.h"

#ifdef _WIN32

#include <io.h>
#include <windows.h>
#include <sys/stat.h>

int FIO_i_Seek(FILE* fp, long long offset, int origin)
{
    return _fseeki64(fp, (__int64)offset, origin);
}

long long FIO_i64_Tell(FILE* fp)
{
    return (long long)_ftelli64(fp);
}

int FIO_b_Writable(const char* path)
{
    /* 2 is the write-permission question. The constant rather than
       W_OK because this library does not define that name. */
    return _access(path, 2) == 0;
}

int FIO_b_MakeWritable(const char* path)
{
    return _chmod(path, _S_IREAD | _S_IWRITE) == 0;
}

long long FIO_i64_FreeSpace(const char* dir)
{
    ULARGE_INTEGER free;

    /* What is free to this user rather than what is free on the
       volume: a quota makes those different, and the smaller one is
       what a save has to fit in. */
    if (!GetDiskFreeSpaceExA(dir, &free, 0, 0))
        return -1;
    return (long long)free.QuadPart;
}

#else /* not Windows */

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <unistd.h>

/* A seek that cannot reach past two gigabytes would work until the
   big file grew, which is the worst way to be wrong. */
#if !defined(_LP64) && !defined(__LP64__)
#if !defined(_FILE_OFFSET_BITS) || _FILE_OFFSET_BITS != 64
#error "a 32-bit build needs _FILE_OFFSET_BITS=64 for the big file"
#endif
#endif

#ifdef __vita__

/* The console's C library counts in thirty-two bits whatever is asked of
   it, and the big file is larger than that, so the big file is read with
   the system's own calls, through a window of its own. The handle is the
   address of FIO_g_Big, which no FILE can have. */
#include "dbg.h"
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include <string.h>

#define FIO_WINDOW (64 * 1024)

static struct sFioBig
{
    SceUID        fd;
    long long     pos, size, windowPos;
    size_t        windowSize;
    unsigned char window[FIO_WINDOW] __attribute__((aligned(64)));
} FIO_g_Big = { -1 };
static char  FIO_gsz_Big[256];
static SceUID FIO_g_BigReopen = -1;     /* one thread at a time */

#define FIO_IS_BIG(fp) ((void*)(fp) == (void*)&FIO_g_Big)

FILE* FIO_p_OpenBig(const char* path)
{
    SceUID fd;

    if (FIO_g_Big.fd >= 0)
        return NULL; /* there is one big file */
    fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    if (FIO_g_BigReopen < 0)
        FIO_g_BigReopen = sceKernelCreateMutex("big_reopen", 0, 0, NULL);
    snprintf(FIO_gsz_Big, sizeof(FIO_gsz_Big), "%s", path);
    FIO_g_Big.fd = fd;
    FIO_g_Big.pos = 0;
    FIO_g_Big.windowSize = 0;
    FIO_g_Big.size = sceIoLseek(fd, 0, SCE_SEEK_END);
    return (FILE*)(void*)&FIO_g_Big;
}

int FIO_i_CloseBig(FILE* fp)
{
    int result;

    if (!FIO_IS_BIG(fp))
        return fclose(fp);
    result = sceIoClose(FIO_g_Big.fd);
    FIO_g_Big.fd = -1;
    return result < 0 ? EOF : 0;
}

/* The big file stays open from start to end, but the console may let go of it, which it does with the card when it
   sleeps. A read that fails opens it again, for up to five seconds: the card takes a moment to be there. Several
   threads read: the first one to see it opens it, the others find it done. */
static void FIO_l_ReopenBig(SceUID lost, int error)
{
    SceUID fd;

    sceKernelLockMutex(FIO_g_BigReopen, 1, NULL);
    if (__atomic_load_n(&FIO_g_Big.fd, __ATOMIC_ACQUIRE) == lost)
    {
        fd = sceIoOpen(FIO_gsz_Big, SCE_O_RDONLY, 0);
        if (fd >= 0)
        {
            __atomic_store_n(&FIO_g_Big.fd, fd, __ATOMIC_RELEASE);
            sceIoClose(lost);
            DBG_OutputDebugString("FIO: big file lost (0x%08X), open again\n", (unsigned)error);
        }
    }
    sceKernelUnlockMutex(FIO_g_BigReopen, 1);
}

static size_t FIO_l_ReadAt(long long where, void* dst, size_t size)
{
    size_t done = 0;
    int    tries = 0;

    while (done < size)
    {
        SceUID fd = __atomic_load_n(&FIO_g_Big.fd, __ATOMIC_ACQUIRE);
        int    got = sceIoPread(fd, (char*)dst + done, size - done, where + (long long)done);

        if (got < 0 && tries++ < 50)
        {
            FIO_l_ReopenBig(fd, got);
            if (tries > 1)
                sceKernelDelayThread(100000);
            continue;
        }
        if (got <= 0)
            break;
        done += (size_t)got;
    }
    return done;
}

/* Test aid (essai.txt, "perte"): what sleep would do. */
void FIO_LoseBig(void)
{
    if (FIO_g_Big.fd >= 0)
        sceIoClose(FIO_g_Big.fd);
}

int FIO_b_BigByPosition(void)
{
    return FIO_g_Big.fd >= 0;
}

size_t FIO_i_ReadBigAt(long long where, void* dst, size_t size)
{
    return FIO_l_ReadAt(where, dst, size);
}

size_t FIO_i_ReadBig(void* dst, size_t itemSize, size_t count, FILE* fp)
{
    size_t size = itemSize * count, done = 0;

    if (!FIO_IS_BIG(fp))
        return fread(dst, itemSize, count, fp);
    while (done < size)
    {
        long long into = FIO_g_Big.pos - FIO_g_Big.windowPos;
        size_t    part = size - done;

        if (into >= 0 && into < (long long)FIO_g_Big.windowSize)
        {
            if (part > FIO_g_Big.windowSize - (size_t)into)
                part = FIO_g_Big.windowSize - (size_t)into;
            memcpy((char*)dst + done, FIO_g_Big.window + into, part);
        }
        else if (part >= FIO_WINDOW)
        {
            part = FIO_l_ReadAt(FIO_g_Big.pos, (char*)dst + done, part);
            if (!part)
                break;
        }
        else
        {
            FIO_g_Big.windowPos = FIO_g_Big.pos;
            FIO_g_Big.windowSize = FIO_l_ReadAt(FIO_g_Big.pos, FIO_g_Big.window, FIO_WINDOW);
            if (!FIO_g_Big.windowSize)
                break;
            continue;
        }
        FIO_g_Big.pos += (long long)part;
        done += part;
    }
    return itemSize ? done / itemSize : 0;
}

#endif

int FIO_i_Seek(FILE* fp, long long offset, int origin)
{
#ifdef __vita__
    if (FIO_IS_BIG(fp))
    {
        if (origin == SEEK_CUR)
            offset += FIO_g_Big.pos;
        else if (origin == SEEK_END)
            offset += FIO_g_Big.size;
        if (offset < 0)
            return -1;
        FIO_g_Big.pos = offset;
        return 0;
    }
#endif
    return fseeko(fp, (off_t)offset, origin);
}

long long FIO_i64_Tell(FILE* fp)
{
#ifdef __vita__
    if (FIO_IS_BIG(fp))
        return FIO_g_Big.pos;
#endif
    return (long long)ftello(fp);
}

int FIO_b_Writable(const char* path)
{
    return access(path, W_OK) == 0;
}

int FIO_b_MakeWritable(const char* path)
{
    /* The owner's own file, readable by anyone: what the Windows call
       does, said the way this platform says it. Said in full rather
       than added to what is there, because the one caller is trying
       to open a file it could not, and reading the mode back to
       modify it is a second way to fail for no gain. */
    return chmod(path, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH) == 0;
}

#ifdef __vita__
#include <psp2/appmgr.h>
#include <psp2/io/devctl.h>

/* The C library's statvfs knows nothing of the memory card, and "nothing
   free" makes the game refuse every save. When neither system call will
   say, the save is let through: a card that is full fails the write. */
long long FIO_i64_FreeSpace(const char* dir)
{
    char         device[16];
    const char*  colon = strchr(dir, ':');
    SceIoDevInfo info;
    uint64_t     size = 0, avail = 0;

    if (!colon || colon - dir > (int)sizeof(device) - 2)
        return -1;
    memcpy(device, dir, colon - dir + 1);
    device[colon - dir + 1] = 0;
    memset(&info, 0, sizeof(info));
    if (sceIoDevctl(device, 0x3001, NULL, 0, &info, sizeof(info)) >= 0 && info.max_size > 0)
        return (long long)info.free_size;
    if (sceAppMgrGetDevInfo(device, &size, &avail) >= 0 && size > 0)
        return (long long)avail;
    return 0x7FFFFFFF;
}
#else
long long FIO_i64_FreeSpace(const char* dir)
{
    struct statvfs fs;

    if (statvfs(dir, &fs) != 0)
        return -1;
    /* f_bavail is what is free to this user, which is the number a
       save has to fit in: f_bfree counts blocks the file system keeps
       for itself as well. f_frsize and not f_bsize, because the block
       count is in fragments. */
    return (long long)fs.f_bavail * (long long)fs.f_frsize;
}
#endif

#endif
