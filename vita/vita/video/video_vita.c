/* Movies on the Vita: the engine's own ../../video.c on an FFmpeg that knows Bink only (ffmpeg.sh), with some parts
   replaced. Built in place of vita/video_vide.c.

   - Files are opened next to the big file and read through a callback: FFmpeg takes "ux0:" for a protocol name.
   - A Bink header says everything, so nothing is decoded in advance. The engine closes and opens a video texture again
     each time it loops, and seven of the thirteen in the big file last one frame: those are shown once and kept.
   - The picture after the one in hand is decoded meanwhile on another core. Reading stays on the caller's thread: the
     big file has one position, which the game shares.
   - The conversion to 32 bits is done here with NEON; every movie of the game is yuv420p, and libswscale
     stays for anything else. */
#include "../../video.h"
#include "../../datapath.h"

#include <libavformat/avformat.h>
_Static_assert(sizeof(enum AVMediaType) == sizeof(int), "compile this file with -fno-short-enums, as ffmpeg.sh does");
#include <stdio.h>
#include <string.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

/* ------------------------------------------------------------------------------------------------- the other core */

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
typedef SceUID tVidSem;
static int  VID_l_b_SemInit(tVidSem* s) { *s = sceKernelCreateSema("movie", 0, 0, 1, NULL); return *s >= 0; }
static void VID_l_SemFree(tVidSem* s) { sceKernelDeleteSema(*s); }
static void VID_l_Signal(tVidSem* s) { sceKernelSignalSema(*s, 1); }
static void VID_l_Wait(tVidSem* s) { sceKernelWaitSema(*s, 1, NULL); }
#else
#include <pthread.h>
#include <semaphore.h>
typedef sem_t tVidSem;
static int  VID_l_b_SemInit(tVidSem* s) { return sem_init(s, 0, 0) == 0; }
static void VID_l_SemFree(tVidSem* s) { sem_destroy(s); }
static void VID_l_Signal(tVidSem* s) { sem_post(s); }
static void VID_l_Wait(tVidSem* s) { sem_wait(s); }
#endif

/* Follows each tVideoStream in memory. The picture decoder belongs to the thread from "go" to "done", and to the
   caller the rest of the time. */
typedef struct sVideoAhead
{
    tVidSem   go, done;
    int       running;     /* there is a thread; without one the decoding is done in place */
    int       posted;      /* a packet was handed over and its result not taken yet */
    int       flushed;     /* the file is over and the decoder was told */
    int       quit;
    int       result;      /* avcodec_receive_frame's */
    AVPacket* packet;
    AVFrame*  picture;
#ifdef __vita__
    SceUID    thread;
#else
    pthread_t thread;
#endif
} tVideoAhead;

static int VID_l_i_StreamInfo(AVFormatContext* format, AVDictionary** options)
{
    if (format->iformat && !strcmp(format->iformat->name, "bink"))
        return 0;
    return avformat_find_stream_info(format, options);
}

#define avformat_find_stream_info VID_l_i_StreamInfo
#define VID_pst_OpenFile          VID_l_pst_OpenPath
#define VID_Close                 VID_l_Close
#define VID_CopyToBuffer          VID_l_CopyScaled
#define VID_b_DecodeFrame         VID_l_b_DecodeInPlace
#define VID_NextFrame             VID_l_NextFrame
#define VID_b_Waiting             VID_l_b_Waiting
#define VID_pst_OpenReader        VID_l_pst_OpenReader
/* video.c allocates one thing this way, the stream: room for what follows it. */
#define av_mallocz(size)          (av_mallocz)((size) + sizeof(tVideoAhead) + 16)
void VID_l_Close(tVideoStream* video);
#include "../../video.c"
#undef avformat_find_stream_info
#undef VID_pst_OpenFile
#undef VID_Close
#undef VID_CopyToBuffer
#undef VID_b_DecodeFrame
#undef VID_NextFrame
#undef VID_b_Waiting
#undef VID_pst_OpenReader
#undef av_mallocz

/* ---------------------------------------------------------------------------------------------- one picture ahead */

static tVideoAhead* VID_l_p_Ahead(const tVideoStream* video)
{
    return (tVideoAhead*)(((uintptr_t)(video + 1) + 15) & ~(uintptr_t)15);
}

static void VID_l_DecodePosted(tVideoStream* video, tVideoAhead* ahead)
{
    avcodec_send_packet(video->videoDec, ahead->flushed ? NULL : ahead->packet);
    av_packet_unref(ahead->packet);
    ahead->result = avcodec_receive_frame(video->videoDec, ahead->picture);
}

