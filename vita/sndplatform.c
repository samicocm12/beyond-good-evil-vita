/* The audio device and the voices over it. See sndplatform.h for what
   this has to replace and where the two models do not meet. */

#include <SDL3/SDL.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sndplatform.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#endif
#include "dbg.h"
#include "memory.h"

#ifdef SONS_VERIFIE
/* Check build: who holds which of this file's three locks, looked at by every read and seek. By the number of the
   thread: a variable of each thread's own counted the others' locks too in the emulator. Each lock is taken once at a
   time; a thread that slept on one owns it again when it goes on (SPL_GateWait), the others read nothing meanwhile. */
#include <psp2/kernel/threadmgr.h>
int SPL_gi_Starting;
tSplChecks SPL_gst_Checks;
static struct { void* lock; volatile int owner; } spl_owners[4];
static void SPL_l_Owner(void* lock, int owner)
{
    int i;

    for (i = 0; i < 3 && spl_owners[i].lock && spl_owners[i].lock != lock; i++)
        ;
    spl_owners[i].lock = lock;
    spl_owners[i].owner = owner;
}
static void SPL_l_Card(void)
{
    const int me = sceKernelGetThreadId();
    int i;

    for (i = 0; i < 4; i++)
        if (spl_owners[i].owner == me)
            __atomic_fetch_add(&SPL_gst_Checks.underLock, 1, __ATOMIC_RELAXED);
    if (SPL_gi_Starting == me)
        SPL_gst_Checks.byGame++;
}
#define SDL_LockMutex(m)   (SDL_LockMutex(m), SPL_l_Owner(m, sceKernelGetThreadId()))
#define SDL_UnlockMutex(m) (SPL_l_Owner(m, 0), SDL_UnlockMutex(m))
#define SPL_CARD() SPL_l_Card()
#else
#define SPL_CARD() ((void)0)
#endif

/* 48 kHz stereo, which is what the primary buffer was set to. Every
   voice's own rate is converted to it by the stream. */
#define SPL_RATE      48000
#define SPL_CHANNELS  2

/* A fed chunk, in frames of the voice's own rate. Short, because the
   pan does not reach audio that is already queued: at 48 kHz this is
   about 10 ms, and four of them may be queued, so a pan change is
   heard within about 40 ms. The engine moves a pan over tenths of a
   second at the fastest. */
#define SPL_CHUNK_FRAMES  480
#define SPL_QUEUE_CHUNKS  4

#ifdef __vita__
typedef tMixVoice tSplStream;       /* sndmix.c */
#else
typedef SDL_AudioStream tSplStream;
#endif

struct sSplVoice
{
    tSplStream* stream;
    /* The buffer the engine writes into. Shared with the voices this
       one was duplicated from, which is why it is counted. */
    uint8_t*  pcm;
    int*      pcmUsers;
    int       bytes;
    int       channels;
    int       freq;

    int       cursor;      /* byte offset the feeder has reached */
    int       playing;
    int       looping;
    /* Set when a one-shot has been fed to its end, so the cursor can
       go on reporting the end rather than wrapping. */
    int       drained;
    int       held;        /* playing, but its first samples are still being read */
    int       fed;         /* since it was last started: empty now is a hole in the sound */
#ifdef SONS_VERIFIE
    void*     expect;
    unsigned  expectNum, expectAt;
    int       expectStopped;
#endif

    int       attenuation; /* hundredths of a dB, 0 .. -10000 */
    int       pan;         /* hundredths of a dB, -10000 .. 10000 */

    struct sSplVoice* next;
};

static SDL_AudioDeviceID spl_device;
static SDL_AudioStream*  spl_voiceList;   /* unused: see spl_voices */
static tSplVoice*        spl_voices;
static SDL_Mutex*        spl_lock;
static int               spl_attenuation;
static int               spl_pan;

/* What waits, in bytes of 16-bit stereo; and none of it any more. */
#ifdef __vita__
#define SPL_SPEAKER_PRIORITY 66     /* the picture's thread has 64, its helpers 70 and more */
static int  SPL_l_Queued(tSplStream* stream) { return MIX_i_Waiting(stream) * 2 * SPL_CHANNELS; }
static void SPL_l_Forget(tSplStream* stream) { MIX_Clear(stream); }
#else
static int  SPL_l_Queued(tSplStream* stream) { return SDL_GetAudioStreamQueued(stream); }
static void SPL_l_Forget(tSplStream* stream) { SDL_ClearAudioStream(stream); }
#endif

/* Hundredths of a decibel to a linear gain. DirectSound's definition:
   0 is untouched and -10000 is silence. */
static float SPL_l_f_Gain(int hundredthsDb)
{
    if (hundredthsDb <= -10000)
        return 0.0f;
    if (hundredthsDb >= 0)
        return 1.0f;
    return (float)pow(10.0, (double)hundredthsDb / 2000.0);
}

/* A pan in hundredths of a decibel to the pair of channel gains it
   stands for. DirectSound attenuates one channel and leaves the
   other: positive pan takes the left channel down. */
static void SPL_l_PanGains(int pan, float* left, float* right)
{
    *left = pan > 0 ? SPL_l_f_Gain(-pan) : 1.0f;
    *right = pan < 0 ? SPL_l_f_Gain(pan) : 1.0f;
}

#ifdef __vita__
/* For the test aid that records the mix (vita/essai.c). */
unsigned SPL_u_Device(void)
{
    return spl_device;
}
#endif

