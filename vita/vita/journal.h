/* debug.log, written from another core: a write costs the memory card about 8 ms, and the game used to pay for it. */
#ifndef JOURNAL_H
#define JOURNAL_H
int  JRN_Open(const char* path);        /* the first thread to log opens it; at exit() the rest is written */
void JRN_Write(const char* text, int atOnce);
void JRN_Tick(void);                    /* once a frame: a run that goes quiet still has its last lines on the card */
void JRN_Flush(void);                   /* everything on the card before it returns: before leaving */
#endif
