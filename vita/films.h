/* The videos some textures show are read, decoded and turned to 32 bits by a thread of their own (vita/films.c); the
   game's thread only takes pictures that are ready, so they are seen a frame later than they were. Which picture is
   shown has always hung on the clock, and no script can ask. */
#ifndef FILMS_H
#define FILMS_H
#ifdef __vita__
/* 1: a new picture is in proceduralPicData; 0: nothing new; -1: do it here, as before */
int  FLM_i_Step(tVideoStreamBF* stream);
void FLM_Finish(tVideoStreamBF* stream);    /* before anybody else touches the stream */
void FLM_Free(tVideoStreamBF* stream);
int  FLM_b_Read(tVideoStreamBF* stream, void* to, int size);   /* 0 when it is not the thread that reads */
#endif
/* one step of the video, into `to`; whether there is a picture in it */
int  PC_VideoStreamSyncInto(tVideoStreamBF* stream, uint32_t* to);
#endif
