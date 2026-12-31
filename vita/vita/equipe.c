/* See ../equipe.h. */
#include "../mesure.h"
#include "../equipe.h"
#include <psp2/kernel/threadmgr.h>
#include <stdlib.h>
#include <string.h>

void DBG_OutputDebugString(const char* format, ...);

#define WORKERS 2
#define OPEN    0x40000000

/* Below the drawing threads, which must not wait for a loop, and above the sound's mixing (-1), which has the same two
   cores (fils.c): turned out in the middle of a piece, a worker kept the game waiting for 2 to 5 ms. A piece is far
   shorter than what the sound has in hand. */
#define PRIORITY (0x10000100 - 6)

/* Waking a helper is a call to the system, 14 us of the game's thread, and it comes some 50 us later: 57 loops a picture
   each paid for two. With the fourth core (CapUnlocker) the first helper stays there, and between two loops it looks out
   for the next one for a while instead of sleeping; it is also the one that wakes the second, and writes the colours put
   aside. The second keeps core 2, shared with the sound, and hardly waits awake. */
#define AWAKE_FIRST  8000       /* turns: something like half a millisecond */
#define AWAKE_SECOND 8000       /* the sound's mixing goes to core 1 meanwhile */
#define AWAKE_SECOND_OLD 1500
int VIT_gi_Equipe = 4;                       /* essai.txt, "equipe": 1 the drawing takes a helper's core at once, 2 the second sleeps early */
static volatile unsigned news[WORKERS];     /* goes up with each thing asked of it */
static volatile int asleep[WORKERS], onWatch;
static int watching;                        /* the first one has core 3 */

/* The threads that record the drawing have cores 2 and 3 too, and come first. One that cut a helper in the middle of a
   piece kept the game's thread waiting for it, a millisecond at a time: it now says that it wants the core, the helper
   gives back what it has not begun, and the drawing starts once the piece is done (or after half a millisecond). */
static volatile int taken[WORKERS], inside[WORKERS];

static int go_in(int me)
{
    __atomic_store_n(&inside[me], 1, __ATOMIC_SEQ_CST);
    if (!__atomic_load_n(&taken[me], __ATOMIC_SEQ_CST))
        return 1;
    __atomic_store_n(&inside[me], 0, __ATOMIC_SEQ_CST);
    return 0;
}

static void go_out(int me)
{
    __atomic_store_n(&inside[me], 0, __ATOMIC_SEQ_CST);
}

/* On watch, and with a core to look from. */
static int on_watch(void)
{
    return __atomic_load_n(&onWatch, __ATOMIC_SEQ_CST) && !__atomic_load_n(&taken[0], __ATOMIC_SEQ_CST);
}

extern void (*pf_list_core)(int core, int wanted);      /* gxm_render.cpp */

static void drawing_wants(int core, int wanted)
{
    const int who = core == 3 ? 0 : core == 2 ? 1 : -1;
    int i;

    if (who < 0 || (!who && !__atomic_load_n(&watching, __ATOMIC_ACQUIRE)) || (wanted && (VIT_gi_Equipe & 1)))
        return;
    __atomic_store_n(&taken[who], wanted, __ATOMIC_SEQ_CST);
    for (i = 0; wanted && i < 10 && __atomic_load_n(&inside[who], __ATOMIC_SEQ_CST); i++)
        sceKernelDelayThread(50);
}

static SceUID wake[WORKERS];
static int started, team, pieces = 12;

static tEqp_Body body; static void* arg; static int count, step;
static int smallest;         /* least piece when they shrink towards the end, 0 when all are of `step` */
static volatile int next;    /* first index not given out yet */
static volatile int state;   /* OPEN while the loop takes hands, plus how many are inside */

/* Two pieces of work ahead may wait, the second for the end of the first. */
#define SLOTS 2
static struct
{
    tEqp_Body body; void* arg;
    unsigned rounding;
    volatile int state;      /* 1 asked, 2 being done, 0 done */
} later[SLOTS];

/* How the game's thread rounds, handed over with the work: port/src/platform/jobs.cpp does the same. Only the bits that
   change a result are looked at; the flags that sums leave behind differ all the time and mean nothing. */
#define ROUNDING 0x07F79F00
static unsigned rounding;
static unsigned differs[2]; static volatile int differ;   /* 1 seen by a worker, 2 said in the log */

static inline unsigned get_rounding(void) { unsigned v; __asm__ volatile("vmrs %0, fpscr" : "=r"(v)); return v; }