#ifdef __vita__
/* On the Vita the voices are added by sndmix.c, not by streams of SDL's: the
   device has none, and asks for the whole block through its postmix call. */
int SPL_gi_LimitOff;                /* essai.txt, "son_brut": 1 cut flat, 2 the feeding thread no sooner than the others, 4 queues of 40 ms whatever the rate */
/* What the feeding thread was late for: voices found empty while they play, and
   its longest absence. A queue is worth 40 ms. */
static unsigned spl_dry, spl_away;

/* `count` samples of both channels. */
void SPL_Mix(float* data, int count, tMixLimit* told)
{
    static int first;

    if (!first)
    {
        /* A block has 21 ms to be ready, or the speaker crackles. SDL leaves its thread just before the
           game's, after every helper of the picture; it works for about a millisecond now, so before them. */
        const int r = sceKernelChangeThreadPriority(sceKernelGetThreadId(), SPL_SPEAKER_PRIORITY);

        first = 1;
        DBG_OutputDebugString("SON: fil du haut-parleur, priorite %d (%x)\n", SPL_SPEAKER_PRIORITY, r);
    }
    MIX_Add(data, count / 2);
    if (!(SPL_gi_LimitOff & 1))
        MIX_Limit(data, count / 2, told);
}

static void SDLCALL SPL_l_Mixed(void* user, const SDL_AudioSpec* spec, float* data, int bytes)
{
    static tMixLimit told = { 0, 0.0f, 1.0f };
    static Uint64 since;
    static unsigned worst, all, blocks;
    static int quiet;
    const Uint64 now = SDL_GetTicksNS();
    unsigned took;

    (void)user; (void)spec;
    FILS_gu_Lasts = (unsigned)((Uint64)(bytes / (SPL_CHANNELS * (int)sizeof(float))) * 1000000u / SPL_RATE);
    SPL_Mix(data, bytes / (int)sizeof(float), &told);
    took = (unsigned)((SDL_GetTicksNS() - now) / 1000);
    all += took;
    blocks++;
    if (took > worst)
        worst = took;
    if (!since)
        since = now;
    if (now - since >= 5000000000u)
    {
        const unsigned dry = __atomic_exchange_n(&spl_dry, 0, __ATOMIC_RELAXED);
        const unsigned away = __atomic_exchange_n(&spl_away, 0, __ATOMIC_RELAXED);
        const unsigned late = __atomic_exchange_n(&FILS_gu_Late, 0, __ATOMIC_RELAXED);
        const unsigned longest = __atomic_exchange_n(&FILS_gu_Longest, 0, __ATOMIC_RELAXED);
        unsigned wait;
        int most, holes;

        MIX_Told(&most, &holes, &wait);
        if (told.over || late || dry || holes || ++quiet >= 6)
        {
            DBG_OutputDebugString("SON: %u trous au haut-parleur (bloc pret en au plus %u us, melange %u us, en moyenne %u, dont %u a attendre en tout, %d voix), %d voix trop courtes, %u vides, sans alimentation au plus %u us, pointe %.2f, volume au plus bas %.2f\n",
                                  late, longest, worst, all / blocks, wait, most, holes, dry, away, told.peak, told.least);
            quiet = 0;
            if (holes)
            {
                unsigned hz, gap;

                MIX_ToldShort(&hz, &gap);
                DBG_OutputDebugString("SON: la voix trop courte : %u Hz, %u us entre les deux blocs\n", hz, gap);
            }
        }
        told.over = 0;
        told.peak = 0.0f;
        told.least = 1.0f;
        worst = all = blocks = 0;
        since = now;
    }
}

void SPL_MixedOn(void)
{
    if (!SDL_SetAudioPostmixCallback(spl_device, SPL_l_Mixed, NULL))
        DBG_OutputDebugString("SPL: no sound, the mix is not asked for (%s)\n", SDL_GetError());
}
#endif

int SPL_b_IsOpen(void)
{
    return spl_device != 0;
}

/* The audio subsystem and the default playback device, or 0 with the
   subsystem shut again. */
static int SPL_l_b_OpenDevice(void)
{
    SDL_AudioSpec spec;

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return 0;
    spec.format = SDL_AUDIO_S16;
    spec.channels = SPL_CHANNELS;
    spec.freq = SPL_RATE;
    spl_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!spl_device)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    return 1;
}