#ifdef __vita__
static int VID_l_Thread(SceSize size, void* argument)
{
    tVideoStream* video = *(tVideoStream**)argument;
#else
static void* VID_l_Thread(void* argument)
{
    tVideoStream* video = (tVideoStream*)argument;
#endif
    tVideoAhead* ahead = VID_l_p_Ahead(video);

    for (;;)
    {
        VID_l_Wait(&ahead->go);
        if (ahead->quit)
            return 0;
        VID_l_DecodePosted(video, ahead);
        VID_l_Signal(&ahead->done);
    }
}

static int VID_l_b_StartAhead(tVideoStream* video)
{
    tVideoAhead* ahead = VID_l_p_Ahead(video);

    ahead->packet = av_packet_alloc();
    ahead->picture = av_frame_alloc();
    if (!ahead->packet || !ahead->picture)
        return 0;
    if (!VID_l_b_SemInit(&ahead->go))
        return 1;
    if (!VID_l_b_SemInit(&ahead->done))
    {
        VID_l_SemFree(&ahead->go);
        return 1;
    }
#ifdef __vita__
    /* Core 2, which only mixes sound, and below the threads that do. */
    ahead->thread = sceKernelCreateThread("movie", VID_l_Thread, 0x10000100 + 20, 128 * 1024, 0,
                                          SCE_KERNEL_CPU_MASK_USER_2, NULL);
    ahead->running = ahead->thread >= 0 && sceKernelStartThread(ahead->thread, sizeof(video), &video) >= 0;
    if (!ahead->running && ahead->thread >= 0)
        sceKernelDeleteThread(ahead->thread);
#else
    ahead->running = pthread_create(&ahead->thread, NULL, VID_l_Thread, video) == 0;
#endif
    if (!ahead->running)
    {
        VID_l_SemFree(&ahead->go);
        VID_l_SemFree(&ahead->done);
    }
    return 1;
}

static void VID_l_StopAhead(tVideoStream* video)
{
    tVideoAhead* ahead = VID_l_p_Ahead(video);

    if (ahead->running)
    {
        if (ahead->posted)
            VID_l_Wait(&ahead->done);
        ahead->quit = 1;
        VID_l_Signal(&ahead->go);
#ifdef __vita__
        sceKernelWaitThreadEnd(ahead->thread, NULL, NULL);
        sceKernelDeleteThread(ahead->thread);
#else
        pthread_join(ahead->thread, NULL);
#endif
        VID_l_SemFree(&ahead->go);
        VID_l_SemFree(&ahead->done);
        ahead->running = 0;
    }
    av_packet_free(&ahead->packet);
    av_frame_free(&ahead->picture);
}

/* Reads up to the next picture's packet, decoding the sound met on the way, and hands it over. */
static void VID_l_Post(tVideoStream* video)
{
    tVideoAhead* ahead = VID_l_p_Ahead(video);

    if (ahead->posted || ahead->flushed)
        return;
    for (;;)
    {
        if (av_read_frame(video->format, ahead->packet) < 0)
        {
            ahead->flushed = 1;
            break;
        }
        if (ahead->packet->stream_index == video->videoIdx)
            break;
        if (ahead->packet->stream_index == video->soundIdx && video->pcm
            && avcodec_send_packet(video->soundDec, ahead->packet) == 0)
        {
            while (avcodec_receive_frame(video->soundDec, video->scratch) == 0)
            {
                VID_DrainSound(video, video->scratch);
                av_frame_unref(video->scratch);
            }
        }
        av_packet_unref(ahead->packet);
    }
    ahead->posted = 1;
    if (ahead->running)
        VID_l_Signal(&ahead->go);
}

int VID_b_DecodeFrame(tVideoStream* video)
{
    tVideoAhead* ahead;

    if (!video || video->ended)
        return 0;
    if (video->haveFrame)
        return 1;
    ahead = VID_l_p_Ahead(video);
    for (;;)
    {
        VID_l_Post(video);
        if (!ahead->posted)
            break;
        if (ahead->running)
            VID_l_Wait(&ahead->done);
        else
            VID_l_DecodePosted(video, ahead);
        ahead->posted = 0;
        if (ahead->result == 0)
        {
            av_frame_unref(video->frame);
            av_frame_move_ref(video->frame, ahead->picture);
            video->haveFrame = 1;
            if (!video->wallStart)
                video->wallStart = VID_l_Now();
            return 1;
        }
        if (ahead->result != AVERROR(EAGAIN))
            break;
    }
    video->ended = 1;
    return 0;
}

void VID_NextFrame(tVideoStream* video)
{
    if (!video || !video->haveFrame)
        return;
    VID_l_NextFrame(video);
    if (VID_l_p_Ahead(video)->running)
        VID_l_Post(video);
}

int VID_b_Waiting(tVideoStream* video)
{
    /* A texture of one picture has nothing more to show; its end would only have it opened again, twelve times a
       second. */
    if (video && video->frameNum == 1 && video->soundIdx < 0 && video->format->streams[video->videoIdx]->duration == 1)
        return 1;
    return VID_l_b_Waiting(video);
}

tVideoStream* VID_pst_OpenReader(tVideoReadFunc read, void* user, int wantSound)
{
    tVideoStream* video = VID_l_pst_OpenReader(read, user, wantSound);

    if (video && !VID_l_b_StartAhead(video))
    {
        VID_Close(video);
        return NULL;
    }
    return video;
}

/* ------------------------------------------------------------------------------------------------------------ files */

static int VID_l_i_ReadFile(void* user, uint8_t* buf, int size)
{
    size_t got = fread(buf, 1, (size_t)size, (FILE*)user);

    return got || !ferror((FILE*)user) ? (int)got : -1;
}

tVideoStream* VID_pst_OpenFile(const char* path, int wantSound)
{
    char          whole[512];
    tVideoStream* video;
    FILE*         file;

    if (!path || !path[0] || !DPT_b_ExePath(path, whole, sizeof(whole)))
        return NULL;
    file = fopen(whole, "rb");
    if (!file)
        return NULL;
    video = VID_pst_OpenReader(VID_l_i_ReadFile, file, wantSound);
    if (!video)
        fclose(file);
    return video;
}

void VID_Close(tVideoStream* video)
{
    FILE* file;

    if (!video)
        return;
    file = video->read == VID_l_i_ReadFile ? (FILE*)video->readUser : NULL;
    VID_l_StopAhead(video);
    VID_l_Close(video);
    if (file)
        fclose(file);
}

/* ------------------------------------------------------------------------------------------------------- conversion */

/* BT.601, 16-235, as libswscale does by default: six fractional bits, one chroma sample for four pixels. */
enum { VID_Y = 18997, VID_BIAS = 1160, VID_RV = 102, VID_GU = 25, VID_GV = 52, VID_BU = 129 };

static inline uint8_t VID_l_Clamp(int v) { v = (v + 32) >> 6; return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void VID_l_Row(uint32_t* out, const uint8_t* y, const uint8_t* u, const uint8_t* v, int width)
{
    int x = 0;

#ifdef __ARM_NEON
    const uint16x4_t gain = vdup_n_u16(VID_Y);
    const int16x8_t  bias = vdupq_n_s16(VID_BIAS), half = vdupq_n_s16(128);
    uint8x8x4_t      px;

    px.val[3] = vdup_n_u8(255);
    for (; x + 16 <= width; x += 16)
    {
        const uint8x16_t luma = vld1q_u8(y + x);
        const int16x8_t  cu = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(u + x / 2))), half);
        const int16x8_t  cv = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(v + x / 2))), half);
        const int16x8_t  r = vmulq_n_s16(cv, VID_RV), b = vmulq_n_s16(cu, VID_BU);
        const int16x8_t  g = vmlaq_n_s16(vmulq_n_s16(cu, VID_GU), cv, VID_GV);
        const int16x8x2_t rr = vzipq_s16(r, r), gg = vzipq_s16(g, g), bb = vzipq_s16(b, b);
        const uint8x8_t  part[2] = { vget_low_u8(luma), vget_high_u8(luma) };
        int              i;

        __builtin_prefetch(y + x + 64);
        for (i = 0; i < 2; ++i)
        {
            const uint8x8x2_t twice = vzip_u8(part[i], part[i]);                         /* y * 257 */
            const uint16x4_t  lo = vshrn_n_u32(vmull_u16(vreinterpret_u16_u8(twice.val[0]), gain), 16);
            const uint16x4_t  hi = vshrn_n_u32(vmull_u16(vreinterpret_u16_u8(twice.val[1]), gain), 16);
            const int16x8_t   l = vsubq_s16(vreinterpretq_s16_u16(vcombine_u16(lo, hi)), bias);

            px.val[0] = vqrshrun_n_s16(vqaddq_s16(l, bb.val[i]), 6);
            px.val[1] = vqrshrun_n_s16(vqsubq_s16(l, gg.val[i]), 6);
            px.val[2] = vqrshrun_n_s16(vqaddq_s16(l, rr.val[i]), 6);
            vst4_u8((uint8_t*)(out + x + 8 * i), px);
        }
    }
