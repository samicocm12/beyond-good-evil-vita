/* The voices, brought to 48 kHz and added.

   SDL's streams did this, for a third of a core with a few voices and more with each: its thread was then late with the
   21 ms block, which is heard as a crackle all along. Here a voice is a short queue of stereo frames and a place in it;
   what is heard at a place is made from the eight frames around it (a windowed sine cardinal). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef MIX_PC
#include <pthread.h>
typedef pthread_mutex_t tMixLock;
#define LOCK_MAKE(l) (!pthread_mutex_init(l, NULL))
#define LOCK_DROP(l) pthread_mutex_destroy(l)
#define LOCK(l)      pthread_mutex_lock(l)
#define UNLOCK(l)    pthread_mutex_unlock(l)
#define TRY(l)       (!pthread_mutex_trylock(l))
#define NOW()        0u
#else
#include <SDL3/SDL.h>
typedef SDL_Mutex* tMixLock;
#define LOCK_MAKE(l) ((*(l) = SDL_CreateMutex()) != NULL)
#define LOCK_DROP(l) SDL_DestroyMutex(*(l))
#define LOCK(l)      SDL_LockMutex(*(l))
#define UNLOCK(l)    SDL_UnlockMutex(*(l))
#define TRY(l)       SDL_TryLockMutex(*(l))
#define NOW()        ((unsigned)(SDL_GetTicksNS() / 1000))
#endif
#if defined(__ARM_NEON) && !defined(MIX_PLAIN)
#include <arm_neon.h>
#define MIX_NEON
#endif

#include "sndmix.h"

#define RATE   48000
#define TAPS   8
#define BEFORE 3            /* frames before the one at the place */
#define AFTER  4
#define PHASES 64

struct sMixVoice
{
    tMixLock lock;
    int      used;
    int16_t* frames;        /* from `start`: the frames that wait, then AFTER of silence; before it, BEFORE already heard */
    int      start;         /* moves on as they are heard; only MIX_i_Put brings them back to the top */
    int      count;         /* that wait; read without the lock to pass the silent ones */
    int      coming;        /* after those, put in and not yet handed over */
    uint32_t part;          /* of a frame, already heard of the first that waits: 0..65535 */
    uint32_t step;          /* frames of the voice for one of the speaker's, in 65536ths */
    float    gain, was;     /* asked for, and where the last block ended */
    int      fresh;         /* nothing of it was heard yet: no slide to its gain */
    int      last;
};

static tMixVoice mix_voices[MIX_VOICES];
static tMixLock  mix_lock;                              /* `used` */
static int       mix_open, mix_most, mix_holes;
static int16_t   mix_sinc[PHASES + 1][TAPS];             /* in 32767ths: each row adds up to one */
static unsigned  mix_shortHz, mix_shortGap;             /* the last voice that ran out: its rate, and the us between the two blocks */
static unsigned  mix_wait;                              /* us spent at the voices' locks */

int MIX_b_Open(void)
{
    int i, k;

    if (mix_open)
        return 1;
    for (i = 0; i <= PHASES; i++)
    {
        double sum = 0.0, t[TAPS];

        for (k = 0; k < TAPS; k++)
        {
            const double x = k - BEFORE - (double)i / PHASES, pi = 3.14159265358979;
            const double w = x / (TAPS / 2.0);
            const double window = fabs(w) >= 1.0 ? 0.0 : 0.42 + 0.5 * cos(pi * w) + 0.08 * cos(2.0 * pi * w);

            t[k] = (fabs(x) < 1e-9 ? 1.0 : sin(pi * x) / (pi * x)) * window;
            sum += t[k];
        }
        {
            int all = 32767, top = 0;

            for (k = 0; k < TAPS; k++)
            {
                all -= mix_sinc[i][k] = (int16_t)lrint(t[k] / sum * 32767.0);
                if (mix_sinc[i][k] > mix_sinc[i][top])
                    top = k;
            }
            mix_sinc[i][top] += (int16_t)all;           /* what the rounding left */
        }
    }
    memset(mix_voices, 0, sizeof(mix_voices));
    if (!LOCK_MAKE(&mix_lock))
        return 0;
    for (i = 0; i < MIX_VOICES; i++)
        if (!LOCK_MAKE(&mix_voices[i].lock))
        {
            while (i--)
                LOCK_DROP(&mix_voices[i].lock);
            LOCK_DROP(&mix_lock);
            return 0;
        }
    mix_open = 1;
    return 1;
}

/* Nobody plays nor mixes any more. */
void MIX_Close(void)
{
    int i;

    if (!mix_open)
        return;
    mix_open = 0;
    for (i = 0; i < MIX_VOICES; i++)
    {
        LOCK_DROP(&mix_voices[i].lock);
        free(mix_voices[i].frames);
        mix_voices[i].frames = NULL;
    }
    LOCK_DROP(&mix_lock);
}