int SPL_b_Open(void)
{
    if (spl_device)
        return 1;
    /* Without a device the engine switches sound off, and with sound off
       its loaders skip the sound data in the binarized streams: every
       world with sounds is then read out of step, which ends in a decode
       error or an impossible allocation. A machine with no sound has to
       play silently instead, so SDL's dummy driver stands in -- it takes
       the samples and throws them away. The override priority wins over
       an SDL_AUDIO_DRIVER in the environment, which may be what failed. */
    if (!SPL_l_b_OpenDevice())
    {
        DBG_OutputDebugString("SPL: no audio device (%s); playing silently\n",
                              SDL_GetError());
        SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
        if (!SPL_l_b_OpenDevice())
        {
            DBG_OutputDebugString("SPL: not even the dummy audio driver opened (%s)\n",
                                  SDL_GetError());
            return 0;
        }
    }
    DBG_OutputDebugString("SPL: audio through %s\n", SDL_GetCurrentAudioDriver());
    spl_lock = SDL_CreateMutex();
    if (!spl_lock)
    {
        SDL_CloseAudioDevice(spl_device);
        spl_device = 0;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    spl_attenuation = 0;
    spl_pan = 0;
#ifdef __vita__
    if (!MIX_b_Open())
        DBG_OutputDebugString("SPL: no mixer\n");
    SPL_MixedOn();
#endif
    SDL_ResumeAudioDevice(spl_device);
    return 1;
}

void SPL_Close(void)
{
    if (!spl_device)
        return;
    /* The voices go first: each holds a stream bound to the device. */
    while (spl_voices)
        SPL_VoiceDestroy(spl_voices);
#ifdef __vita__
    SDL_SetAudioPostmixCallback(spl_device, NULL, NULL);
#endif
    SDL_CloseAudioDevice(spl_device);
#ifdef __vita__
    MIX_Close();
#endif
    spl_device = 0;
    if (spl_lock)
    {
        SDL_DestroyMutex(spl_lock);
        spl_lock = NULL;
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

int SPL_i_ChunkBytes(const tSplVoice* voice)
{
    if (!voice)
        return 0;
    return SPL_CHUNK_FRAMES * 2 * voice->channels;
}

#ifdef __vita__
/* A place in the mixer, borrowed while the voice plays. */
static tSplStream* SPL_l_StreamTake(int hz)
{
    tSplStream* stream = MIX_p_Take(hz);
    tSplVoice* voice;

    if (stream)
        return stream;
    /* none left: a voice that has finished has no use for its own,
       and gets another if it is ever played again */
    SDL_LockMutex(spl_lock);
    for (voice = spl_voices; voice; voice = voice->next)
        if (voice->stream && !voice->playing && SPL_l_Queued(voice->stream) <= 0)
        {
            MIX_Give(voice->stream);
            voice->stream = NULL;
            break;
        }
    SDL_UnlockMutex(spl_lock);
    return voice ? MIX_p_Take(hz) : NULL;
}
#endif

static float SPL_l_f_VoiceGain(const tSplVoice* voice);

/* A bound stream at the voice's rate, 0 if there is none to be had. */
static int SPL_l_b_StreamFor(tSplVoice* voice)
{
    /* Fed as stereo whatever the sound is, because the pan is applied
       on the way in and needs two channels to apply to. */
#ifdef __vita__
    /* at its own level before the feeding thread sees it: it is marked as playing already */
    tSplStream* const stream = SPL_l_StreamTake(voice->freq);

    if (stream)
        MIX_SetGain(stream, SPL_l_f_VoiceGain(voice));
    voice->stream = stream;
#else
    SDL_AudioSpec src, dst;
    SDL_AudioStream* stream;

    src.format = SDL_AUDIO_S16;
    src.channels = SPL_CHANNELS;
    src.freq = voice->freq;
    dst.format = SDL_AUDIO_S16;
    dst.channels = SPL_CHANNELS;
    dst.freq = SPL_RATE;
    stream = SDL_CreateAudioStream(&src, &dst);
    if (stream && !SDL_BindAudioStream(spl_device, stream))
    {
        SDL_DestroyAudioStream(stream);
        stream = NULL;
    }
    voice->stream = stream;
#endif
    return voice->stream != NULL;
}

/* A duplicate brings the samples it shares with it. It used to get a
   buffer of its own first, cleared from end to end and freed again
   untouched, every time a sound was played. */
static tSplVoice* SPL_l_VoiceMake(int channels, int freq, int bytes, uint8_t* pcm, int* pcmUsers)
{
    tSplVoice* voice;

    if (!spl_device || bytes <= 0 || (channels != 1 && channels != 2) || freq <= 0)
        return NULL;

    voice = (tSplVoice*)MEM_p_Calloc(1, sizeof(*voice), "a sound voice");
    if (!voice)
        return NULL;
    voice->pcm = pcm;
    voice->pcmUsers = pcmUsers;
    if (!pcm)
    {
        voice->pcm = (uint8_t*)MEM_p_Calloc(1, (size_t)bytes,
                                            "a sound voice's samples");
        voice->pcmUsers = (int*)MEM_p_Calloc(1, sizeof(int),
                                             "a sound voice's user count");
        if (!voice->pcm || !voice->pcmUsers)
        {
            free(voice->pcm);
            free(voice->pcmUsers);
            free(voice);
            return NULL;
        }
    }
    ++*voice->pcmUsers;
    voice->bytes = bytes;
    voice->channels = channels;
    voice->freq = freq;

#ifndef __vita__    /* there a voice gets its stream when it plays */
    if (!SPL_l_b_StreamFor(voice))
    {
        if (--*voice->pcmUsers == 0)
        {
            free(voice->pcm);
            free(voice->pcmUsers);
        }
        free(voice);
        return NULL;
    }
#endif

    SDL_LockMutex(spl_lock);
    voice->next = spl_voices;
    spl_voices = voice;
    SDL_UnlockMutex(spl_lock);
    return voice;
}

tSplVoice* SPL_p_VoiceCreate(int channels, int freq, int bytes)
{
    return SPL_l_VoiceMake(channels, freq, bytes, NULL, NULL);
}

tSplVoice* SPL_p_VoiceDuplicate(const tSplVoice* src)
{
    tSplVoice* voice;

    if (!src || !spl_device)
        return NULL;
    voice = SPL_l_VoiceMake(src->channels, src->freq, src->bytes,
                            src->pcm, src->pcmUsers);
    if (!voice)
        return NULL;

    /* The sound itself is shared; everything that says how it is being
       played is this voice's own and starts where a new voice starts. */
    voice->attenuation = src->attenuation;
    voice->pan = src->pan;
    return voice;
}

void SPL_VoiceDestroy(tSplVoice* voice)
{
    tSplVoice** link;

    if (!voice)
        return;
#ifdef SONS_VERIFIE
    SPL_VoiceExpect(voice, NULL, 0);
#endif
    SDL_LockMutex(spl_lock);
    for (link = &spl_voices; *link; link = &(*link)->next)
        if (*link == voice)
        {
            *link = voice->next;
            break;
        }
    SDL_UnlockMutex(spl_lock);

#ifdef __vita__
    if (voice->stream)
        MIX_Give(voice->stream);
#else
    if (voice->stream)
    {
        SDL_UnbindAudioStream(voice->stream);
        SDL_DestroyAudioStream(voice->stream);
    }
#endif
    if (voice->pcmUsers && --(*voice->pcmUsers) == 0)
    {
        free(voice->pcm);
        free(voice->pcmUsers);
    }
    free(voice);
}

int SPL_i_VoiceBytes(const tSplVoice* voice)
{
    return voice ? voice->bytes : 0;
}

int SPL_i_VoiceChannels(const tSplVoice* voice)
{
    return voice ? voice->channels : 0;
}

int SPL_b_VoiceWrite(tSplVoice* voice, int offset, const void* data, int bytes)
{
    int first;

    if (!voice || !data || bytes <= 0 || bytes > voice->bytes)
        return 0;
    offset %= voice->bytes;
    if (offset < 0)
        offset += voice->bytes;
    first = voice->bytes - offset;
    if (first > bytes)
        first = bytes;
    memcpy(voice->pcm + offset, data, (size_t)first);
    if (bytes > first)
        memcpy(voice->pcm, (const uint8_t*)data + first, (size_t)(bytes - first));
    return 1;
}

int SPL_b_VoiceSilence(tSplVoice* voice, int offset, int bytes)
{
    int first;

    if (!voice || bytes <= 0 || bytes > voice->bytes)
        return 0;
    offset %= voice->bytes;
    if (offset < 0)
        offset += voice->bytes;
    first = voice->bytes - offset;
    if (first > bytes)
        first = bytes;
    memset(voice->pcm + offset, 0, (size_t)first);
    if (bytes > first)
        memset(voice->pcm, 0, (size_t)(bytes - first));
    return 1;
}

/* The device's attenuation and the voice's add, which is what two
   attenuations in decibels do. */
static float SPL_l_f_VoiceGain(const tSplVoice* voice)
{
    const int total = voice->attenuation + spl_attenuation;

    return SPL_l_f_Gain(total < -10000 ? -10000 : total);
}

static void SPL_l_ApplyGain(tSplVoice* voice)
{
    if (!voice->stream)
        return;
#ifdef __vita__
    MIX_SetGain(voice->stream, SPL_l_f_VoiceGain(voice));
#else
    SDL_SetAudioStreamGain(voice->stream, SPL_l_f_VoiceGain(voice));
#endif
}

void SPL_VoicePlay(tSplVoice* voice, int loop)
{
    if (!voice)
        return;
    /* before the stream is looked for: a voice marked as playing keeps
       its own, see SPL_l_StreamTake */
#ifdef SONS_VERIFIE
    voice->expectStopped = 0;
#endif
    voice->looping = loop ? 1 : 0;
    voice->drained = 0;
    voice->playing = 1;
    voice->fed = 0;
#ifdef __vita__
    if (!voice->stream && !SPL_l_b_StreamFor(voice))
    {
        voice->playing = 0;
        return;
    }
#endif
    SPL_l_ApplyGain(voice);
}

void SPL_VoiceStop(tSplVoice* voice)
{
    if (!voice)
        return;
#ifdef SONS_VERIFIE
    /* sounds stopped before they were heard are none lost, if they were not given long */
    if (voice->expect && !voice->expectStopped)
        voice->expectStopped = (unsigned)(SDL_GetTicksNS() / 1000) - voice->expectAt < 300000 ? 1 : 2;
#endif
    voice->playing = 0;
    voice->looping = 0;
    voice->drained = 0;
    voice->cursor = 0;
    voice->fed = 0;
    if (voice->stream)
        SPL_l_Forget(voice->stream);
}

void SPL_VoiceHold(tSplVoice* voice, int held)
{
    /* Released after the samples: whoever sees the voice free sees them too. */
    if (voice)
        __atomic_store_n(&voice->held, held, __ATOMIC_RELEASE);
}

#ifdef SONS_VERIFIE
void SPL_VoiceExpect(tSplVoice* voice, const void* data, unsigned num)
{
    void* const copy = num ? malloc(SPL_CHECK_BYTES(voice->channels)) : NULL;

    if (copy)
        memcpy(copy, data, SPL_CHECK_BYTES(voice->channels));
    SDL_LockMutex(spl_lock);
    if (voice->expect)
    {
        if (voice->expectStopped == 1) SPL_gst_Checks.stopped++;
        else SPL_gst_Checks.lost++;
        free(voice->expect);
    }
    voice->expect = copy;
    voice->expectNum = num;
    voice->expectStopped = 0;
    voice->expectAt = (unsigned)(SDL_GetTicksNS() / 1000);
    if (copy)
        SPL_gst_Checks.expected++;
    SDL_UnlockMutex(spl_lock);
}

static void SPL_l_Heard(tSplVoice* voice)
{
    const unsigned late = (unsigned)(SDL_GetTicksNS() / 1000) - voice->expectAt;

    if (voice->cursor || memcmp(voice->pcm, voice->expect, SPL_CHECK_BYTES(voice->channels)))
    {
        SPL_gst_Checks.wrong++;
        SPL_gst_Checks.wrongNum = voice->expectNum;
        SPL_gst_Checks.wrongAt = voice->cursor;
    }
    free(voice->expect);
    voice->expect = NULL;
    SPL_gst_Checks.heard++;
    SPL_gst_Checks.lateSum += late;
    if (late > SPL_gst_Checks.lateMax)
        SPL_gst_Checks.lateMax = late;
}
#endif

void SPL_VoicePause(tSplVoice* voice)
{
    if (!voice)
        return;
    voice->playing = 0;
    /* What is already queued would otherwise go on being heard, and a
       pause is meant to be silent at once. The cursor stays where the
       device had got to, so resuming carries on from there. */
    voice->cursor = SPL_i_VoiceCursor(voice);
    voice->fed = 0;
    if (voice->stream)
        SPL_l_Forget(voice->stream);
}

int SPL_i_VoiceStatus(const tSplVoice* voice)
{
    int status = 0;

    if (!voice)
        return 0;
    /* Still playing while anything of it is queued: the device has not
       finished with it even once the feeder has. */
    if (voice->playing || (voice->stream && SPL_l_Queued(voice->stream) > 0))
        status |= SPL_PLAYING;
    if (voice->looping)
        status |= SPL_LOOPING;
    return status;
}

void SPL_VoiceSetCursor(tSplVoice* voice, int offset)
{
    if (!voice)
        return;
    offset %= voice->bytes;
    if (offset < 0)
        offset += voice->bytes;
    voice->cursor = offset;
    voice->drained = 0;
    /* Whatever was queued came from where the cursor used to be. */
    voice->fed = 0;
    if (voice->stream)
        SPL_l_Forget(voice->stream);
}

int SPL_i_VoiceCursor(const tSplVoice* voice)
{
    int queued, frame, behind;

    if (!voice)
        return 0;
    if (!voice->stream)
        return voice->cursor;
    /* The feeder's cursor runs ahead of what has been heard by exactly
       what is still queued. Queued bytes are in the stream's input
       format, which is stereo 16-bit at the voice's own rate. */
    queued = SPL_l_Queued(voice->stream);
    if (queued <= 0)
        return voice->cursor;
    frame = 2 * SPL_CHANNELS;
    behind = (queued / frame) * (2 * voice->channels);
    if (behind >= voice->bytes)
        behind %= voice->bytes;
    if (behind > voice->cursor)
        return voice->cursor + voice->bytes - behind;
    return voice->cursor - behind;
}

int SPL_i_VoiceQueued(const tSplVoice* voice)
{
    if (!voice || !voice->stream)
        return 0;
    return SPL_l_Queued(voice->stream);
}

int SPL_i_VoiceWriteCursor(const tSplVoice* voice)
{
    if (!voice)
        return 0;
    /* Where it is safe to write: the feeder has taken everything up to
       its own cursor, so that is the first byte nobody is holding. */
    return voice->cursor;
}

void SPL_VoiceSetAttenuation(tSplVoice* voice, int hundredthsDb)
{
    if (!voice)
        return;
    if (hundredthsDb > 0)
        hundredthsDb = 0;
    if (hundredthsDb < -10000)
        hundredthsDb = -10000;
    voice->attenuation = hundredthsDb;
    SPL_l_ApplyGain(voice);
}

int SPL_i_VoiceAttenuation(const tSplVoice* voice)
{
    return voice ? voice->attenuation : 0;
}

void SPL_VoiceSetPan(tSplVoice* voice, int hundredthsDb)
{
    if (!voice)
        return;
    if (hundredthsDb > 10000)
        hundredthsDb = 10000;
    if (hundredthsDb < -10000)
        hundredthsDb = -10000;
    voice->pan = hundredthsDb;
}

int SPL_i_VoicePan(const tSplVoice* voice)
{
    return voice ? voice->pan : 0;
}

void SPL_VoiceSetFrequency(tSplVoice* voice, int hz)
{
    if (!voice || hz <= 0)
        return;
    voice->freq = hz;
#ifdef __vita__
    if (voice->stream)
        MIX_SetRate(voice->stream, hz);
#else
    if (voice->stream)
    {
        /* The stream was made at the voice's original rate, so a new
           rate is that ratio rather than a new stream. */
        SDL_AudioSpec src, dst;
        if (SDL_GetAudioStreamFormat(voice->stream, &src, &dst))
            SDL_SetAudioStreamFrequencyRatio(voice->stream, (float)hz / (float)src.freq);
    }
#endif
}

int SPL_i_VoiceFrequency(const tSplVoice* voice)
{
    return voice ? voice->freq : 0;
}

void SPL_SetAttenuation(int hundredthsDb)
{
    tSplVoice* voice;

    if (hundredthsDb > 0)
        hundredthsDb = 0;
    if (hundredthsDb < -10000)
        hundredthsDb = -10000;
    spl_attenuation = hundredthsDb;
    SDL_LockMutex(spl_lock);
    for (voice = spl_voices; voice; voice = voice->next)
        SPL_l_ApplyGain(voice);
    SDL_UnlockMutex(spl_lock);
}

int SPL_i_Attenuation(void)
{
    return spl_attenuation;
}

void SPL_SetPan(int hundredthsDb)
{
    if (hundredthsDb > 10000)
        hundredthsDb = 10000;
    if (hundredthsDb < -10000)
        hundredthsDb = -10000;
    spl_pan = hundredthsDb;
}

int SPL_i_Pan(void)
{
    return spl_pan;
}

/* The chunks a voice keeps ahead: 50 ms of it at the least, for two blocks of the speaker's are 43 ms and can come one
   upon the other when the thread was late. Four were 40 ms at the device's rate.
   The game's own Doppler asks for up to 200000 Hz for a moment when the camera jumps: no queue is long enough for that,
   the log then tells of a voice too short. */
#define SPL_MOST_CHUNKS 10
static int SPL_l_i_Chunks(const tSplVoice* voice)
{
    const int each = SPL_CHUNK_FRAMES * 20;     /* frames a second that a chunk is 50 ms of */
    int chunks = (voice->freq + each - 1) / each;

#ifdef __vita__
    if (SPL_gi_LimitOff & 4)
        chunks = voice->freq > SPL_RATE ? chunks : SPL_QUEUE_CHUNKS;
#endif
    return chunks < SPL_QUEUE_CHUNKS ? SPL_QUEUE_CHUNKS : chunks > SPL_MOST_CHUNKS ? SPL_MOST_CHUNKS : chunks;
}

/* One voice's worth of feeding: take a chunk from the buffer, widen it
   to stereo, apply the pan, and hand it over. True if it was one short
   and there may be more to take. */
static int SPL_l_b_FeedVoice(tSplVoice* voice)
{
    int16_t out[SPL_CHUNK_FRAMES * SPL_CHANNELS];
    int frameBytes, chunk, queued, want, frames, i, taken;
    float left, right, deviceLeft, deviceRight;

    if (!voice->playing || !voice->stream || __atomic_load_n(&voice->held, __ATOMIC_ACQUIRE))
        return 0;
#ifdef SONS_VERIFIE
    if (voice->expect)
        SPL_l_Heard(voice);
#endif

    frameBytes = 2 * voice->channels;
    chunk = SPL_CHUNK_FRAMES * frameBytes;
    want = chunk * SPL_l_i_Chunks(voice);
    queued = SPL_l_Queued(voice->stream);
    /* Queued bytes are stereo; what is owed is measured in the voice's
       own frames, so compare in frames. */
    if (queued / (2 * SPL_CHANNELS) >= want / frameBytes)
        return 0;
#ifdef __vita__
    if (voice->fed && queued <= 0)
        __atomic_fetch_add(&spl_dry, 1, __ATOMIC_RELAXED);
#endif
    voice->fed = 1;

    SPL_l_PanGains(voice->pan, &left, &right);
    SPL_l_PanGains(spl_pan, &deviceLeft, &deviceRight);
    left *= deviceLeft;
    right *= deviceRight;

    frames = SPL_CHUNK_FRAMES;
    taken = 0;
    for (i = 0; i < frames; i++)
    {
        int16_t l, r;
        const int16_t* src;

        if (voice->cursor + frameBytes > voice->bytes)
        {
            /* The last frame of the buffer. A looping voice carries on
               from the top; a one-shot stops being fed. */
            voice->cursor = 0;
            if (!voice->looping)
            {
                voice->drained = 1;
                voice->playing = 0;
                break;
            }
        }
        src = (const int16_t*)(voice->pcm + voice->cursor);
        l = src[0];
        r = voice->channels == 2 ? src[1] : src[0];
        out[2 * i] = (int16_t)((float)l * left);
        out[2 * i + 1] = (int16_t)((float)r * right);
        voice->cursor += frameBytes;
        if (voice->cursor >= voice->bytes)
        {
            voice->cursor = 0;
            if (!voice->looping)
            {
                voice->drained = 1;
                voice->playing = 0;
                taken = i + 1;
                break;
            }
        }
        taken = i + 1;
    }
#ifdef __vita__
    MIX_i_Put(voice->stream, out, taken);
#else
    if (taken > 0)
        SDL_PutAudioStreamData(voice->stream, out,
                               taken * (int)(2 * SPL_CHANNELS));
#endif
    return voice->playing;
}

void SPL_Feed(void)
{
    tSplVoice* voice;

    if (!spl_device)
        return;
#ifdef __vita__
    {
        static Uint64 last;
        const Uint64 now = SDL_GetTicksNS();
        const unsigned away = last ? (unsigned)((now - last) / 1000) : 0;

        if (away > __atomic_load_n(&spl_away, __ATOMIC_RELAXED))
            __atomic_store_n(&spl_away, away, __ATOMIC_RELAXED);
        last = now;
    }
    {
        /* It works a little every 5 ms and voices go silent when it is 40 ms late:
           before the game and its helpers, that fill every core. */
        static int usual, as = -1;
        const int first = !(SPL_gi_LimitOff & 2);

        if (as < 0)
            usual = sceKernelGetThreadCurrentPriority();
        if (as != first)
        {
            const int r = sceKernelChangeThreadPriority(sceKernelGetThreadId(), first ? 80 : usual);
            DBG_OutputDebugString("SON: fil d'alimentation, priorite %d -> %d (%x)\n", usual, first ? 80 : usual, r);
        }
        as = first;
    }
#endif
    SDL_LockMutex(spl_lock);
    for (voice = spl_voices; voice; voice = voice->next)
    {
        /* All it is short of: one chunk at a time, a voice at the device's
           rate began with half a block of sound and half of nothing. */
        int turns = SPL_MOST_CHUNKS;

        while (turns-- && SPL_l_b_FeedVoice(voice))
            ;
#ifdef __vita__
        if (voice->stream)
            MIX_HandOver(voice->stream, voice->drained);
#endif
    }
    SDL_UnlockMutex(spl_lock);
}

int SPL_b_FeedWanted(void)
{
    tSplVoice* voice;
    int wanted = 0;

    if (!spl_device)
        return 0;
    SDL_LockMutex(spl_lock);
    for (voice = spl_voices; voice && !wanted; voice = voice->next)
    {
        int frameBytes, want;

        if (!voice->playing || !voice->stream || __atomic_load_n(&voice->held, __ATOMIC_ACQUIRE))
            continue;
        frameBytes = 2 * voice->channels;
        want = SPL_CHUNK_FRAMES * SPL_l_i_Chunks(voice);
        if (SPL_l_Queued(voice->stream) / (2 * SPL_CHANNELS) < want)
            wanted = 1;
        (void)frameBytes;
    }
    SDL_UnlockMutex(spl_lock);
    return wanted;
}

/* ------------------------------------------------------------------
   The sound thread and its mailbox. See the note in sndplatform.h.
   ------------------------------------------------------------------ */

struct sSplThread
{
    SDL_Thread* thread;
    int (*body)(void*);
    void* arg;
};

static SDL_Mutex*     spl_cmdLock;
static SDL_Condition* spl_cmdPosted;    /* a command is waiting */
static SDL_Condition* spl_cmdAnswered;  /* the thread has done it */
static int            spl_cmd = SPL_CMD_NONE;
static int            spl_cmdDone;

static int SPL_l_b_CmdOpen(void)
{
    if (spl_cmdLock)
        return 1;
    spl_cmdLock = SDL_CreateMutex();
    spl_cmdPosted = SDL_CreateCondition();
    spl_cmdAnswered = SDL_CreateCondition();
    if (spl_cmdLock && spl_cmdPosted && spl_cmdAnswered)
        return 1;
    if (spl_cmdAnswered) SDL_DestroyCondition(spl_cmdAnswered);
    if (spl_cmdPosted)   SDL_DestroyCondition(spl_cmdPosted);
    if (spl_cmdLock)     SDL_DestroyMutex(spl_cmdLock);
    spl_cmdAnswered = 0;
    spl_cmdPosted = 0;
    spl_cmdLock = 0;
    return 0;
}

static int SDLCALL SPL_l_i_ThreadBody(void* data)
{
    tSplThread* t = (tSplThread*)data;
    return t->body(t->arg);
}

tSplThread* SPL_p_ThreadStart(int (*body)(void*), void* arg, const char* name)
{
    tSplThread* t;

    if (!body || !SPL_l_b_CmdOpen())
        return 0;
    t = (tSplThread*)MEM_p_Calloc(1, sizeof(*t), "a sound thread");
    if (!t)
        return 0;
    t->body = body;
    t->arg = arg;
    t->thread = SDL_CreateThread(SPL_l_i_ThreadBody, name ? name : "sound", t);
    if (!t->thread)
    {
        free(t);
        return 0;
    }
    return t;
}

int SPL_b_ThreadWait(tSplThread* thread, int timeoutMs)
{
    int status = 0;

    if (!thread)
        return 1;
    /* SDL waits without a bound, and the engine's own bound is what
       stops a wedged thread holding the shutdown. A thread that has
       been told to exit answers long before this. */
    (void)timeoutMs;
    SDL_WaitThread(thread->thread, &status);
    free(thread);
    return 1;
}

int SPL_b_Command(int command, int timeoutMs)
{
    int answered;

    if (!SPL_l_b_CmdOpen())
        return 0;
    SDL_LockMutex(spl_cmdLock);
    spl_cmd = command;
    spl_cmdDone = 0;
    SDL_SignalCondition(spl_cmdPosted);
    /* Waited rather than slept on, so the answer is taken as soon as
       it is given; the bound is only there for a thread that never
       answers at all. */
    while (!spl_cmdDone)
    {
        if (!SDL_WaitConditionTimeout(spl_cmdAnswered, spl_cmdLock, timeoutMs))
            break;
    }
    answered = spl_cmdDone;
    SDL_UnlockMutex(spl_cmdLock);
    return answered;
}

int SPL_i_TakeCommand(int timeoutMs)
{
    int command;

    if (!SPL_l_b_CmdOpen())
        return SPL_CMD_ERROR;
    SDL_LockMutex(spl_cmdLock);
    if (spl_cmd == SPL_CMD_NONE)
        SDL_WaitConditionTimeout(spl_cmdPosted, spl_cmdLock, timeoutMs);
    command = spl_cmd;
    spl_cmd = SPL_CMD_NONE;
    SDL_UnlockMutex(spl_cmdLock);
    return command;
}

void SPL_CommandDone(void)
{
    if (!spl_cmdLock)
        return;
    SDL_LockMutex(spl_cmdLock);
    spl_cmdDone = 1;
    SDL_SignalCondition(spl_cmdAnswered);
    SDL_UnlockMutex(spl_cmdLock);
}

/* The lock with a bell. */
static SDL_Mutex*     spl_gate;
static SDL_Condition* spl_bell;

int SPL_b_GateOpen(void)
{
    if (!spl_gate)
        spl_gate = SDL_CreateMutex();
    if (!spl_bell)
        spl_bell = SDL_CreateCondition();
    return spl_gate && spl_bell;
}

void SPL_GateLock(void)   { SDL_LockMutex(spl_gate); }
void SPL_GateUnlock(void) { SDL_UnlockMutex(spl_gate); }
void SPL_GateWait(void)
{
    SDL_WaitCondition(spl_bell, spl_gate);
#ifdef SONS_VERIFIE
    SPL_l_Owner(spl_gate, sceKernelGetThreadId());
#endif
}
void SPL_GateRing(void)   { SDL_BroadcastCondition(spl_bell); }

/* ------------------------------------------------------------------
   The big file, read by the streaming sounds. See sndplatform.h.
   ------------------------------------------------------------------ */

#ifdef __vita__

/* The system's own calls: the C library's, which SDL is built on, stop
   at two gigabytes, and the big file is larger than that.

   The console lets go of the file with the card when it sleeps, and
   every track has its own open for the whole game: a read that fails
   opens it again, for up to two seconds, where it was. Once that has
   failed each read tries only once, so that the sounds' thread, which
   the game waits for, is not held each time. One thread at a time has
   a track's file (sndbackend.c). */
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>

struct sSplFile
{
    SceUID      fd;
    int         gone;       /* the last tries failed */
    unsigned    lost;       /* how many of SPL_LoseFiles it has had */
    long long   at;
    char        path[1];
};
static unsigned spl_lose;

/* Test aid (essai.txt, "perte"): what sleep would do, at each file's next read. */
void SPL_LoseFiles(void)
{
    __atomic_add_fetch(&spl_lose, 1, __ATOMIC_RELEASE);
}

tSplFile* SPL_p_FileOpen(const char* path)
{
    const SceUID fd = path ? sceIoOpen(path, SCE_O_RDONLY, 0) : -1;
    tSplFile* file;

    if (fd < 0)
        return SPL_FILE_NONE;
    if (!(file = malloc(sizeof(*file) + strlen(path))))
    {
        sceIoClose(fd);
        return SPL_FILE_NONE;
    }
    strcpy(file->path, path);
    file->fd = fd;
    file->gone = 0;
    file->lost = __atomic_load_n(&spl_lose, __ATOMIC_ACQUIRE);
    file->at = 0;
    return file;
}

int SPL_i_FileRead(tSplFile* file, void* dest, int bytes)
{
    const unsigned lose = __atomic_load_n(&spl_lose, __ATOMIC_ACQUIRE);
    int got, tries;

    if (!file || file == SPL_FILE_NONE || !dest || bytes <= 0)
        return 0;
    SPL_CARD();
    if (file->lost != lose)
    {
        file->lost = lose;
        sceIoClose(file->fd);
    }
    for (tries = 0; (got = sceIoPread(file->fd, dest, (SceSize)bytes, file->at)) < 0; tries++)
    {
        const SceUID fd = sceIoOpen(file->path, SCE_O_RDONLY, 0);

        if (fd >= 0)
        {
            DBG_OutputDebugString("SND: a sound's file lost (0x%08X), open again\n", (unsigned)got);
            sceIoClose(file->fd);
            file->fd = fd;
        }
        if (tries >= (file->gone ? 1 : 20))
        {
            file->gone = 1;
            return 0;
        }
        if (fd < 0)
            sceKernelDelayThread(100000);
    }
    file->gone = 0;
    file->at += got;
    return got;
}

int SPL_b_FileSeek(tSplFile* file, long long offset)
{
    if (!file || file == SPL_FILE_NONE || offset < 0)
        return 0;
    file->at = offset;
    return 1;
}

void SPL_FileClose(tSplFile* file)
{
    if (file && file != SPL_FILE_NONE)
    {
        sceIoClose(file->fd);
        free(file);
    }
}

#else

tSplFile* SPL_p_FileOpen(const char* path)
{
    SDL_IOStream* io;

    if (!path)
        return SPL_FILE_NONE;
    io = SDL_IOFromFile(path, "rb");
    return io ? (tSplFile*)io : SPL_FILE_NONE;
}

int SPL_i_FileRead(tSplFile* file, void* dest, int bytes)
{
    if (!file || file == SPL_FILE_NONE || !dest || bytes <= 0)
        return 0;
    return (int)SDL_ReadIO((SDL_IOStream*)file, dest, (size_t)bytes);
}

int SPL_b_FileSeek(tSplFile* file, long long offset)
{
    if (!file || file == SPL_FILE_NONE)
        return 0;
    return SDL_SeekIO((SDL_IOStream*)file, (Sint64)offset, SDL_IO_SEEK_SET) >= 0;
}

void SPL_FileClose(tSplFile* file)
{
    if (file && file != SPL_FILE_NONE)
        SDL_CloseIO((SDL_IOStream*)file);
}

#endif
