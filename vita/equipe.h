/* The team: two more cores that take a share of the big loops of a frame.
 *
 * EQP_Run calls body(arg, first, end) until every index of [0, count)
 * has been given out, on the calling thread and on the other two, and
 * returns when all of it is done. A body may only write what belongs to
 * its own indices, so the result is the same whoever does the work.
 *
 * EQP_Later has one of the two run body(arg, 0, 1) while the caller goes
 * on; EQP_WaitLater returns once it is done. One at a time.
 *
 * There is a second place, slot 1, for something that reads what the first
 * one writes: it begins once slot 0 is done. EQP_LaterSlot returns 0, with
 * nothing asked, where there is no team. EQP_WaitSlot returns once the slot
 * is done; EQP_DropSlot too, but forgets a work nobody has begun, and then
 * returns 0. Whoever changes what slot 1 reads waits for it first, and
 * for slot 0 after it. EQP_Later and EQP_WaitLater are slot 0.
 *
 * Only the game's thread may call these. Where there is no team, the
 * caller does all of it. */
#ifndef EQUIPE_H
#define EQUIPE_H

typedef void (*tEqp_Body)(void* arg, int first, int end);

#ifdef __vita__
void EQP_Run(tEqp_Body body, void* arg, int count, int atLeast);
/* in three pieces, for a loop where each piece costs something by itself */
void EQP_RunThirds(tEqp_Body body, void* arg, int count);
void EQP_Later(tEqp_Body body, void* arg);
void EQP_WaitLater(void);
int EQP_LaterSlot(int slot, tEqp_Body body, void* arg);
void EQP_WaitSlot(int slot);
int EQP_DropSlot(int slot);

/* EQP_Post puts work aside for whichever of cores 2 and 3 is free (3 with CapUnlocker only): body(copy of the `bytes`
   at arg, 56 at most), any number of them, in any order. `weight` says how much it is, one for a vertex. Nobody waits
   for it before EQP_FinishPosts, which does what is left and returns once all is done. */
typedef void (*tEqp_Post)(const void* arg);
void EQP_Post(tEqp_Post body, const void* arg, int bytes, int weight);
void EQP_FinishPosts(void);

/* EQP_AheadBegin has the second helper run list(), which asks for things to be done before they are needed: EQP_Ahead,
   body(arg), from there and nowhere else. They are done in the order asked for, whenever a helper has nothing else: the
   loops come first. EQP_Ahead returns the number of the thing, or -1 where there is no place. EQP_AheadReady comes back
   once list() is through, or will not be: until then what it reads must not change in a way that matters.
   EQP_AheadTake returns 1 once number `at` is done, and 0 where it is quicker for the caller to do it: nobody has begun
   it, and nobody will, or it is taking too long. EQP_AheadDrop forgets them all; on return nobody is doing any. */
#define EQP_AHEAD 48
void EQP_AheadBegin(void (*list)(void));
void EQP_AheadReady(void);
int EQP_Ahead(tEqp_Post body, const void* arg);
int EQP_AheadTake(int at);
void EQP_AheadDrop(void);
#else
#define EQP_Run(body, arg, count, atLeast) ((void)(atLeast), (body)((arg), 0, (count)))
#define EQP_Later(body, arg) (body)((arg), 0, 1)
#define EQP_WaitLater() ((void)0)
#endif

/* Check build only (EQUIPE_VERIFIE): what the next EQP_Run writes. The
   loop is then done twice, by the team and by the caller alone, and the
   two results are compared byte for byte.

   EQP_LaterWrites says the same of the next EQP_Later: the caller does it
   on the spot, puts the result away, and EQP_WaitLater compares. So an
   input changed in between shows as well. */
#ifdef EQUIPE_VERIFIE
void EQP_Writes(void* data, int bytes);
void EQP_LaterWrites(void* data, int bytes);
#else
#define EQP_Writes(data, bytes) ((void)0)
#define EQP_LaterWrites(data, bytes) ((void)0)
#endif

#endif