static void MIX_l_Empty(tMixVoice* v)
{
    /* Where the next frames go does not move: MIX_i_Put may be writing there. */
    v->start += v->count + v->coming;
    v->coming = 0;
    __atomic_store_n(&v->count, 0, __ATOMIC_RELAXED);
    v->part = 0;
    v->fresh = 1;
    v->last = 0;
    memset(v->frames + 2 * (v->start - BEFORE), 0, BEFORE * 2 * sizeof(int16_t));
}

tMixVoice* MIX_p_Take(int hz)
{
    tMixVoice* v = NULL;
    int i;

    if (!mix_open)
        return NULL;
    LOCK(&mix_lock);
    for (i = 0; i < MIX_VOICES && !v; i++)
        if (!mix_voices[i].used)
        {
            v = &mix_voices[i];
            v->used = 1;
        }
    UNLOCK(&mix_lock);
    if (!v)
        return NULL;
    if (!v->frames && !(v->frames = (int16_t*)malloc((BEFORE + MIX_ROOM + AFTER) * 2 * sizeof(int16_t))))
    {
        MIX_Give(v);
        return NULL;
    }
    if (!v->start)
        v->start = BEFORE;
    LOCK(&v->lock);
    MIX_l_Empty(v);
    v->gain = v->was = 1.0f;
    UNLOCK(&v->lock);
    MIX_SetRate(v, hz);
    return v;
}

void MIX_Give(tMixVoice* v)
{
    if (v->frames)
        MIX_Clear(v);
    LOCK(&mix_lock);
    v->used = 0;
    UNLOCK(&mix_lock);
}

/* One thread at a time. The frames are written before the lock is taken, so that the audio thread never waits for more
   than a few instructions; it can read them early as what follows its last ones, which they are. */
int MIX_i_Put(tMixVoice* v, const int16_t* frames, int count)
{
    int16_t* to;
    int there;

    LOCK(&v->lock);
    there = v->count + v->coming;
    if (count > MIX_ROOM - there)
        count = MIX_ROOM - there;
    if (count <= 0)
    {
        UNLOCK(&v->lock);
        return 0;
    }
    if (v->start + there + count > BEFORE + MIX_ROOM)
    {
        memmove(v->frames, v->frames + 2 * (v->start - BEFORE), (BEFORE + there) * 2 * sizeof(int16_t));
        v->start = BEFORE;
    }
    to = v->frames + 2 * (v->start + there);            /* the audio thread and MIX_Clear leave this sum as it is */
    UNLOCK(&v->lock);
    memcpy(to, frames, count * 2 * sizeof(int16_t));
    memset(to + 2 * count, 0, AFTER * 2 * sizeof(int16_t));
    LOCK(&v->lock);
    __atomic_store_n(&v->coming, v->coming + count, __ATOMIC_RELEASE);
    UNLOCK(&v->lock);
    return count;
}

/* All that was put in at once: a block that fell between two chunks began a sound with 10 ms of it, then a hole. */
void MIX_HandOver(tMixVoice* v, int last)
{
    if (v->last == last && !__atomic_load_n(&v->coming, __ATOMIC_RELAXED))
        return;
    LOCK(&v->lock);
    v->last = last;
    __atomic_store_n(&v->count, v->count + v->coming, __ATOMIC_RELEASE);
    __atomic_store_n(&v->coming, 0, __ATOMIC_RELEASE);
    UNLOCK(&v->lock);
}

int MIX_i_Waiting(tMixVoice* v)
{
    /* The game asks too, and must not hold the audio thread up: no lock. In this order a sound being handed over can
       count twice, never for nothing. */
    const int coming = __atomic_load_n(&v->coming, __ATOMIC_ACQUIRE);

    return coming + __atomic_load_n(&v->count, __ATOMIC_ACQUIRE);
}

void MIX_Clear(tMixVoice* v)
{
    LOCK(&v->lock);
    MIX_l_Empty(v);
    UNLOCK(&v->lock);
}

void MIX_SetGain(tMixVoice* v, float gain)
{
    __atomic_store(&v->gain, &gain, __ATOMIC_RELAXED);
}

void MIX_SetRate(tMixVoice* v, int hz)
{
    uint32_t step = (uint32_t)(((uint64_t)(hz > 0 ? hz : RATE) << 16) / RATE);

    if (step > 16 << 16)
        step = 16 << 16;
    __atomic_store_n(&v->step, step ? step : 1, __ATOMIC_RELAXED);
}

void MIX_ToldShort(unsigned* hz, unsigned* gap)
{
    *hz = mix_shortHz;
    *gap = mix_shortGap;
}