static void round_as(unsigned game)
{
    const unsigned mine = get_rounding();

    if (!((mine ^ game) & ROUNDING))
        return;
    if (!differ)
    {
        differs[0] = game; differs[1] = mine;
        __atomic_store_n(&differ, 1, __ATOMIC_RELEASE);
    }
    __asm__ volatile("vmsr fpscr, %0" : : "r"(game) : "memory");
}

/* From the game's thread, the only one that may say it. */
static void say_difference(void)
{
    if (__atomic_load_n(&differ, __ATOMIC_ACQUIRE) != 1)
        return;
    differ = 2;
    DBG_OutputDebugString("EQUIPE arrondi: le jeu %08x, l'aide %08x ; repris du jeu\n", differs[0], differs[1]);
}

#ifdef RELEVE
/* Sampled build: who takes the pieces, who was awake, how long the game's thread waits, how busy each core is. */
#include <psp2/kernel/processmgr.h>
static unsigned st_runs, st_watch, st_second, st_wait, st_long, st_inside, st_pieces[3];
#endif

/* `me`: which helper, WORKERS for the game's thread. */
static int leaves(int me)
{
    return me < WORKERS && __atomic_load_n(&taken[me], __ATOMIC_ACQUIRE);
}

static void share(int me)
{
    int first;

    if (smallest)
    {
        /* Large pieces first, smaller and smaller towards the end: whoever takes the last one keeps the game's thread
           waiting for a very short while only, and there are no more pieces than before. */
        first = __atomic_load_n(&next, __ATOMIC_ACQUIRE);
        while (first < count && !leaves(me))
        {
            int size = ((count - first) / (2 * (WORKERS + 1)) + 3) & ~3;

            if (size < smallest)
                size = smallest;
            if (size > count - first)
                size = count - first;
            if (!__atomic_compare_exchange_n(&next, &first, first + size, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                continue;
#ifdef RELEVE
            __atomic_fetch_add(&st_pieces[me], 1, __ATOMIC_RELAXED);
#endif
            body(arg, first, first + size);
            first = __atomic_load_n(&next, __ATOMIC_ACQUIRE);
        }
        return;
    }
#ifdef RELEVE
    while (!leaves(me) && (first = __atomic_fetch_add(&next, step, __ATOMIC_ACQ_REL)) < count)
    {
        __atomic_fetch_add(&st_pieces[me], 1, __ATOMIC_RELAXED);
        body(arg, first, first + step < count ? first + step : count);
    }
    return;
#endif
    while (!leaves(me) && (first = __atomic_fetch_add(&next, step, __ATOMIC_ACQ_REL)) < count)
        body(arg, first, first + step < count ? first + step : count);
}

/* Takes what was asked for in this slot, if nobody has. The first slot has to be done and not only taken: the second
   reads what it writes. */
static int take_later(int slot)
{
    int seen = 1;

    if (slot && __atomic_load_n(&later[0].state, __ATOMIC_SEQ_CST))
        return 0;
    return __atomic_compare_exchange_n(&later[slot].state, &seen, 2, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static void do_later(int slot)
{
    later[slot].body(later[slot].arg, 0, 1);
    __atomic_store_n(&later[slot].state, 0, __ATOMIC_SEQ_CST);
}

/* Things to prepare before they are needed (EQP_Ahead). */
static struct { tEqp_Post body; const void* arg; unsigned rounding; volatile int state; } ahead[EQP_AHEAD];    /* 1 asked, 2 being done, 0 done, 3 given up */
static volatile int aheadNum, aheadNext;

static void (*aheadList)(void); static unsigned aheadRounding; static volatile int aheadListed;     /* 1 asked, 2 being made, 0 made */

/* The list first (second helper only), then one of the things in it, if there is any. */
static int do_ahead(int me)
{
    int at, seen = 1;

    if (me == 1 && __atomic_compare_exchange_n(&aheadListed, &seen, 2, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
    {
        round_as(aheadRounding);
        aheadList();
        __atomic_store_n(&aheadListed, 0, __ATOMIC_SEQ_CST);
        return 1;
    }
    at = __atomic_load_n(&aheadNext, __ATOMIC_SEQ_CST);
    if (at >= __atomic_load_n(&aheadNum, __ATOMIC_SEQ_CST))
        return 0;
    /* the next one may look at the one after meanwhile; not where they have all been forgotten */
    seen = at;
    __atomic_compare_exchange_n(&aheadNext, &seen, at + 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    seen = 1;
    if (__atomic_compare_exchange_n(&ahead[at].state, &seen, 2, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
    {
        round_as(ahead[at].rounding);
        ahead[at].body(ahead[at].arg);
        __atomic_store_n(&ahead[at].state, 0, __ATOMIC_SEQ_CST);
    }
    return 1;
}

/* The first helper's way to them, while it is on watch. */
static int ahead_as_first(void)
{
    int done;

    if (!(VIT_gi_Equipe & 8) || __atomic_load_n(&aheadNext, __ATOMIC_RELAXED) >= __atomic_load_n(&aheadNum, __ATOMIC_RELAXED) || !go_in(0))
        return 0;
    __atomic_store_n(&onWatch, 0, __ATOMIC_SEQ_CST);
    done = do_ahead(0);
    __atomic_store_n(&onWatch, 1, __ATOMIC_SEQ_CST);
    go_out(0);
    return done;
}

static int do_post(void);
static int posts_left(void);

/* The first helper's way to them. */
static int post_as_first(void)
{
    int done;

    if (!posts_left() || !go_in(0))
        return 0;
    done = do_post();
    go_out(0);
    return done;
}

static void wake_up(int who)
{
    if (__atomic_load_n(&asleep[who], __ATOMIC_SEQ_CST) && __atomic_exchange_n(&asleep[who], 0, __ATOMIC_SEQ_CST))
        sceKernelSignalSema(wake[who], 1);
}

/* Until something is asked: `news` has moved. */
static unsigned wait_news(int me, unsigned known)
{
    int turns;

    if (__atomic_load_n(&watching, __ATOMIC_ACQUIRE))
    {
        const int most = !me ? AWAKE_FIRST : VIT_gi_Equipe & 2 ? AWAKE_SECOND_OLD : AWAKE_SECOND;

        if (!me)
            __atomic_store_n(&onWatch, 1, __ATOMIC_SEQ_CST);
        for (turns = 0; turns < most && __atomic_load_n(&news[me], __ATOMIC_ACQUIRE) == known; turns++)
            if (!me && (post_as_first() || ahead_as_first()))
                turns = 0;
            else
                __asm__ volatile("yield; yield; yield; yield");
        if (!me)
            __atomic_store_n(&onWatch, 0, __ATOMIC_SEQ_CST);
    }
    while (__atomic_load_n(&news[me], __ATOMIC_SEQ_CST) == known)
    {
        /* what was put aside while this one was on watch woke nobody */
        while (!me && watching && post_as_first())
            ;
        __atomic_store_n(&asleep[me], 1, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&news[me], __ATOMIC_SEQ_CST) == known && (me || !watching || !posts_left()))
            sceKernelWaitSema(wake[me], 1, NULL);
        __atomic_store_n(&asleep[me], 0, __ATOMIC_SEQ_CST);
    }
    return __atomic_load_n(&news[me], __ATOMIC_SEQ_CST);
}

static int work(SceSize size, void* p)
{
    const int me = *(int*)p;
    unsigned known = 0;

    (void)size;
    for (;;)
    {
        int seen, slot;

        /* between two of them it looks whether something else is asked */
        if (me != 1 || !do_ahead(me))
            known = wait_news(me, known);
        else
            known = __atomic_load_n(&news[me], __ATOMIC_SEQ_CST);

        if (!me && (__atomic_load_n(&state, __ATOMIC_ACQUIRE) & OPEN))
            wake_up(1);

        for (slot = 0; slot < SLOTS; slot++)
            if (take_later(slot))
            {
                round_as(later[slot].rounding);
                do_later(slot);
            }

        seen = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
        while ((seen & OPEN) && !__atomic_compare_exchange_n(&state, &seen, seen + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            ;
        if (seen & OPEN)
        {
            if (go_in(me))
            {
                round_as(rounding);
                share(me);
                __atomic_fetch_sub(&state, 1, __ATOMIC_ACQ_REL);
                go_out(me);
            }
            else
                __atomic_fetch_sub(&state, 1, __ATOMIC_ACQ_REL);
        }
    }
    return 0;
}

extern int VIT_gi_Ab;           /* essai.c */
int VIT_Core3(void);            /* affichage_d3d9.cpp */

/* Core 1 draws for up to 20 ms of a picture, core 2 makes the sound: with CapUnlocker the two helpers go to core 3 when
   theirs is taken, rather than wait. */
static const int cores[WORKERS] = { 0x20000, 0x40000 };
static SceUID threads[WORKERS]; static int wide;

static void widen(void)
{
#ifdef EQUIPE_VERIFIE
    /* Check build: the emulator has no fourth core, and what is only done with one would never be checked. The first
       helper keeps watch all the same, from the core it has. */
    const int now = VIT_gi_Ab, there = VIT_Core3();
#else
    const int now = VIT_gi_Ab && VIT_Core3(), there = now;
#endif
    int i;

    if (now == wide)
        return;
    wide = now;
    __atomic_store_n(&watching, 0, __ATOMIC_SEQ_CST);
    for (i = 0; i < team; i++)
    {
        const int asked = sceKernelChangeThreadCpuAffinityMask(threads[i], there && !i ? 0x80000 : cores[i]);

        if (asked < 0)
        {
            static int said;

            if (!said++)
                DBG_OutputDebugString("EQUIPE coeur 3 refuse: %08x\n", asked);
        }
        else if (now && !i)
            __atomic_store_n(&watching, 1, __ATOMIC_SEQ_CST);
    }
}

/* Asks the first `num` helpers from `first` on. */
static void ask(int first, int end)
{
    int i;

    for (i = first; i < end; i++)
        __atomic_fetch_add(&news[i], 1, __ATOMIC_SEQ_CST);
    for (i = first; i < end; i++)
    {
        /* the first one sees to the second by itself, unless it is busy with something else */
        if (i && !first && on_watch())
            break;
        wake_up(i);
    }
}

static void start(void)
{
    int i;

    started = 1;
    pf_list_core = drawing_wants;
    for (i = 0; i < WORKERS; i++)
    {
        SceUID thread;

        wake[i] = sceKernelCreateSema("equipe", 0, 0, 1, NULL);
        thread = threads[i] = sceKernelCreateThread("equipe", work, PRIORITY, 64 * 1024, 0, cores[i], NULL);
        if (wake[i] < 0 || thread < 0 || sceKernelStartThread(thread, sizeof(i), &i) < 0)
            return;
        team++;
    }
}

static void pause_a_little(int* turns)
{
    if (++*turns > 4000)
        sceKernelDelayThread(50);
    else
        __asm__ volatile("yield");
}

#ifdef EQUIPE_VERIFIE
static unsigned shrinking, seenOnWatch;
#endif

static void run(tEqp_Body b, void* a, int n)
{
    int turns = 0;

    MES_Start(MES_EQUIPE);

    say_difference();
    widen();
    body = b; arg = a; count = n; rounding = get_rounding();
    /* pieces small enough that a core which comes late, or is called away
       by the sound, does not leave the others waiting */
    step = (n + pieces - 1) / pieces;
    if (watching && n >= 64)
        step = (step + 3) & ~3;     /* most bodies go by four */
    smallest = 0;
    if (watching && n >= 64 && pieces > WORKERS + 1)
    {
#ifdef EQUIPE_VERIFIE
        shrinking++; seenOnWatch += onWatch;
#endif
        smallest = (n / 32 + 3) & ~3;
        if (smallest < 16)
            smallest = 16;
    }
    __atomic_store_n(&next, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&state, OPEN, __ATOMIC_RELEASE);
    {
        MES_Start(MES_LANCEMENT);
#ifdef RELEVE
        st_runs++; st_watch += onWatch; st_second += !asleep[1];
#endif
        ask(0, team);
        MES_Stop(MES_LANCEMENT);
    }
    share(WORKERS);
    __atomic_fetch_and(&state, ~OPEN, __ATOMIC_ACQ_REL);
    {
        MES_Start(MES_ATTENTE);
#ifdef RELEVE
        const unsigned since = sceKernelGetProcessTimeLow(); unsigned took;
        st_inside += __atomic_load_n(&state, __ATOMIC_ACQUIRE);
#endif
        while (__atomic_load_n(&state, __ATOMIC_ACQUIRE))
            pause_a_little(&turns);
#ifdef RELEVE
        took = sceKernelGetProcessTimeLow() - since; st_wait += took; if (took > 100) st_long++;
        if (st_runs >= 5000)
        {
            static SceUInt64 idle[4]; static unsigned then; SceKernelSystemInfo info; const unsigned at = sceKernelGetProcessTimeLow(); int i; unsigned rest[4];

            memset(&info, 0, sizeof(info)); info.size = sizeof(info); sceKernelGetSystemInfo(&info);
            for (i = 0; i < 4; i++) { rest[i] = (unsigned)((info.cpuInfo[i].idleClock - idle[i]) * 100 / (at - then ? at - then : 1)); idle[i] = info.cpuInfo[i].idleClock; }
            DBG_OutputDebugString("EQUIPE %u ms : %u boucles, guet %u, second eveille %u, parts jeu %u aide1 %u aide2 %u, attente %u us, longues %u, dedans %u ; repos des coeurs %u %u %u %u %%\n",
                                  at / 1000, st_runs, st_watch, st_second, st_pieces[2], st_pieces[0], st_pieces[1], st_wait, st_long, st_inside, rest[0], rest[1], rest[2], rest[3]);
            then = at; st_runs = st_watch = st_second = st_wait = st_long = st_inside = st_pieces[0] = st_pieces[1] = st_pieces[2] = 0;
        }
#endif
        MES_Stop(MES_ATTENTE);
    }
    MES_Stop(MES_EQUIPE);
}

#ifdef EQUIPE_VERIFIE
static struct { void* data; int bytes; } writes[8]; static int writeNum;
void EQP_Writes(void* data, int bytes) { if (writeNum < 8) { writes[writeNum].data = data; writes[writeNum++].bytes = bytes; } }

static unsigned loops, laters, wrong;
static void count_one(void)
{
    if (++loops % 20000 == 0) DBG_OutputDebugString("EQUIPE %u boucles comparees dont %u d'avance, %u differences ; %u a parts qui diminuent, %u avec l'aide au guet\n", loops, laters, wrong, shrinking, seenOnWatch);
}

/* What EQP_Later writes, worked out on the spot first, put away, and compared once the other core has done it. */
static struct { void* data; int bytes; } laterWrites[8]; static int laterWriteNum; static char* laterResult; static tEqp_Body laterChecked;
void EQP_LaterWrites(void* data, int bytes) { if (laterWriteNum < 8) { laterWrites[laterWriteNum].data = data; laterWrites[laterWriteNum++].bytes = bytes; } }

static void later_first(tEqp_Body b, void* a)
{
    int i, total = 0, at; char* before;

    for (i = 0; i < laterWriteNum; i++) total += laterWrites[i].bytes;
    if (!total && wrong++ < 30) DBG_OutputDebugString("EQUIPE sans sortie declaree: %p\n", (void*)b);
    before = malloc(total); laterResult = malloc(total + 1); laterChecked = b;
    for (at = i = 0; i < laterWriteNum; at += laterWrites[i++].bytes) memcpy(before + at, laterWrites[i].data, laterWrites[i].bytes);
    b(a, 0, 1);
    for (at = i = 0; i < laterWriteNum; at += laterWrites[i++].bytes) { memcpy(laterResult + at, laterWrites[i].data, laterWrites[i].bytes); memcpy(laterWrites[i].data, before + at, laterWrites[i].bytes); }
    free(before);
}

static void later_compare(void)
{
    int i, at;

    if (!laterResult) return;
    for (at = i = 0; i < laterWriteNum; at += laterWrites[i++].bytes)
        if (memcmp(laterResult + at, laterWrites[i].data, laterWrites[i].bytes) && wrong++ < 30) DBG_OutputDebugString("EQUIPE difference: travail d'avance %p, sortie %d\n", (void*)laterChecked, i);
    free(laterResult); laterResult = NULL; laterWriteNum = 0; laters++;
    if (laters % 500 == 1) DBG_OutputDebugString("EQUIPE %u travaux d'avance compares, %u differences en tout\n", laters, wrong);
    count_one();
}

static void run_twice(tEqp_Body b, void* a, int n)
{
    int i, total = 0, at; char *before, *result;

    for (i = 0; i < writeNum; i++) total += writes[i].bytes;
    before = malloc(total); result = malloc(total);
    for (at = i = 0; i < writeNum; at += writes[i++].bytes) memcpy(before + at, writes[i].data, writes[i].bytes);
    run(b, a, n);
    for (at = i = 0; i < writeNum; at += writes[i++].bytes) { memcpy(result + at, writes[i].data, writes[i].bytes); memcpy(writes[i].data, before + at, writes[i].bytes); }
    b(a, 0, n);
    for (at = i = 0; i < writeNum; at += writes[i++].bytes)
        if (memcmp(result + at, writes[i].data, writes[i].bytes) && wrong++ < 30) DBG_OutputDebugString("EQUIPE difference: boucle %p, sortie %d, %d indices\n", (void*)b, i, n);
    if (!total && wrong++ < 30) DBG_OutputDebugString("EQUIPE sans sortie declaree: %p\n", (void*)b);
    count_one();
    free(before); free(result); writeNum = 0;
}
#define run run_twice
#endif

void EQP_Run(tEqp_Body b, void* a, int n, int atLeast)
{
    if (!started)
        start();
    if (on_watch())
        atLeast = atLeast * 2 / 5;          /* what they are for is the price of waking somebody */
    if (n < atLeast || !team)
    {
        if (n > 0)
            b(a, 0, n);
#ifdef EQUIPE_VERIFIE
        writeNum = 0;
#endif
        return;
    }
    run(b, a, n);
}

void EQP_RunThirds(tEqp_Body b, void* a, int n)
{
    pieces = 3;
    EQP_Run(b, a, n, 0);
    pieces = 12;
}

int EQP_LaterSlot(int slot, tEqp_Body b, void* a)
{
    if (!started)
        start();
    EQP_WaitSlot(slot);
    if (!team)
    {
#ifdef EQUIPE_VERIFIE
        laterWriteNum = 0;
#endif
        return 0;
    }
#ifdef EQUIPE_VERIFIE
    if (!slot)              /* the second one is compared by who asks for it */
        later_first(b, a);
#endif
    later[slot].body = b; later[slot].arg = a; later[slot].rounding = get_rounding();
    __atomic_store_n(&later[slot].state, 1, __ATOMIC_SEQ_CST);
    ask(team - 1, team);
    return 1;
}

void EQP_WaitSlot(int slot)
{
    int turns = 0;

    if (slot && __atomic_load_n(&later[slot].state, __ATOMIC_ACQUIRE))
        EQP_WaitSlot(0);
    /* not begun yet: no need to wait for the other core */
    if (take_later(slot))
        do_later(slot);
    else
        while (__atomic_load_n(&later[slot].state, __ATOMIC_ACQUIRE))
            pause_a_little(&turns);
#ifdef EQUIPE_VERIFIE
    if (!slot)
        later_compare();
#endif
}

int EQP_DropSlot(int slot)
{
    int seen = 1;

    if (__atomic_compare_exchange_n(&later[slot].state, &seen, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        return 0;
    EQP_WaitSlot(slot);
    return 1;
}

void EQP_Later(tEqp_Body b, void* a)
{
    if (!EQP_LaterSlot(0, b, a))
        b(a, 0, 1);
}

void EQP_WaitLater(void)
{
    EQP_WaitSlot(0);
}

void EQP_AheadBegin(void (*list)(void))
{
    if (!started)
        start();
    if (team < WORKERS)
        return;
    aheadList = list; aheadRounding = get_rounding();
    __atomic_store_n(&aheadListed, 1, __ATOMIC_SEQ_CST);
    ask(1, 2);
}

void EQP_AheadReady(void)
{
    int seen = 1, turns = 0;

    if (!__atomic_compare_exchange_n(&aheadListed, &seen, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        while (__atomic_load_n(&aheadListed, __ATOMIC_ACQUIRE))
            pause_a_little(&turns);
}

/* From the list, on the second helper. */
int EQP_Ahead(tEqp_Post b, const void* a)
{
    const int at = aheadNum;

    if (at == EQP_AHEAD)
        return -1;
    ahead[at].body = b; ahead[at].arg = a; ahead[at].rounding = aheadRounding;
    __atomic_store_n(&ahead[at].state, 1, __ATOMIC_SEQ_CST);
    __atomic_store_n(&aheadNum, at + 1, __ATOMIC_SEQ_CST);
    return at;
}

int EQP_AheadTake(int at)
{
    int seen = 1, turns;

    if (__atomic_compare_exchange_n(&ahead[at].state, &seen, 3, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) || seen == 3)
        return 0;
    /* under way: done in less time than it would take to begin again, unless its core has been taken */
    for (turns = 0; turns < 8000; turns++)
    {
        if (!__atomic_load_n(&ahead[at].state, __ATOMIC_ACQUIRE))
            return 1;
        __asm__ volatile("yield");
    }
    return 0;
}

void EQP_AheadDrop(void)
{
    int i, num, turns = 0;

    EQP_AheadReady();
    num = aheadNum;
    if (!num)
        return;
    for (i = 0; i < num; i++)
    {
        int seen = 1;

        __atomic_compare_exchange_n(&ahead[i].state, &seen, 3, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    for (i = 0; i < num; i++)
        while (__atomic_load_n(&ahead[i].state, __ATOMIC_ACQUIRE) == 2)
            pause_a_little(&turns);
    /* in this order: with no number to reach, a helper that comes now finds nothing */
    __atomic_store_n(&aheadNum, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&aheadNext, 0, __ATOMIC_SEQ_CST);
}

/* ---- work put aside -------------------------------------------------------------------------------------------------
   Three counts that only go up: put aside, taken, done. A place is used again only once everything has been done
   (postRoom), so a helper that is late with one never finds another in its stead. */
#define POSTS 1024
static struct { tEqp_Post body; int arg[14]; } posts[POSTS];
static volatile unsigned posted, postTaken, postDone;
static unsigned postRoom, postWeight, postLast;
static volatile int postAsleep;
static SceUID postWake; static int postTeam;

static int posts_left(void)
{
    return __atomic_load_n(&postTaken, __ATOMIC_SEQ_CST) != __atomic_load_n(&posted, __ATOMIC_SEQ_CST);
}

static int do_post(void)
{
    unsigned seen = __atomic_load_n(&postTaken, __ATOMIC_ACQUIRE);

    do
        if (seen == __atomic_load_n(&posted, __ATOMIC_ACQUIRE))
            return 0;
    while (!__atomic_compare_exchange_n(&postTaken, &seen, seen + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    posts[seen % POSTS].body(posts[seen % POSTS].arg);
    __asm__ volatile("dsb" : : : "memory");         /* the graphics chip reads it */
    __atomic_fetch_add(&postDone, 1, __ATOMIC_ACQ_REL);
    return 1;
}

static int post_work(SceSize size, void* p)
{
    (void)size; (void)p;
    for (;;)
    {
        sceKernelWaitSema(postWake, 1, NULL);
        do
        {
            __atomic_store_n(&postAsleep, 0, __ATOMIC_SEQ_CST);
            while (do_post())
                ;
            __atomic_store_n(&postAsleep, 1, __ATOMIC_SEQ_CST);
        } while (__atomic_load_n(&postTaken, __ATOMIC_SEQ_CST) != __atomic_load_n(&posted, __ATOMIC_SEQ_CST));
    }
    return 0;
}

static void start_posts(void)
{
    SceUID thread = -1;

    postTeam = -1;
    postWake = sceKernelCreateSema("couleurs", 0, 0, 1, NULL);
    if (VIT_Core3())
        thread = sceKernelCreateThread("couleurs", post_work, PRIORITY, 16 * 1024, 0, 0xC0000, NULL);
    if (thread < 0)
        thread = sceKernelCreateThread("couleurs", post_work, PRIORITY, 16 * 1024, 0, 0x40000, NULL);
    postAsleep = 1;
    if (postWake >= 0 && thread >= 0 && sceKernelStartThread(thread, 0, NULL) >= 0)
        postTeam = 1;
}

void EQP_Post(tEqp_Post body, const void* arg, int bytes, int weight)
{
    const unsigned at = posted;

    if (!postTeam)
        start_posts();
    if (postTeam < 0 || at - postRoom >= POSTS)
    {
        body(arg);
        __asm__ volatile("dsb" : : : "memory");
        return;
    }
    posts[at % POSTS].body = body;
    memcpy(posts[at % POSTS].arg, arg, bytes);
    postWeight += weight;
    __atomic_store_n(&posted, at + 1, __ATOMIC_SEQ_CST);
    /* waking it costs as much as writing the colours of a few hundred vertices: not for each */
    if ((postWeight >= 6000 || at + 1 - postLast >= 32) && __atomic_load_n(&postAsleep, __ATOMIC_SEQ_CST)
        && !on_watch())
    {
        postWeight = 0; postLast = at + 1;
        sceKernelSignalSema(postWake, 1);
    }
}

void EQP_FinishPosts(void)
{
    int turns = 0;

    if (posted == postRoom)
        return;
    while (do_post())
        ;
    while (__atomic_load_n(&postDone, __ATOMIC_ACQUIRE) != posted)
        pause_a_little(&turns);
    postRoom = postLast = posted; postWeight = 0;
}
