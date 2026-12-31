#pragma once

/* The voices' mixer on the Vita. See sndmix.c. */
#include <stdint.h>

#define MIX_VOICES 128
#define MIX_ROOM   4864     /* frames a voice can have waiting: ten chunks of sndplatform.c's, and some */

typedef struct sMixVoice tMixVoice;

int        MIX_b_Open(void);
void       MIX_Close(void);
/* A voice of the mixer, empty; 0 if all are taken. */
tMixVoice* MIX_p_Take(int hz);
void       MIX_Give(tMixVoice* v);
/* Stereo frames after those that wait; how many went in. Heard once handed over. */
int        MIX_i_Put(tMixVoice* v, const int16_t* frames, int count);
/* The frames that wait. */
int        MIX_i_Waiting(tMixVoice* v);
void       MIX_Clear(tMixVoice* v);
void       MIX_SetGain(tMixVoice* v, float gain);
void       MIX_SetRate(tMixVoice* v, int hz);
/* Adds every voice to `count` stereo frames. For the audio thread. */
void       MIX_Add(float* out, int count);
/* Since the last call: the most voices at once, and how many ran out in the middle of a block while more was due;
   the time spent waiting for the other threads, us. */
void       MIX_Told(int* most, int* holes, unsigned* wait);
/* Of the last voice that ran out: its rate, and the time between its two blocks, us. */
void       MIX_ToldShort(unsigned* hz, unsigned* gap);
/* The sum kept under full scale; comes out MIX_AHEAD frames late. */
#define MIX_AHEAD 256
typedef struct { unsigned over; float peak, least; } tMixLimit;
void       MIX_Limit(float* data, int count, tMixLimit* told);
/* What was put in may be heard. `last`: the voice is fed to its end, running out is no hole. */
void       MIX_HandOver(tMixVoice* v, int last);