void MIX_Told(int* most, int* holes, unsigned* wait)
{
    *wait = __atomic_exchange_n(&mix_wait, 0, __ATOMIC_RELAXED);
    *most = __atomic_exchange_n(&mix_most, 0, __ATOMIC_RELAXED);
    *holes = __atomic_exchange_n(&mix_holes, 0, __ATOMIC_RELAXED);
}

/* Both channels at the place `at`, in 32767ths of the frames' own scale. */
#ifdef MIX_NEON
static inline __attribute__((always_inline)) int32x2_t MIX_l_Heard(const int16_t* from, uint32_t at)
{
    const int16x8x2_t s = vld2q_s16(from + 2 * ((int)(at >> 16) - BEFORE));
    const int16_t* const a = mix_sinc[(at & 65535) >> 10];
    const int16x8_t a0 = vld1q_s16(a);
    const int16x8_t c = vaddq_s16(a0, vqrdmulhq_n_s16(vsubq_s16(vld1q_s16(a + TAPS), a0), (int16_t)((at & 1023) << 5)));
    const int32x4_t l = vmlal_s16(vmull_s16(vget_low_s16(s.val[0]), vget_low_s16(c)), vget_high_s16(s.val[0]), vget_high_s16(c));
    const int32x4_t r = vmlal_s16(vmull_s16(vget_low_s16(s.val[1]), vget_low_s16(c)), vget_high_s16(s.val[1]), vget_high_s16(c));

    return vpadd_s32(vadd_s32(vget_low_s32(l), vget_high_s32(l)), vadd_s32(vget_low_s32(r), vget_high_s32(r)));
}
#else
static void MIX_l_Heard(const int16_t* from, uint32_t at, int32_t* both)
{
    const int16_t* const s = from + 2 * ((int)(at >> 16) - BEFORE);
    const int16_t* const a = mix_sinc[(at & 65535) >> 10];
    int k;

    both[0] = both[1] = 0;
    for (k = 0; k < TAPS; k++)
    {
        const int32_t c = a[k] + ((2 * (a[k + TAPS] - a[k]) * (int32_t)((at & 1023) << 5) + 32768) >> 16);

        both[0] += c * s[2 * k];
        both[1] += c * s[2 * k + 1];
    }
}
#endif

/* `n` frames, all of them inside what waits. `from` is the frame at place nought. */
static void MIX_l_Run(float* out, int n, const int16_t* from, uint32_t at, uint32_t step, float gain, float slide)
{
    int i;

    if (step == 65536 && !(at & 65535))
    {
        from += 2 * (at >> 16);
        gain /= 32768.0f;
        slide /= 32768.0f;
#ifdef MIX_NEON
        {
            const float first[4] = { gain, gain, gain + slide, gain + slide };
            float32x4_t g = vld1q_f32(first);
            const float32x4_t more = vdupq_n_f32(2.0f * slide);

            for (i = 0; i + 2 <= n; i += 2, from += 4, out += 4)
            {
                vst1q_f32(out, vmlaq_f32(vld1q_f32(out), vcvtq_f32_s32(vmovl_s16(vld1_s16(from))), g));
                g = vaddq_f32(g, more);
            }
            gain += slide * (float)i;
        }
#else
        i = 0;
#endif
        for (; i < n; i++, from += 2, out += 2, gain += slide)
        {
            out[0] += (float)from[0] * gain;
            out[1] += (float)from[1] * gain;
        }
        return;
    }
    /* Whole numbers: the frames have 16 bits, and so have the sines; the error is 90 dB under the voice. */
    gain /= 32767.0f * 32768.0f;
    slide /= 32767.0f * 32768.0f;
#ifdef MIX_NEON
    {
        const float first[4] = { gain, gain, gain + slide, gain + slide };
        const float32x4_t two = vdupq_n_f32(2.0f * slide), four = vdupq_n_f32(4.0f * slide);
        float32x4_t g0 = vld1q_f32(first), g1 = vaddq_f32(g0, two);

        /* four at a time: each has the others' work to fill its waits */
        for (i = 0; i + 4 <= n; i += 4, at += 4 * step, out += 8)
        {
            const int32x2_t a = MIX_l_Heard(from, at), b = MIX_l_Heard(from, at + step);
            const int32x2_t c = MIX_l_Heard(from, at + 2 * step), d = MIX_l_Heard(from, at + 3 * step);

            __builtin_prefetch(from + 2 * (at >> 16) + 96);
            vst1q_f32(out, vmlaq_f32(vld1q_f32(out), vcvtq_f32_s32(vcombine_s32(a, b)), g0));
            vst1q_f32(out + 4, vmlaq_f32(vld1q_f32(out + 4), vcvtq_f32_s32(vcombine_s32(c, d)), g1));
            g0 = vaddq_f32(g0, four);
            g1 = vaddq_f32(g1, four);
        }
        gain += slide * (float)i;
        for (; i < n; i++, at += step, out += 2, gain += slide)
            vst1_f32(out, vmla_n_f32(vld1_f32(out), vcvt_f32_s32(MIX_l_Heard(from, at)), gain));
    }
#else
    for (i = 0; i < n; i++, at += step, out += 2, gain += slide)
    {
        int32_t both[2];

        MIX_l_Heard(from, at, both);
        out[0] += (float)both[0] * gain;
        out[1] += (float)both[1] * gain;
    }
#endif
}

