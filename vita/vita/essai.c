/* Test aid, driven by ux0:data/irisEng/essai.txt; without that file only the speed is logged.
     niveau <key> <n>                      the n-th level asked for becomes this one
     touche <from ms> <to ms> <buttons> <lx> <ly> <rx> <ry>   a simulated pad (SceCtrl bits, sticks 0..255)
     pilote <from ms>                      plays by itself from there: taps cross, and fights the cave boss on its state
     calme <ms>                            the pilot stops there; the boss's pearl is then left alone
     but <gao key> <seconds>               once the boss's pearl is taken, the pilot walks to these in turn
     liste <ms>                            logs the scripted objects around Jade
     fin <ms>                              leave after so long
     perte <ms>                            closes the big file behind the game, as sleep might
     sauve <ms> <slot> / charge <ms> <slot>  saves or loads there, and logs a sum of the data
     son <from ms> <seconds>               writes what goes to the speaker in son.raw (S16, stereo, 48 kHz)
     video <ms> <id>                       plays engine.ini's film of that number, as the scripts do
     film <ms> <n>                         decodes n pictures of BGEMakingOf.bik at once; the last goes to film.raw (BGRA)
     textures32                            leaves the textures in 32 bits instead of blocks, to compare
     photo <ms>                            takes a picture as the camera does (slot 0), also written to photo.ppm
     codes <ms>                            the options menu offers the wheel of the codes from there on
     passes                                draws every whole-screen pass as the game asked for it, to compare
     vsync <n>                             */
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include "../video.h"
#include "../memory.h"
#include "../sndplatform.h"
#include "journal.h"

#ifndef VIT_DATA
#define VIT_DATA "ux0:data/irisEng/"
#endif
#define MAX_KEYS 1024
static struct { unsigned from, to, buttons; unsigned char s[4]; } keys[MAX_KEYS];
static int      keyCount, levelRank, askedLevels;
static unsigned levelKey, endMs, lostMs;
static struct { unsigned ms; int slot, load, step; } cards[8]; static int cardCount;
static unsigned soundMs, soundWanted, videoMs, videoId, filmMs, filmCount;
static SceInt64 start;
static unsigned codesMs;
static unsigned currentLevel, stepRank, stepMs; static int stepSlot;

void DBG_OutputDebugString(const char* format, ...);
void FIO_LoseBig(void);         /* fileio.c */
void SPL_LoseFiles(void);       /* sndplatform.c */

extern int VIT_gi_Equipe, VIT_gi_Textures32, VIT_gi_Passes, VIT_gi_BlurFull, VIT_gi_BlurFollowed, VIT_gi_BlurBoth, pf_fuse_passes, pf_gpu_old, VIT_gi_SunForce;
extern volatile unsigned pf_gpu_us, pf_gpu_frames;
extern int VIEWSNAP_Slot, VIT_gi_PhotoFile; static unsigned photoMs;
static int chips[12], chipCount;        /* "puces a b c": pf_gpu_old, the next one after each VITESSE line */

static unsigned now_ms(void) { return (unsigned)((sceKernelGetSystemTimeWide() - start) / 1000); }

#include "pilote.inc"

