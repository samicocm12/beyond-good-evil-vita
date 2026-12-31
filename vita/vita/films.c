/* The pictures of the animated textures (see films.h).

   Everything PC_VideoStreamSync does -- reading the big file, decoding, catching up, opening again at the end, turning
   to 32 bits -- is done by one thread of its own, for one texture at a time, into a buffer of the texture's own. The
   game's thread asks for the next picture when its time has come and takes it at a later frame, once it is there: the
   screen in the city's canal used to hold the game 3 ms a frame, and 10 to 20 whenever it was late.

   While a texture's work is under way its stream belongs to that thread. The big file is read by position, without
   the game's own place in it (FIO_i_ReadBigAt). */
#include <psp2/kernel/threadmgr.h>
#include <string.h>
#include "../textures.h"
#include "../memory.h"
#include "../bigfiles.h"
#include "../fileio.h"
#include "../films.h"

#define FILMS 32            /* TEX_Procedural_Add takes 16 at most, and each asks once */

enum { FILM_IDLE, FILM_ASKED, FILM_PICTURE, FILM_NOTHING };

typedef struct
{
    int       state;
    int       bytes;
    uint32_t* picture;
} tFilm;

extern int VIT_gi_Ab;       /* essai.c */
int VIT_Core3(void);        /* affichage_d3d9.cpp */
void DBG_OutputDebugString(const char* format, ...);

static tVideoStreamBF* asked[FILMS];
static unsigned put;        /* the game's thread's */
static SceUID wake = -1;
static int thread;          /* 0 not tried, 1 there, -1 refused */

static int work(SceSize size, void* arg)
{
    unsigned taken = 0;

    for (;;)
    {
        tVideoStreamBF* stream;
        tFilm* film;
        int shown;

        sceKernelWaitSema(wake, 1, NULL);
        stream = asked[taken++ % FILMS];
        film = (tFilm*)stream->film;
        shown = PC_VideoStreamSyncInto(stream, film->picture);
        __atomic_store_n(&film->state, shown ? FILM_PICTURE : FILM_NOTHING, __ATOMIC_RELEASE);
    }
    return 0;
}

static int b_Thread(void)
{
    if (!thread)
    {
        SceUID id = -1;

        thread = -1;
        wake = sceKernelCreateSema("films", 0, 0, FILMS, NULL);
        if (wake < 0)
            return 0;
        /* below the sound, the helpers and the drawing: a picture has a whole frame to be made */
        if (VIT_Core3())
            id = sceKernelCreateThread("films", work, 0x10000100 + 20, 128 * 1024, 0, 0xC0000, NULL);
        if (id < 0)
            id = sceKernelCreateThread("films", work, 0x10000100 + 20, 128 * 1024, 0, 0x40000, NULL);
        if (id >= 0 && sceKernelStartThread(id, 0, NULL) >= 0)
            thread = 1;
    }
    return thread > 0;
}

int FLM_b_Read(tVideoStreamBF* stream, void* to, int size)
{
    const tFilm* film = (const tFilm*)stream->film;

    if (!film || film->state != FILM_ASKED)
        return 0;
    if (FIO_i_ReadBigAt((long long)(unsigned int)stream->filePosInBF, to, size) != (size_t)size)
        DBG_OutputDebugString("FILMS lecture incomplete\n");
    return 1;
}

int FLM_i_Step(tVideoStreamBF* stream)
{
    const int bytes = 4 * stream->proceduralStructPtr->width * stream->proceduralStructPtr->height;
    tFilm* film = (tFilm*)stream->film;
    int state, shown = 0;

    if (!film)
    {
        /* the first picture is made on the spot, as ever: the texture must not begin black */
        if (!VIT_gi_Ab || !stream->video || BIG_gi_ReadMode == 2 || !FIO_b_BigByPosition() || !b_Thread())
            return -1;
        film = (tFilm*)MEM_p_Alloc(sizeof(tFilm));
        film->state = FILM_IDLE;
        film->bytes = bytes;
        film->picture = (uint32_t*)MEM_p_AllocAligned(bytes, 16);
        stream->film = film;
        return -1;
    }
    state = __atomic_load_n(&film->state, __ATOMIC_ACQUIRE);
#ifdef ETATS_VERIFIE
    {
        static unsigned steps, late, seen;

        late += state == FILM_ASKED; seen += state == FILM_PICTURE;
        if (++steps % 600 == 0)
            DBG_OutputDebugString("FILMS %u pas, %u images prises, %u pas encore pretes\n", steps, seen, late);
    }
#endif
    if (state == FILM_ASKED)
        return 0;
    if (state == FILM_PICTURE)
    {
        memcpy(stream->proceduralStructPtr->proceduralPicData, film->picture, film->bytes);
        shown = 1;
    }
    film->state = FILM_IDLE;
    if (!VIT_gi_Ab || !stream->video || BIG_gi_ReadMode == 2)
        return shown ? 1 : -1;
    if (!VID_b_Waiting(stream->video))
    {
        film->state = FILM_ASKED;
        asked[put++ % FILMS] = stream;
        sceKernelSignalSema(wake, 1);
    }
    return shown;
}

void FLM_Finish(tVideoStreamBF* stream)
{
    tFilm* film = (tFilm*)stream->film;

    if (!film)
        return;
    while (__atomic_load_n(&film->state, __ATOMIC_ACQUIRE) == FILM_ASKED)
        sceKernelDelayThread(100);
    film->state = FILM_IDLE;
}

void FLM_Free(tVideoStreamBF* stream)
{
    tFilm* film = (tFilm*)stream->film;

    if (!film)
        return;
    FLM_Finish(stream);
    MEM_FreeAlign(film->picture);
    MEM_Free(film);
    stream->film = NULL;
}