void MIX_Add(float* out, int count)
{
    static unsigned before;
    const unsigned now = NOW(), gap = now - before;
    int i, heard = 0;

    before = now;
    if (!mix_open)
        return;
    for (i = 0; i < MIX_VOICES; i++)
    {
        tMixVoice* const v = &mix_voices[i];
        float gain;
        uint32_t step;
        uint64_t end;
        int n, gone;

        if (!__atomic_load_n(&v->count, __ATOMIC_RELAXED))
            continue;
        if (!TRY(&v->lock))
        {
            const unsigned since = NOW();

            LOCK(&v->lock);
            __atomic_fetch_add(&mix_wait, NOW() - since, __ATOMIC_RELAXED);
        }
        if (!v->count)
        {
            UNLOCK(&v->lock);
            continue;
        }
        heard++;
        __atomic_load(&v->gain, &gain, __ATOMIC_RELAXED);
        step = __atomic_load_n(&v->step, __ATOMIC_RELAXED);
        if (v->fresh)
            v->was = gain;
        v->fresh = 0;
        /* as many as start inside what waits */
        end = (((uint64_t)(uint32_t)v->count << 16) - v->part + step - 1) / step;
        n = end < (uint64_t)count ? (int)end : count;
        if (n < count && !v->last)
        {
            mix_shortHz = (unsigned)(((uint64_t)step * RATE) >> 16);
            mix_shortGap = gap;
            __atomic_fetch_add(&mix_holes, 1, __ATOMIC_RELAXED);
        }
        if (v->was != 0.0f || gain != 0.0f)
            MIX_l_Run(out, n, v->frames + 2 * v->start, v->part, step, v->was, (gain - v->was) / (float)count);
        v->was = gain;
        end = v->part + (uint64_t)step * (uint32_t)n;
        gone = (int)(end >> 16);
        v->part = (uint32_t)end & 65535;
        if (gone >= v->count)
        {
            /* the next frames, if any, follow at once */
            gone = v->count;
            v->part = 0;
        }
        v->start += gone;
        __atomic_store_n(&v->count, v->count - gone, __ATOMIC_RELAXED);
        UNLOCK(&v->lock);
    }
    if (heard > mix_most)
        __atomic_store_n(&mix_most, heard, __ATOMIC_RELAXED);
}

/* Beyond full scale the speaker's 16 bits cut flat, which is heard as a rasp. The whole sum is turned down for that
   moment instead, and let up slowly. By pieces of 64 frames, each held back until the four after it are known: the
   gain is then already down when the loud one comes, in a straight line and never at a stroke, which would click. */
#define PIECE  64
#define PIECES (MIX_AHEAD / PIECE)
#define TOP    0.98f
#define UP     0.0025f      /* a piece: from half to whole in a quarter of a second */

void MIX_Limit(float* data, int count, tMixLimit* told)
{
    static float held[PIECES][2 * PIECE], need[PIECES + 1] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }, gain = 1.0f;
    static int turn;
    int at, i, k;

    if (count % PIECE)
        return;
    for (at = 0; at < 2 * count; at += 2 * PIECE)
    {
        float* const piece = data + at;
        float* const old = held[turn];
        float top = 0.0f, next = gain + UP, step;

        for (i = 0; i < 2 * PIECE; i++)
        {
            const float in = piece[i], v = fabsf(in);

            if (v > top)
                top = v;
            told->over += v > 1.0f;
            piece[i] = old[i];
            old[i] = in;
        }
        turn = (turn + 1) % PIECES;
        if (top > told->peak)
            told->peak = top;
        for (k = 0; k < PIECES; k++)
            need[k] = need[k + 1];
        need[PIECES] = top > TOP ? TOP / top : 1.0f;
        /* need[0]: the piece that goes out; the one k after it has to begin low enough */
        if (next > need[0])
            next = need[0];
        for (k = 1; k <= PIECES; k++)
            if (next > gain + (need[k] - gain) / (float)k)
                next = gain + (need[k] - gain) / (float)k;
        if (next < told->least)
            told->least = next;
        if (gain == 1.0f && next == 1.0f)
            continue;
        step = (next - gain) / (float)PIECE;
        for (i = 0; i < PIECE; i++)
        {
            piece[2 * i] *= gain + step * (float)i;
            piece[2 * i + 1] *= gain + step * (float)i;
        }
        gain = next;
    }
}