#endif
    for (; x < width; ++x)
    {
        const int l = (int)((uint32_t)y[x] * 257u * VID_Y >> 16) - VID_BIAS, cu = u[x / 2] - 128, cv = v[x / 2] - 128;

        out[x] = 0xFF000000u | (uint32_t)VID_l_Clamp(l + VID_RV * cv) << 16
               | (uint32_t)VID_l_Clamp(l - VID_GU * cu - VID_GV * cv) << 8 | VID_l_Clamp(l + VID_BU * cu);
    }
}

void VID_CopyToBuffer(tVideoStream* video, void* dest, int pitch, int destHeight, int withAlpha)
{
    const AVFrame* f;
    int            rows, row;

    if (!video || !video->haveFrame || !dest || pitch <= 0)
        return;
    f = video->frame;
    if (f->format != AV_PIX_FMT_YUV420P)
    {
        VID_l_CopyScaled(video, dest, pitch, destHeight, withAlpha);
        return;
    }
    rows = destHeight > 0 && destHeight < video->height ? destHeight : video->height;
    for (row = 0; row < rows; ++row)
        VID_l_Row((uint32_t*)((uint8_t*)dest + (size_t)row * pitch), f->data[0] + row * f->linesize[0],
                  f->data[1] + (row >> 1) * f->linesize[1], f->data[2] + (row >> 1) * f->linesize[2],
                  video->width < pitch / 4 ? video->width : pitch / 4);
}