static void load(void)
{
    char  line[128];
    FILE* f;

    if (start)
        return;
    start = sceKernelGetSystemTimeWide();
    f = fopen(VIT_DATA "essai.txt", "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f))
    {
        unsigned a, b, c; int s[4];

        if (sscanf(line, "codes %u", &a) == 1) codesMs = a;
        if (sscanf(line, "niveau %x %d", &a, &s[0]) == 2) { levelKey = a; levelRank = s[0]; }
        else if (sscanf(line, "fin %u", &a) == 1) endMs = a;
        else if (sscanf(line, "perte %u", &a) == 1) lostMs = a;         /* the big file closed behind the game, as sleep might */
        else if (sscanf(line, "etape %u %d %u", &a, &s[0], &b) == 3) { stepRank = a; stepSlot = s[0]; stepMs = b; }   /* save so long after the n-th level */
        else if (!strncmp(line, "textures32", 10)) VIT_gi_Textures32 = 1;
        else if (!strncmp(line, "passes", 6)) { VIT_gi_Passes = 1; pf_fuse_passes = 0; }
        else if (sscanf(line, "puce %u", &a) == 1) { pf_gpu_old = a; VIT_gi_BlurFull = (a & 16384) != 0; VIT_gi_BlurFollowed = (a & 8388608) != 0; }      /* gxm_render.cpp, lighten */
        else if (!strncmp(line, "flous", 5)) VIT_gi_BlurBoth = 1;
        else if (!strncmp(line, "soleil", 6)) VIT_gi_SunForce = 1;
        else if (!strncmp(line, "puces ", 6))
        {
            char* p = line + 6; char* end;
            for (chipCount = 0; chipCount < 12; p = end) { const long v = strtol(p, &end, 10); if (end == p) break; chips[chipCount++] = (int)v; }
        }
        else if (sscanf(line, "son_brut %u", &a) == 1) SPL_gi_LimitOff = (int)a;    /* sndplatform.c */
        else if (sscanf(line, "equipe %u", &a) == 1) VIT_gi_Equipe = a;      /* equipe.c */
        else if (sscanf(line, "photo %u", &a) == 1) photoMs = a;
        else if (pilotLine(line)) ;
        else if (sscanf(line, "son %u %u", &a, &b) == 2) { soundMs = a; soundWanted = b * 96000; }
        else if (sscanf(line, "video %u %x", &a, &b) == 2) { videoMs = a; videoId = b; }
        else if (sscanf(line, "film %u %u", &a, &b) == 2) { filmMs = a; filmCount = b; }
        else if (cardCount < 8 && (sscanf(line, "sauve %u %d", &a, &s[0]) == 2 || sscanf(line, "charge %u %d", &a, &s[0]) == 2))
        {
            cards[cardCount].ms = a; cards[cardCount].slot = s[0]; cards[cardCount++].load = line[0] == 'c';
        }
        else if (keyCount < MAX_KEYS
                 && sscanf(line, "touche %u %u %x %d %d %d %d", &a, &b, &c, &s[0], &s[1], &s[2], &s[3]) == 7)
        {
            keys[keyCount].from = a; keys[keyCount].to = b; keys[keyCount].buttons = c;
            for (a = 0; a < 4; a++) keys[keyCount].s[a] = (unsigned char)s[a];
            keyCount++;
        }
    }
    fclose(f);
    DBG_OutputDebugString("ESSAI: %d touches, niveau %08x au rang %d, fin %u ms\n", keyCount, levelKey, levelRank, endMs);
}

int VIT_Level(int key)
{
    load();
    if (++askedLevels == levelRank)
        key = (int)levelKey;
    currentLevel = (unsigned)key;
    DBG_OutputDebugString("ESSAI: %u ms, niveau %d = %08x\n", now_ms(), askedLevels, key);
    if (askedLevels == (int)stepRank && cardCount < 7)
    {
        cards[cardCount].ms = 0; cards[cardCount++].slot = stepSlot;                          /* at once, */
        cards[cardCount].ms = now_ms() + stepMs; cards[cardCount++].slot = stepSlot + 1;      /* and later */
    }
    return key;
}

/* -1 when nothing is simulated, else whether something is held. */
int VIT_Pad(unsigned char b[16], float* lx, float* ly, float* rx, float* ry)
{
    static const unsigned map[16] = { 0x4000, 0x2000, 0x8000, 0x1000, 0x100, 0x200, 0x400, 0x800, 1, 8, 2, 4, 0x10, 0x20, 0x40, 0x80 };
    unsigned ms, held = 0; int i, any = 0; unsigned char s[4] = { 128, 128, 128, 128 };

    load();
    if (!keyCount && !pilotMs)
        return -1;
    ms = now_ms();
    if (pilotMs && (ms >= pilotMs || goalsMs && ms >= goalsMs))
        held = pilot(ms, s);
    for (i = 0; i < keyCount; i++)
        if (ms >= keys[i].from && ms < keys[i].to) { held |= keys[i].buttons; memcpy(s, keys[i].s, 4); }
    for (i = 0; i < 16; i++) { b[i] = (held & map[i]) ? 0xFF : 0; any |= b[i]; }
    *lx = (s[0] - 128) / 128.0f; *ly = (128 - s[1]) / 128.0f; *rx = (s[2] - 128) / 128.0f; *ry = (128 - s[3]) / 128.0f;
    for (i = 0; i < 4; i++) any |= s[i] != 128;
    return any != 0;
}

/* The save machine, driven the way the scripts do. */

void AI_EvalFunc_SAVEValidate_C(void);
void AI_EvalFunc_SAVESaveSlot_C(int slot, int world, int entrance);
void AI_EvalFunc_SAVELoadSlot_C(int slot);
int  INO_i_SavGetCardStatus(int slot, int* buttons);

static unsigned saveSum(void)
{
    unsigned h = 2166136261u; int i;
    for (i = 0; i < AI_gi_SaveBufferSize; i++) h = (h ^ (unsigned char)AI_gpc_SaveBuffer[i]) * 16777619u;
    return h;
}

static void cardTest(void)
{
    int i, status;
    for (i = 0; i < cardCount; i++)
    {
        if (cards[i].step == 2 || now_ms() < cards[i].ms || !AI_gpc_SaveBuffer)
            continue;
        status = INO_i_SavGetCardStatus(0, NULL);
        if (status == -1)
            return;
        if (cards[i].step == 0)
        {
            if (cards[i].load) { memset(AI_gpc_SaveBuffer, 0x55, AI_gi_SaveBufferSize); AI_EvalFunc_SAVELoadSlot_C(cards[i].slot); }
            else { AI_EvalFunc_SAVEValidate_C(); AI_EvalFunc_SAVESaveSlot_C(cards[i].slot, (int)currentLevel, 0); }
            cards[i].step = 1;
            return;
        }
        cards[i].step = 2;
        DBG_OutputDebugString("ESSAI: %u ms, %s %d finie, etat %d, %d octets, somme %08x\n", now_ms(),
                              cards[i].load ? "charge" : "sauve", cards[i].slot, status, (int)AI_gi_SaveBufferSize, saveSum());
    }
}

/* The mix SDL is about to send, kept in memory and written once complete. */
unsigned SPL_u_Device(void);
static short*            sound;
static volatile unsigned soundCount;
static tMixLimit        soundTold;

static void SDLCALL soundMix(void* user, const SDL_AudioSpec* spec, float* data, int bytes)
{
    static tMixLimit told = { 0, 0.0f, 1.0f };
    unsigned i, n = (unsigned)bytes / sizeof(float);

    (void)user; (void)spec;
    SPL_Mix(data, (int)n, &told);
    soundTold = told;
    for (i = 0; i < n && soundCount < soundWanted; i++)
    {
        const float v = data[i] < -1.0f ? -1.0f : data[i] > 1.0f ? 1.0f : data[i];
        sound[soundCount++] = (short)(v * 32767.0f);
    }
}

static void soundTest(void)
{
    static int done;
    FILE*      f;

    if (done || !soundWanted || now_ms() < soundMs || !SPL_u_Device())
        return;
    if (!sound)
    {
        sound = (short*)malloc(soundWanted * sizeof(short));
        if (!sound || !SDL_SetAudioPostmixCallback(SPL_u_Device(), soundMix, NULL))
        {
            DBG_OutputDebugString("ESSAI: son impossible (%s)\n", SDL_GetError());
            done = 1;
        }
        return;
    }
    if (soundCount < soundWanted)
        return;
    done = 1;
    SPL_MixedOn();
    f = fopen(VIT_DATA "son.raw", "wb");
    if (f)
    {
        fwrite(sound, sizeof(short), soundCount, f);
        fclose(f);
    }
    DBG_OutputDebugString("ESSAI: %u ms, son.raw %u echantillons, pointe %.2f, %u au-dessus du maximum, volume au plus bas %.2f\n", now_ms(), soundCount,
                          soundTold.peak, soundTold.over, soundTold.least);
    free(sound);
}

void GFX_FS_VideoStart(int videoId);

static void filmTest(void)
{
    if (videoId && now_ms() >= videoMs)
    {
        const unsigned id = videoId;

        videoId = 0;
        GFX_FS_VideoStart((int)id);
        DBG_OutputDebugString("ESSAI: %u ms, video %08x demandee\n", now_ms(), id);
    }
    if (filmCount && now_ms() >= filmMs)
    {
        tVideoStream* film = VID_pst_OpenFile("BGEMakingOf.bik", 1);
        unsigned      n = 0, sound = 0, wanted = filmCount;
        static char   pcm[8192];
        SceInt64      t = sceKernelGetSystemTimeWide();
        char*         picture;
        int           w, h, got;
        FILE*         f;

        filmCount = 0;
        if (!film)
        {
            DBG_OutputDebugString("ESSAI: film absent ou illisible\n");
            return;
        }
        w = VID_i_Width(film); h = VID_i_Height(film);
        picture = (char*)malloc((size_t)w * h * 4);
        while (picture && n < wanted && VID_b_DecodeFrame(film))
        {
            VID_CopyToBuffer(film, picture, w * 4, h, 0);
            while ((got = VID_i_SoundRead(film, pcm, sizeof(pcm))) > 0) sound += (unsigned)got;
            VID_NextFrame(film);
            n++;
        }
        t = sceKernelGetSystemTimeWide() - t;
        f = fopen(VIT_DATA "film.raw", "wb");
        if (f && picture) fwrite(picture, 4, (size_t)w * h, f);
        if (f) fclose(f);
        DBG_OutputDebugString("ESSAI: film %dx%d, %u images en %u ms, son %d Hz %d voies %u octets\n", w, h, n,
                              (unsigned)(t / 1000), VID_i_SoundRate(film), VID_i_SoundChannels(film), sound);
        free(picture);
        VID_Close(film);
    }
}

/* With a file "effets.txt" beside the game's data, the screen effects are left out for 5 s, then back for 5 s, and so on:
   what they cost is in the log, what they do to the picture is on the screen. */
static void effectsTest(void)
{
    extern int ECAM_gi_NoAfterEffects, PC_AE_MASTER; extern float motionBlurFactor, brightnessParam, colorBalanceParam1;
    static int asked = -1, last = -1; int off;

    if (asked < 0) { FILE* f = fopen(VIT_DATA "effets.txt", "r"); asked = f != NULL; if (f) fclose(f); }
    if (!asked) return;
    off = now_ms() / 5000 & 1;
    if (off != last) DBG_OutputDebugString("EFFETS %s, 0x%x, trainee %.2f, luminosite %.2f, contraste %.2f\n", off ? "sans" : "avec",
                                           PC_AE_MASTER, motionBlurFactor, brightnessParam, colorBalanceParam1);
    ECAM_gi_NoAfterEffects = off; last = off;
}

/* Around the present and the frame limiter: from the end of one to the start of the next is the game's own work. */
static SceInt64 resumed;

/* 1: the new way of whatever is being compared, 0: the old one. By turns, 2 s each, with MESURE_ALTERNE only. */
int VIT_gi_Ab = 1;

#ifdef MESURE_AB
#include <time.h>
#include "../mesure.h"
unsigned MES_gu_Us[MES_COUNT], MES_gu_Calls[MES_COUNT], MES_gu_Lit; int MES_gi_Phase = -1;
extern unsigned g_slotWaitUs;           /* gxm_render.cpp */
static unsigned phaseSince; static SceUID gameThread;

int MES_b_Game(void) { return sceKernelGetThreadId() == gameThread; }

void MES_Phase(int what)
{
    const unsigned t = MES_Now();

    if (MES_gi_Phase >= 0) { MES_gu_Us[MES_gi_Phase] += t - phaseSince; MES_gu_Calls[MES_gi_Phase]++; }
    MES_gi_Phase = what; phaseSince = t;
}

static const char* const posts[MES_COUNT] = { "logique", "scripts", "affichage", "scripts affichage", "couleurs", "lumieres", "peau", "normales",
    "ombres", "matieres", "eau", "triee", "equipe", "lancement", "attente", "sons", "journal", "place",
    "ombres calcul", "ombres tri", "ombres dessin", "ombres rendu",
    "dessin triangles", "dessin couleurs", "dessin sommets", "dessin envoi t", "dessin envoi i", "dessin etats", "sons lecture", "sons decodage",
    "suite sons", "suite textures", "sons ordres" };
unsigned MES_gu_N[NB_COUNT];
static const char* const nombres[NB_COUNT] = { "ombres posees", "sommets", "triangles", "gardes", "sans triangle", "ecartables", "envois", "rangees",
    "dessins t", "triangles t", "dessins i", "flux i", "sommets colories" };

#ifdef MESURE_ALTERNE
#define PERIOD 16000000                 /* four turns of each */
#else
#define PERIOD 5000000
#endif
#define SLOW 10
typedef struct { unsigned ms, whole, work, cpu, runs, us[MES_COUNT]; int way; } tMes_Picture;

/* Longer than DBG_OutputDebugString allows, and to the file only. */
static void long_line(char* line, int size, int at)
{
    char stamp[16]; const time_t now = time(NULL); const struct tm* t = localtime(&now);

    if (at > size - 2) at = size - 2;
    line[at] = '\n'; line[at + 1] = 0;
    snprintf(stamp, sizeof(stamp), "[%02d:%02d:%02d] ", t->tm_hour, t->tm_min, t->tm_sec);
    memcpy(line, stamp, 11);
    JRN_Write(line, 0);
}
#define ADD(...) do { if (at < (int)sizeof(line)) at += snprintf(line + at, sizeof(line) - at, __VA_ARGS__); } while (0)

/* Once a picture, just before it is shown: `t` now, `work` since the last one was. */
static void measure(SceInt64 t, unsigned work)
{
    static struct { unsigned frames, over, cpuMax, workMax, wholeMax; double cpu, work, whole, runs, lit, us[MES_COUNT], num[NB_COUNT]; unsigned max[MES_COUNT]; } sums[2];
    static tMes_Picture slow[SLOW]; static unsigned slowNum, slowSeen, left, leftMax, waited0;
    static SceInt64 before, since, turned; static SceUInt64 run0; static int skip;
    SceKernelThreadInfo info; tMes_Picture p; int i, v; char line[2600];

    if (!gameThread) gameThread = sceKernelGetThreadId();
    /* what is under way belongs to this picture up to here; VIT_AfterPresent starts it again */
    if (MES_gi_Phase >= 0) { MES_gu_Us[MES_gi_Phase] += (unsigned)t - phaseSince; phaseSince = (unsigned)t; }
    MES_gu_Us[MES_PLACE] = g_slotWaitUs - waited0; waited0 = g_slotWaitUs;

    memset(&info, 0, sizeof(info)); info.size = sizeof(info);
    if (sceKernelGetThreadInfo(gameThread, &info) < 0) info.runClocks = run0;
    p.ms = now_ms(); p.whole = (unsigned)(t - before); p.work = work; p.cpu = (unsigned)(info.runClocks - run0); p.way = VIT_gi_Ab;
    p.runs = MES_gu_Calls[MES_EQUIPE]; memcpy(p.us, MES_gu_Us, sizeof(p.us));
    run0 = info.runClocks;

    if (!before || !resumed || skip) { if (skip) skip--; }      /* after a line was written, or a change of way */
    else if (p.whole > 200000) { left++; if (p.whole > leftMax) leftMax = p.whole; }         /* a loading */
    else
    {
#define SUM(field, max, value) (sums[p.way].field += (value), (value) > sums[p.way].max ? (void)(sums[p.way].max = (value)) : (void)0)
        SUM(cpu, cpuMax, p.cpu); SUM(work, workMax, p.work); SUM(whole, wholeMax, p.whole);
        for (i = 0; i < MES_COUNT; i++) SUM(us[i], max[i], p.us[i]);
        for (i = 0; i < NB_COUNT; i++) sums[p.way].num[i] += MES_gu_N[i];
        sums[p.way].frames++; sums[p.way].runs += p.runs; sums[p.way].lit += MES_gu_Lit;
        if (p.work > 33300) sums[p.way].over++;
        if (p.whole > 40000)
        {
            int at = 0;

            slowSeen++;
            if (slowNum < SLOW) at = slowNum++;
            else { for (i = 1; i < SLOW; i++) if (slow[i].whole < slow[at].whole) at = i; if (slow[at].whole > p.whole) at = -1; }
            if (at >= 0) slow[at] = p;                          /* the ten longest */
        }
    }
    before = t;

    if (!since) since = t;
    if (t - since >= PERIOD)
    {
        since = t; skip = 1;
        for (v = 1; v >= 0; v--)
        {
            const double f = sums[v].frames ? sums[v].frames * 1000.0 : 1; int at = 11;

            if (!sums[v].frames) continue;
            ADD("MESURE %u ms, %s : %u images, %u au-dessus de 33,3 ms ; duree %.2f (max %.1f), travail %.2f (max %.1f), processeur %.2f (max %.1f) ; equipe %.0f fois, %.0f sommets eclaires",
                p.ms, v ? "nouveau" : "ancien", sums[v].frames, sums[v].over, sums[v].whole / f, sums[v].wholeMax / 1000.0, sums[v].work / f, sums[v].workMax / 1000.0,
                sums[v].cpu / f, sums[v].cpuMax / 1000.0, sums[v].runs * 1000.0 / f, sums[v].lit * 1000.0 / f);
            for (i = 0; i < MES_COUNT; i++) ADD(" | %s %.2f (%.1f)", posts[i], sums[v].us[i] / f, sums[v].max[i] / 1000.0);
            ADD(" ; nombres :");
            for (i = 0; i < NB_COUNT; i++) ADD(" %s %.1f,", nombres[i], sums[v].num[i] * 1000.0 / f);
            long_line(line, sizeof(line), at);
        }
        if (left || slowSeen)
        {
            int at = 11;
            ADD("MESURE ecartees : %u images de plus de 200 ms (la plus longue %.0f) ; lentes : %u de plus de 40 ms, %u ecrites", left, leftMax / 1000.0, slowSeen, slowNum);
            long_line(line, sizeof(line), at);
        }
        for (v = 0; v < (int)slowNum; v++)
        {
            int at = 11;
            ADD("LENTE %u ms, %s : duree %.1f, travail %.1f, processeur %.1f ; equipe %u fois", slow[v].ms, slow[v].way ? "nouveau" : "ancien",
                slow[v].whole / 1000.0, slow[v].work / 1000.0, slow[v].cpu / 1000.0, slow[v].runs);
            for (i = 0; i < MES_COUNT; i++) ADD(" | %s %.1f", posts[i], slow[v].us[i] / 1000.0);
            long_line(line, sizeof(line), at);
        }
        memset(sums, 0, sizeof(sums)); slowNum = slowSeen = left = leftMax = 0;
    }
#ifdef MESURE_ALTERNE
    if (t - turned >= 2000000) { turned = t; VIT_gi_Ab ^= 1; if (skip < 3) skip = 3; }      /* the first pictures fill what is kept */
#endif
    (void)turned;
    memset(MES_gu_Us, 0, sizeof(MES_gu_Us)); memset(MES_gu_Calls, 0, sizeof(MES_gu_Calls)); MES_gu_Lit = 0; memset(MES_gu_N, 0, sizeof(MES_gu_N));
}
#endif

static void codesTest(void)
{
    static int told;
    const struct sAI* const ai = WOR_gst_Universe.univAIInstance;
    const tAIVars* vars;
    int* flags;

    if (!codesMs || now_ms() < codesMs)
        return;
    vars = ai && ai->model ? ai->model->vars : NULL;
    if (!vars || !ai->instanceVarDataCurrent || vars->varNum != 140 || (vars->variables[66].variableArrayCount & 0x3fffffff) != 210)
    {
        if (!told++) DBG_OutputDebugString("ESSAI: codes impossibles (%u variables)\n", vars ? vars->varNum : 0);
        return;
    }
    flags = (int*)(ai->instanceVarDataCurrent + vars->variables[138].varOffset);      /* i_INV_CheatFlags */
    if (!told++) DBG_OutputDebugString("ESSAI: %u ms, codes au menu (%x)\n", now_ms(), *flags);
    *flags |= 128;
}

void VIT_BeforePresent(void)
{
    static SceInt64 windowStart, worked; static unsigned frames, total, worst; static SceUInt64 run0;
    const SceInt64 t = sceKernelGetSystemTimeWide(); SceKernelThreadInfo info;

    effectsTest();
    load();
    codesTest();
    if (photoMs && now_ms() >= photoMs) { photoMs = 0; VIT_gi_PhotoFile = 1; VIEWSNAP_Slot = 0; }     /* as the camera does */
    cardTest();
    soundTest();
    filmTest();
    if (resumed)
    {
        const unsigned us = (unsigned)(t - resumed);
        worked += us; frames++; if (us > worst) worst = us;
    }
#ifdef MESURE_AB
    measure(t, resumed ? (unsigned)(t - resumed) : 0);
#endif
    if (!windowStart)
        windowStart = t;
    if (t - windowStart >= 5000000 && frames)
    {
        const struct mallinfo m = mallinfo(); double cpu = 0, chip = 0; static unsigned chipUs, chipFrames;

        memset(&info, 0, sizeof(info)); info.size = sizeof(info);
        if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0)
        {
            cpu = (double)(info.runClocks - run0) / 1000.0 / frames;
            run0 = info.runClocks;
        }
        if (pf_gpu_frames != chipFrames)
            chip = (pf_gpu_us - chipUs) / 1000.0 / (pf_gpu_frames - chipFrames);      /* 0: too fast to be told */
        chipUs = pf_gpu_us; chipFrames = pf_gpu_frames;
        DBG_OutputDebugString("VITESSE %u ms: %.1f i/s, travail %.1f ms/image (max %.1f), processeur %.1f ms, puce %.1f ms, tas %u Ko, jeu %u sur %u Ko (haut %u)\n",
                              now_ms(), frames * 1e6 / (double)(t - windowStart), (double)worked / 1000.0 / frames,
                              worst / 1000.0, cpu, chip, (unsigned)(m.uordblks / 1024), MEM_gst_MemoryInfo.usedMemoryByEngine >> 10,
                              (unsigned)MEM_gst_MemoryInfo.memorySize >> 10,
                              (unsigned)((MEM_gst_MemoryInfo.nextFreeMemoryPointer - MEM_gst_MemoryInfo.memoryStartPointer) >> 10));
        if (chipCount)
        {
            static int turn;
            pf_gpu_old = chips[turn++ % chipCount];
            VIT_gi_BlurFull = (pf_gpu_old & 16384) != 0;
            VIT_gi_BlurFollowed = (pf_gpu_old & 8388608) != 0;
            DBG_OutputDebugString("PUCES: %d\n", pf_gpu_old);
        }
        if (lostMs && now_ms() >= lostMs) { lostMs = 0; DBG_OutputDebugString("ESSAI: gros fichier ferme expres\n"); FIO_LoseBig(); SPL_LoseFiles(); }
        windowStart = t; worked = 0; frames = 0; worst = 0;
    }
    if (++total == 300)
        DBG_OutputDebugString("VAU_READY\n");
    if (endMs && now_ms() >= endMs)
    {
        DBG_OutputDebugString("ESSAI: fin demandee\n");
        JRN_Flush();                /* leaving this way calls nothing of atexit */
        sceKernelExitProcess(0);
    }
}

void PROFIL_Tick(void) __attribute__((weak));   /* profiling build only: vita/controle/profil.c */
void GEO_ForgetKept(void);
#ifdef RELEVE
void VIT_Mark(unsigned value);      /* the sampler's: which second it is */
#endif
void VIT_AfterPresent(void) { GEO_ForgetKept(); if (PROFIL_Tick) PROFIL_Tick(); resumed = sceKernelGetSystemTimeWide();
#ifdef RELEVE
    VIT_Mark(now_ms() / 1000);
#endif
#ifdef MESURE_AB
    phaseSince = (unsigned)resumed;     /* showing the picture and waiting for the next are nobody's */
#endif
    JRN_Tick();
}
