/* The test pilot, for the Vita (essai.c) and the Windows reference: it reads the scripts' state and plays.
   The includer gives now_ms(). */
#include <string.h>
#include <stdio.h>
#include "../ai.h"
#include "../gameobject.h"
#include "../aiobjref.h"
#include "../world.h"
#include "../modifiers/photomodifier.h"
void AI_EvalFunc_OBJ_InfoPhotoPivotGet_C(struct sGameObjectMain* gao, Vec3* pivot);
BOOL AI_EvalFunc_OBJHasPhotoValue_C(struct sGameObjectMain* gao, int photoValue, int* result);
float sqrtf(float);

static unsigned listFar, pilotMs, calmMs, listMs, listUntil, goalsMs, crossOnly, flagsMs, lookStick;
static struct { unsigned key, ms; float at[3]; int known, chase; unsigned seen, hold; int flag; const void* model; } goals[64]; static int goalCount;

static tGameObjectMain* jade;
static unsigned look[16]; static int lookCount;   /* the objects its script names, once */
void AI_EvalFunc_OBJSetPos_C(struct sGameObjectMain* gao, Vec3* pos);
static struct { unsigned ms; char name[48]; float at[3]; int known; } leaps[24]; static int leapCount;   /* Jade put there at that time: a scripted object's name, or x,y,z */
static unsigned say[16][3]; static int sayCount;   /* sentences of the game to be written to the log: group, from, to */
static float chart[5];   /* a chart of the sea to be written once: x y to x y, by how much */
static float arcs[8][8]; static int arcCount;   /* the guards of the straits: x y, from and to how far, between which two marks */
static float shun[16][3]; static int shunCount, fast;   /* places the way must go round, x y radius; R held on the way */
#define AFLOAT (places[0].key != 0x71003F5A)
static int pilotLine(const char* line)
{
    unsigned a, b;

    if (leapCount < 24 && sscanf(line, "saute %u %47s", &leaps[leapCount].ms, leaps[leapCount].name) == 2)
    {
        leaps[leapCount].known = sscanf(leaps[leapCount].name, "%f,%f,%f", &leaps[leapCount].at[0], &leaps[leapCount].at[1], &leaps[leapCount].at[2]) == 3;
        leapCount++;
        return 1;
    }
    b = 0; if (sscanf(line, "pilote %u", &a) == 1) pilotMs = a;
    else if (sscanf(line, "liste %u %u", &a, &b) >= 1) { listMs = a; listFar = b ? b : 60; }   /* and how far */
    else if (shunCount < 16 && sscanf(line, "evite %f %f %f", &shun[shunCount][0], &shun[shunCount][1], &shun[shunCount][2]) == 3) shunCount++;
    else if (lookCount < 16 && sscanf(line, "voit %x", &a) == 1) look[lookCount++] = a;
    else if (arcCount < 8 && sscanf(line, "arc %f %f %f %f %f %f %f %f", &arcs[arcCount][0], &arcs[arcCount][1], &arcs[arcCount][2], &arcs[arcCount][3], &arcs[arcCount][4], &arcs[arcCount][5], &arcs[arcCount][6], &arcs[arcCount][7]) == 8) arcCount++;
    else if (sscanf(line, "plan %f %f %f %f %f", &chart[0], &chart[1], &chart[2], &chart[3], &chart[4]) == 5) {}
    else if (sayCount < 16 && sscanf(line, "texte %u %u %u", &say[sayCount][0], &say[sayCount][1], &say[sayCount][2]) == 3) sayCount++;
    else if (sscanf(line, "vite %u", &a) == 1) fast = a;
    else if (sscanf(line, "calme %u", &a) == 1) calmMs = a;
    else if (sscanf(line, "buts %u", &a) == 1) goalsMs = a;      /* the goals from then on, without the boss */
    else if (sscanf(line, "croix %u", &a) == 1) crossOnly = a;   /* the goals done: cross every so many ms, nothing else */
    else if (sscanf(line, "viseur %u", &a) == 1) lookStick = a;  /* 0: the photo mode with the left stick, 1: the right one */
    else if (sscanf(line, "drapeaux %u", &a) == 1) flagsMs = a;  /* the story flags that change from then on */
    else if (goalCount < 64 && sscanf(line, "chasse %x %u", &a, &b) == 2)   /* run after it and dive at it until it is gone */
    { goals[goalCount].key = a; goals[goalCount].chase = 1; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "photo %x %u", &a, &b) == 2)    /* R1 held, the view turned to it, cross once it is in it */
    { goals[goalCount].key = a; goals[goalCount].chase = 2; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "colle %x %u", &a, &b) == 2)    /* right against it, cross all the while */
    { goals[goalCount].key = a; goals[goalCount].chase = 5; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "animaux %u", &b) == 1)         /* a photo of each kind of animal, until the bill is paid */
    { goals[goalCount].chase = 4; goals[goalCount].known = 1; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "tient %x %u", &a, &b) == 2)    /* these buttons held, cross now and then */
    { goals[goalCount].hold = a; goals[goalCount].chase = 3; goals[goalCount].known = 1; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "lecteur %x %u", &a, &b) == 2)  /* against an MDisk reader: up, then cross, over and over */
    { goals[goalCount].key = a; goals[goalCount].chase = 6; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "va %x %u", &a, &b) == 2)       /* walks there, no button, and straight on to the next goal */
    { goals[goalCount].key = a; goals[goalCount].chase = 8; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "carte %x %u", &a, &b) == 2)    /* the same, sounding the ground and the walls (for a PC) */
    { goals[goalCount].key = a; goals[goalCount].chase = 10; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "la %f %f %f %u", &goals[goalCount].at[0], &goals[goalCount].at[1], &goals[goalCount].at[2], &b) == 4)
    { goals[goalCount].known = 1; goals[goalCount].chase = 11; goals[goalCount++].ms = b * 1000; }   /* walks to a fixed place */
    else if (goalCount < 64 && sscanf(line, "pres %f %f %f %u", &goals[goalCount].at[0], &goals[goalCount].at[1], &goals[goalCount].at[2], &b) == 4)
    { goals[goalCount].known = 1; goals[goalCount].key = 1; goals[goalCount].chase = 11; goals[goalCount++].ms = b * 1000; }   /* the same, to the metre even afloat: pushes on a door until it opens */
    else if (goalCount < 64 && sscanf(line, "conduit %x", &a) == 1)            /* from here on another body is walked: a vehicle; 71003f5a is Jade */
    { goals[goalCount].key = a; goals[goalCount].chase = 12; goals[goalCount++].ms = 1; }
    else if (goalCount < 64 && sscanf(line, "tire %x %u", &a, &b) == 2)        /* at whatever runs that object's script (its copies have no key), cross all the while */
    { goals[goalCount].key = a; goals[goalCount].chase = 14; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "appuie %x %u", &a, &b) == 2)     /* this button now and then, nothing else */
    { goals[goalCount].hold = a; goals[goalCount].chase = 13; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "attend %u", &b) == 1)            /* nothing pressed */
    { goals[goalCount].chase = 13; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "route %x %u", &a, &b) == 2)    /* the same by the game's own waypoints */
    { goals[goalCount].key = a; goals[goalCount].chase = 9; goals[goalCount++].ms = b * 1000; }
    else if (goalCount < 64 && sscanf(line, "pousse %x %u", &a, &b) == 2)   /* straight at it whatever is in the way: that pushes */
    { goals[goalCount].key = a; goals[goalCount].chase = 7; goals[goalCount++].ms = b * 1000; }
    else if (goalCount && sscanf(line, "jusqua %u", &a) == 1) goals[goalCount - 1].flag = a;   /* that goal is over once the story flag is set */
    else if (goalCount < 64 && sscanf(line, "but %x %u", &a, &b) == 2) { goals[goalCount].key = a; goals[goalCount++].ms = b * 1000; }
    else return 0;
    return 1;
}

/* The cave boss (Monstroplante_socle, variables of 3D0028F2 in the order its source notes, less one): Jade starts in its cage and charges her way out;
   a charge stuns it, and only a blow while it is stunned counts. Four of them win. */
enum { BOSS_BLOWS = 6, BOSS_NET = 30, BOSS_CAGED = 36, BOSS_STUNNED = 40, BOSS_PEARL = 63 };
static struct { int stunned, caged, blows; unsigned seen; float at[3]; } boss = { -1, -1, -1, 0 };

/* Where Jade, the camera and the pearl are. */
static struct { unsigned key; float at[3]; unsigned seen; } places[3] = { { 0x71003F5A }, { 0x71003F56 }, { 0 } };   /* the pearl has no key: the boss holds it */

static float sight[3];   /* the camera's */
static struct { float at[3], sight[3]; unsigned seen; } eye;   /* _PJ_Camera_Speciale: the photo mode looks through it */
static struct { unsigned key; int kind, tried, fast, hidden, good, why; float at[3]; unsigned seen; } beasts[96]; static int beastCount;
static unsigned story[192]; static int album[90], money = -1;
static unsigned aiming;   /* when the view was last being turned */

static int in_album(int kind) { int j; for (j = 0; j < 70; j++) if (album[j] && (album[j] & 255) == kind) return 1; return 0; }
static int album_count(void) { int j, n = 0; for (j = 0; j < 70; j++) n += album[j] != 0; return n; }

void VIT_Script(struct sAI* ai)
{
    const tGameObjectMain* me = AI_gpst_CurrentGameObject;
    int                    i;
    const tAIVars* vars = ai->model->vars;
    int            stunned, caged, blows;

    if (!pilotMs || ai == WOR_gst_Universe.univAIInstance)   /* the universe has no object: the current one is left from the picture before, maybe freed */
        return;
    for (i = 0; me && me->matrices && i < 3; i++)
        if (places[i].key && (unsigned)me->gaoKey == places[i].key)
        {
            memcpy(places[i].at, &me->matrices->Pos, sizeof(places[i].at));
            places[i].seen = now_ms();
            if (i == 1) memcpy(sight, &me->matrices->v2, sizeof(sight));
        }
    for (i = 0; me && me->matrices && i < leapCount; i++)
    {
        if (!leaps[i].known && me->gaoName && !strncmp(me->gaoName, leaps[i].name, strlen(leaps[i].name)))
        {
            memcpy(leaps[i].at, &me->matrices->Pos, sizeof(leaps[i].at)); leaps[i].known = 1;
        }
        if (leaps[i].ms && leaps[i].known && (unsigned)me->gaoKey == places[0].key && now_ms() >= leaps[i].ms)
        {
            tGameObjectMain* j = (tGameObjectMain*)me;
            Vec3 to;

            to.x = leaps[i].at[0] + 0.8f; to.y = leaps[i].at[1]; to.z = leaps[i].at[2] + 0.5f;
            AI_EvalFunc_OBJSetPos_C((struct sGameObjectMain*)j, &to);      /* what scripts call: the collisions are told, or they put her back */
            DBG_OutputDebugString("ESSAI: %u ms, saut vers %s %.1f %.1f %.1f\n", now_ms(), leaps[i].name, leaps[i].at[0], leaps[i].at[1], leaps[i].at[2]);
            leaps[i].ms = 0;
        }
    }
    if (me && me->matrices && (unsigned)me->gaoKey == 0x9E0007E2)
    {
        memcpy(eye.at, &me->matrices->Pos, sizeof(eye.at)); for (i = 0; i < 3; i++) eye.sight[i] = -(&me->matrices->v2.x)[i];   /* a camera's v2 points backwards */
        eye.seen = now_ms();
    }
    if (me && me->matrices)
    {
        struct sModifier* m = GAO_ModifierPhoto_Get((struct sGameObjectMain*)me, 0);
        const tPhotoMdfStruct* p = m ? (const tPhotoMdfStruct*)m->mdfPrivateDataPtr : 0;

        if (p && p->mission == 4)
        {
            for (i = 0; i < beastCount && beasts[i].key != (unsigned)me->gaoKey; i++) {}
            if (i < 96)
            {
                Vec3 v;
                AI_EvalFunc_OBJ_InfoPhotoPivotGet_C((struct sGameObjectMain*)me, &v);
                {   /* a bird in flight leads over the cliff */
                    const float dx = v.x - beasts[i].at[0], dy = v.y - beasts[i].at[1], dt = (now_ms() - beasts[i].seen) / 1000.0f;
                    beasts[i].fast = i < beastCount && dx * dx + dy * dy > 9.0f * dt * dt;
                }
                beasts[i].good = beasts[i].why = 0;
                if (aiming && now_ms() - aiming < 1000)   /* would the game take its photo? */
                    beasts[i].good = AI_EvalFunc_OBJHasPhotoValue_C((struct sGameObjectMain*)me, -1, &beasts[i].why) != 0;
                beasts[i].hidden = (me->flags2 & 0x600000) != 0;
                memcpy(beasts[i].at, &v, sizeof(beasts[i].at)); beasts[i].seen = now_ms();
                if (i == beastCount)
                {
                    beastCount++; beasts[i].key = me->gaoKey; beasts[i].kind = p->info & 255;
                    DBG_OutputDebugString("ANIMAL %08x espece %d en %.1f %.1f %.1f %s\n", me->gaoKey, p->info, v.x, v.y, v.z, me->gaoName);
                }
            }
        }
    }
    for (i = 0; me && me->matrices && i < goalCount; i++)
        if (goals[i].key && ((unsigned)me->gaoKey == goals[i].key || (goals[i].chase == 14 && goals[i].model == ai->model)))
        {
            if (!goals[i].model && goals[i].chase == 14) DBG_OutputDebugString("ESSAI: %u ms, cible %08x vue\n", now_ms(), me->gaoKey);
            goals[i].model = ai->model;
            if (goals[i].chase == 14 && vars && ai->instanceVarDataCurrent)   /* its strength: the numbers that start at 10 and go down by blows */
            {
                static struct { const void* ai; float was[512]; } copies[4]; int j, c;

                for (c = 0; c < 3 && copies[c].ai && copies[c].ai != ai; c++) {}
                for (j = 0; j < 512 && j * 4 + 4 <= (int)vars->varFullSizeToAlloc; j++)
                {
                    int n, m; float f; memcpy(&f, ai->instanceVarDataCurrent + j * 4, 4); memcpy(&n, &f, 4); memcpy(&m, &copies[c].was[j], 4);
                    if (copies[c].ai == ai && f < copies[c].was[j] && copies[c].was[j] >= 1.0f && copies[c].was[j] <= 10.0f && f > -9.0f && f == (int)(f * 4) / 4.0f && copies[c].was[j] - f > 0.4f)
                        DBG_OutputDebugString("ESSAI: %u ms, cible %d : nombre %d, %.2f puis %.2f\n", now_ms(), c, j, copies[c].was[j], f);
                    if (copies[c].ai == ai && m > 1 && m < 30 && n == m - 1) DBG_OutputDebugString("ESSAI: %u ms, cible %d : entier %d, %d puis %d\n", now_ms(), c, j, m, n);
                    copies[c].was[j] = f;
                }
                copies[c].ai = ai;
            }
            memcpy(goals[i].at, &me->matrices->Pos, sizeof(goals[i].at));
            goals[i].known = 1; goals[i].seen = now_ms();
        }
    if (me && (unsigned)me->gaoKey == places[0].key) jade = (tGameObjectMain*)me;
    for (i = 0; me && vars && ai->instanceVarDataCurrent && i < lookCount; i++)
        if (look[i] == (unsigned)me->gaoKey)
        {
            unsigned v, k;

            look[i] = 1;
            for (v = 0; v < vars->varNum; v++)
                for (k = 0; vars->variables[v].variableType >= 0 && AI_gast_Types[vars->variables[v].variableType].funcid == 0x28 && k < (vars->variables[v].variableArrayCount & 0x3fffffff); k++)
                {
                    const tGameObjectMain* o = AI_p_ObjFromRef(*(const tAIObjRef*)(ai->instanceVarDataCurrent + vars->variables[v].varOffset + 4 * (vars->variables[v].variableArrayCount >> 30) + 4 * k));
                    if (o && !OBJ_b_SlotIsUnresolved((tGameObjectMain*)o) && o->matrices) DBG_OutputDebugString("VOIT %08x : %u.%u = %08x %.1f %.1f %.1f %s\n", me->gaoKey, v, k, o->gaoKey, o->matrices->Pos.x, o->matrices->Pos.y, o->matrices->Pos.z, o->gaoName);
                }
        }
    if (listMs && me && me->matrices && now_ms() >= listMs)
    {
        const float x = me->matrices->Pos.x - places[0].at[0], y = me->matrices->Pos.y - places[0].at[1], z = me->matrices->Pos.z - places[0].at[2];

        /* One turn of the objects: from Jade to Jade. */
        if ((unsigned)me->gaoKey == places[0].key) { if (listUntil) listMs = 0; listUntil = 1; }
        if (listMs && listUntil && x * x + y * y + z * z < (float)listFar * listFar)
            DBG_OutputDebugString("OBJET %08x %.1f %.1f %.1f %.1f %s\n", me->gaoKey, sqrtf(x * x + y * y + z * z),
                                  me->matrices->Pos.x, me->matrices->Pos.y, me->matrices->Pos.z, me->gaoName);
    }
    if (flagsMs && me && (unsigned)me->gaoKey == places[0].key && WOR_gst_Universe.univAIInstance)
    {
        const struct sAI* u = WOR_gst_Universe.univAIInstance; const tAIVars* uv = u->model->vars;
        static unsigned before[192]; static int known;
        const unsigned* now = (const unsigned*)(u->instanceVarDataCurrent + uv->variables[121].varOffset + 4 * (uv->variables[121].variableArrayCount >> 30));

        if (uv->varNum == 140 && (uv->variables[121].variableArrayCount & 0x3fffffff) == 192 && memcmp(before, now, sizeof(before)))
        {
            for (i = 0; known && now_ms() >= flagsMs && i < 192 * 32; i++)
                if ((before[i >> 5] ^ now[i >> 5]) >> (i & 31) & 1)
                    DBG_OutputDebugString("DRAPEAU %u ms, %d = %u\n", now_ms(), i, now[i >> 5] >> (i & 31) & 1);
            memcpy(before, now, sizeof(before)); known = 1;
            memcpy(story, now, sizeof(story));
        }
        if (uv->varNum == 140 && (uv->variables[93].variableArrayCount & 0x3fffffff) == 90)
        {
            const int cash = *(const int*)(u->instanceVarDataCurrent + uv->variables[119].varOffset);

            memcpy(album, u->instanceVarDataCurrent + uv->variables[93].varOffset + 4 * (uv->variables[93].variableArrayCount >> 30), sizeof(album));
            if (cash != money) DBG_OutputDebugString("ARGENT %u ms, %d\n", now_ms(), cash);
            money = cash;
        }
    }
    if (!vars || !ai->instanceVarDataCurrent || vars->varNum != 80
        || (vars->variables[BOSS_NET].variableArrayCount & 0x3fffffff) != 100)
        return;
#define BOSS(i) (*(const int*)(ai->instanceVarDataCurrent + vars->variables[i].varOffset))
    if (!me || !me->matrices || !BOSS(BOSS_PEARL))
        return;                          /* the cutscenes have a copy of it, without the pearl */
    stunned = BOSS(BOSS_STUNNED); caged = BOSS(BOSS_CAGED); blows = BOSS(BOSS_BLOWS);
    {
        const tGameObjectMain* pearl = AI_p_ObjFromRef(*(const tAIObjRef*)(ai->instanceVarDataCurrent + vars->variables[BOSS_PEARL].varOffset));

        if (pearl && pearl->matrices)
        {
            memcpy(places[2].at, &pearl->matrices->Pos, sizeof(places[2].at));
            places[2].seen = now_ms();
        }
    }
    if (stunned != boss.stunned || caged != boss.caged || blows != boss.blows)
        DBG_OutputDebugString("ESSAI: %u ms, boss (%u variables) etourdi %d, cage %d, coups %d\n", now_ms(), vars->varNum, stunned, caged, blows);
    boss.stunned = stunned; boss.caged = caged; boss.blows = blows; boss.seen = now_ms();
    if (me && me->matrices)
        memcpy(boss.at, &me->matrices->Pos, sizeof(boss.at));
}

/* The stick towards a place, up being away from the camera; how far it is. */
static int straight;   /* no going round */
static float walk(const float* to, unsigned char s[4], unsigned ms)
{
    const float fx = places[0].at[0] - places[1].at[0], fy = places[0].at[1] - places[1].at[1];
    const float dx = to[0] - places[0].at[0], dy = to[1] - places[0].at[1], d = sqrtf(dx * dx + dy * dy);
    const float n = sqrtf(fx * fx + fy * fy) * d + 1e-6f;
    static unsigned told;

    s[0] = (unsigned char)(128.0f + 127.0f * (dx * fy - dy * fx) / n);
    s[1] = (unsigned char)(128.0f - 127.0f * (dx * fx + dy * fy) / n);
    {   /* against a wall: a second along it, one side then the other */
        static float at[2]; static unsigned moved, aside; static int side = 1;
        const float mx = places[0].at[0] - at[0], my = places[0].at[1] - at[1];

        if (ms - moved > 5000 || mx * mx + my * my > 0.25f) { at[0] = places[0].at[0]; at[1] = places[0].at[1]; moved = ms; }
        else if (ms - moved > 1500 && ms >= aside) { aside = ms + 1200; side = -side; moved = ms; }
        if (ms < aside && !straight)
        {
            const unsigned char x = s[0];
            s[0] = (unsigned char)(side > 0 ? s[1] : 255 - s[1]); s[1] = (unsigned char)(side > 0 ? 255 - x : x);
        }
    }
    if (ms - told > 2000)
    {
        told = ms;
        DBG_OutputDebugString("ESSAI: %u ms, but a %.1f m\n", ms, d);
    }
    return d;
}

/* The waypoints the companions walk by: all the networks of the level, tied together where they pass close by. */
static struct { const tGameObjectMain* gao; float at[3], cost; int from, done; } wps[1024]; static int wpCount;
static float trail[256][3]; static int trailCount, trailAt;


static float apart(const float* a, const float* b)
{
    const float x = a[0] - b[0], y = a[1] - b[1], z = (a[2] - b[2]) * 3.0f;
    return sqrtf(x * x + y * y + z * z);
}

static int waypoint(const tGameObjectMain* g)
{
    int i;
    if (!g || OBJ_b_SlotIsUnresolved((tGameObjectMain*)g) || !g->matrices) return -1;
    for (i = 0; i < wpCount && wps[i].gao != g; i++) {}
    if (i == wpCount && wpCount < 1024) { wps[i].gao = g; memcpy(wps[i].at, &g->matrices->Pos, sizeof(wps[i].at)); wpCount++; }
    return i < 1024 ? i : -1;
}

static void findTrail(const float* to)
{
    const tWayAllNetworks* all = WOR_gpst_CurrentWorld ? WOR_gpst_CurrentWorld->wayPtr : 0;
    static const void* listed;
    int i, j, k, first = -1, last = -1;

    wpCount = trailCount = trailAt = 0;
    for (i = 0; all && all->networks && i < all->networkNum; i++)
        if (all->networks[i]) waypoint(all->networks[i]->gao);
#define EACH_LINK(w) if (wps[w].gao->extended && wps[w].gao->extended->way) \
        for (j = 0; j < (int)wps[w].gao->extended->way->wayElemNum; j++) \
            for (k = 0; k < wps[w].gao->extended->way->wayElems[j].num; k++)
#define LINK(w) wps[w].gao->extended->way->wayElems[j].innerElems[k]
    for (i = 0; i < wpCount; i++)
        EACH_LINK(i) waypoint(LINK(i).gao);
    for (i = 0; i < wpCount; i++)
    {
        wps[i].cost = 1e9f; wps[i].from = -1; wps[i].done = 0;
        if (first < 0 || apart(wps[i].at, places[0].at) < apart(wps[first].at, places[0].at)) first = i;
        if (last < 0 || apart(wps[i].at, to) < apart(wps[last].at, to)) last = i;
        if (listed != all) DBG_OutputDebugString("POINT %d %08x %.1f %.1f %.1f %s\n", i, wps[i].gao->gaoKey, wps[i].at[0], wps[i].at[1], wps[i].at[2], wps[i].gao->gaoName);
    }
    listed = all;
    if (first < 0) return;
    wps[first].cost = 0;
    for (;;)
    {
        int best = -1;
        for (i = 0; i < wpCount; i++) if (!wps[i].done && wps[i].cost < 1e8f && (best < 0 || wps[i].cost < wps[best].cost)) best = i;
        if (best < 0 || best == last) break;
        wps[best].done = 1;
        EACH_LINK(best)
        {
            const int w = waypoint(LINK(best).gao);
            const float c = w < 0 ? 0 : wps[best].cost + apart(wps[best].at, wps[w].at) * (LINK(best).capa ? 3.0f : 1.0f);
            if (w >= 0 && c < wps[w].cost) { wps[w].cost = c; wps[w].from = best; }
        }
        for (i = 0; i < wpCount; i++)
        {
            const float d = apart(wps[best].at, wps[i].at), c = wps[best].cost + 2.0f * d;
            if (d < 4.0f && c < wps[i].cost) { wps[i].cost = c; wps[i].from = best; }
        }
    }
    if (wps[last].cost > 1e8f) { DBG_OutputDebugString("ESSAI: route : pas de chemin de %d a %d (%d points)\n", first, last, wpCount); return; }
    for (i = last, j = 0; i >= 0; i = wps[i].from) j++;
    if (j > 127) return;
    trailCount = j;
    for (i = last; i >= 0; i = wps[i].from) memcpy(trail[--j], wps[i].at, sizeof(trail[0]));
    for (i = 0; i < trailCount; i++) DBG_OutputDebugString("ESSAI: route %d/%d par %.1f %.1f %.1f\n", i, trailCount, trail[i][0], trail[i][1], trail[i][2]);
}

#ifndef __vita__
/* The way over the ground, from Jade's feet: a wall is what a ray meets at the knee and at the chest, a step what one finds
   going down. Best first; stops at the nearest it can get. */
struct sGameObjectMain* AI_EvalFunc_COLRayObjectDist_C(struct sGameObjectMain* gao, Vec3* rayV1, Vec3* rayV2, float rayF1, int flagMustHave, int flagMustNothave, int whatToTest, int castKind);
static float CELL = 0.4f;   /* on the water 5 m, at its height */
#define CELLS 400000
static struct { float at[3], cost, left; int from, next; char done; } ground[CELLS]; static int groundHash[65536], groundCount;

static int groundAt(float x, float y, float z)
{
    const int ix = (int)(x / CELL + 5000.5f), iy = (int)(y / CELL + 5000.5f), iz = (int)(z / 0.8f + 500.5f);
    const unsigned h = (ix * 73856093u ^ iy * 19349663u ^ iz * 83492791u) >> 7 & 65535;
    int i;
    for (i = groundHash[h] - 1; i >= 0; i = ground[i].next - 1)
        if ((int)(ground[i].at[0] / CELL + 5000.5f) == ix && (int)(ground[i].at[1] / CELL + 5000.5f) == iy && (int)(ground[i].at[2] / 0.8f + 500.5f) == iz) return i;
    if (groundCount == CELLS) return -1;
    i = groundCount++; memset(&ground[i], 0, sizeof(ground[i]));
    ground[i].at[0] = x; ground[i].at[1] = y; ground[i].at[2] = z; ground[i].cost = 1e9f; ground[i].next = groundHash[h]; groundHash[h] = i + 1;
    return i;
}

static void soundGround(const float* to)
{
    static int heap[CELLS * 8]; int heapCount = 0, best = 0, i, j, rounds = 0; Vec3 v, d;

    CELL = AFLOAT ? (apart(places[0].at, to) > 1200.0f ? 12.0f : 5.0f) : 0.4f;   /* the open sea is five kilometres wide */
    groundCount = trailCount = trailAt = 0; memset(groundHash, 0, sizeof(groundHash));
    if (!jade) return;
    while (sayCount && CELL > 6)
        for (sayCount--; say[sayCount][1] <= say[sayCount][2]; say[sayCount][1]++)
        {
            char* AI_EvalFunc_TEXTToString_C(struct sTextGet* textRef); struct { int key; unsigned idx; } t;
            t.key = (int)say[sayCount][0]; t.idx = say[sayCount][1];
            DBG_OutputDebugString("TEXTE %u %u : %.300s\n", say[sayCount][0], t.idx, AI_EvalFunc_TEXTToString_C((struct sTextGet*)&t));
        }
    if (AFLOAT && chart[4] > 0 && CELL > 6)
    {
        FILE* f = fopen("plan.txt", "w"); float x, y;

        for (y = chart[1]; f && y < chart[3]; y += chart[4])
            for (x = chart[0]; x < chart[2]; x += chart[4])
                for (j = 0; j < 4; j++)
                {
                    const tGameObjectMain* o;
                    v.x = x; v.y = y; v.z = j < 2 ? 0.6f : 1.8f; d.x = j & 1 ? 0 : 1; d.y = j & 1 ? 1 : 0; d.z = 0;
                    o = AI_EvalFunc_COLRayObjectDist_C(jade, &v, &d, chart[4], -1, 2, 0, 1);
                    if (o) fprintf(f, "%.0f %.0f %d %08x %s\n", x, y, j, o->gaoKey, o->gaoName);
                }
        if (f) fclose(f);
        chart[4] = 0;
    }
    i = groundAt(places[0].at[0], places[0].at[1], places[0].at[2]);
    ground[i].cost = 0; ground[i].from = -1; ground[i].left = apart(ground[i].at, to); heap[heapCount++] = i;
    while (heapCount && rounds < CELLS)
    {
        int now = heap[0], k = 0;
        const int moved = heap[--heapCount];
#define RANK(a) (ground[a].cost + 1.5f * ground[a].left)
        while ((i = 2 * k + 1) < heapCount)
        {
            if (i + 1 < heapCount && RANK(heap[i + 1]) < RANK(heap[i])) i++;
            if (RANK(heap[i]) >= RANK(moved)) break;
            heap[k] = heap[i]; k = i;
        }
        heap[k] = moved;
        if (ground[now].done) continue;
        ground[now].done = 1; rounds++;
        if (ground[now].left < ground[best].left) best = now;
        if (ground[now].left < (AFLOAT ? 5 : 2) * CELL) break;
        for (j = 0; j < 8; j++)
        {
            static const signed char ways[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
            const float len = j < 4 ? 1.0f : 1.41421f, dx = ways[j][0] / len, dy = ways[j][1] / len;
            const float x = ((int)(ground[now].at[0] / CELL + 5000.5f) - 5000 + ways[j][0]) * CELL, y = ((int)(ground[now].at[1] / CELL + 5000.5f) - 5000 + ways[j][1]) * CELL;
            const Vec3* hit = &WOR_gpst_CurrentWorld->colRayHitPos; float drop, c; int n;

            for (i = AFLOAT ? 0 : shunCount; i < shunCount && (x - shun[i][0]) * (x - shun[i][0]) + (y - shun[i][1]) * (y - shun[i][1]) > shun[i][2] * shun[i][2]; i++) {}
            if (i < shunCount) continue;
            for (i = AFLOAT ? 0 : arcCount; i < arcCount; i++)
            {
                const float ex = x - arcs[i][0], ey = y - arcs[i][1], e = sqrtf(ex * ex + ey * ey), p = arcs[i][4] - arcs[i][0], q = arcs[i][5] - arcs[i][1], r = arcs[i][6] - arcs[i][0], t = arcs[i][7] - arcs[i][1];
                const float m = p * t - q * r;
                if (e > arcs[i][2] && e < arcs[i][3] && (p * ey - q * ex) * m > 0 && (ex * t - ey * r) * m > 0) break;
            }
            if (i < arcCount) continue;
            v.x = ground[now].at[0]; v.y = ground[now].at[1]; d.x = dx; d.y = dy; d.z = 0;
            v.z = ground[now].at[2] + 0.6f; if (AI_EvalFunc_COLRayObjectDist_C(jade, &v, &d, CELL * len + (AFLOAT ? 3.5f : 0.3f), -1, 2, 0, 1)) continue;
            v.z = ground[now].at[2] + 1.3f; if (AI_EvalFunc_COLRayObjectDist_C(jade, &v, &d, CELL * len + (AFLOAT ? 3.5f : 0.3f), -1, 2, 0, 1)) continue;
            if (AFLOAT) { drop = 0; n = groundAt(x, y, ground[now].at[2]); if (n < 0) continue; goto step; }
            v.x = x; v.y = y; v.z = ground[now].at[2] + 0.7f; d.x = d.y = 0; d.z = -1;
            if (!AI_EvalFunc_COLRayObjectDist_C(jade, &v, &d, 3.2f, -1, 2, 0, 1)) continue;
            drop = ground[now].at[2] - hit->z;
            if ((n = groundAt(x, y, hit->z)) < 0) continue;
step:
            c = ground[now].cost + CELL * len + (drop > 0.6f ? 5.0f : 0);
            if (c >= ground[n].cost || ground[n].done || heapCount >= CELLS * 8 - 1) continue;
            ground[n].cost = c; ground[n].from = now; ground[n].left = apart(ground[n].at, to);
            for (i = heapCount++; i && RANK(heap[(i - 1) / 2]) > RANK(n); i = (i - 1) / 2) heap[i] = heap[(i - 1) / 2];
            heap[i] = n;
        }
    }
    DBG_OutputDebugString("ESSAI: carte : %d cases, arrive en %.1f %.1f %.1f, reste %.1f\n", groundCount, ground[best].at[0], ground[best].at[1], ground[best].at[2], ground[best].left);
    for (i = best, j = 0; i >= 0; i = ground[i].from) j++;
    for (i = best, j = (j + 2) / 3, trailCount = j > 256 ? 256 : j; i >= 0 && j > 0; )
    {
        int k; if (--j < 256) memcpy(trail[j], ground[i].at, sizeof(trail[0]));
        for (k = 0; k < 3 && i >= 0; k++) i = ground[i].from;
    }
    for (i = 0; i < trailCount; i++) DBG_OutputDebugString("LA %.1f %.1f %.1f\n", trail[i][0], trail[i][1], trail[i][2]);
}
#else
#define soundGround findTrail
#endif

/* walk() by the trail; how far the end is. */
static float follow(const float* to, unsigned char s[4], unsigned ms, int fresh, void (*find)(const float*))
{
    static float at[2]; static unsigned moved, found; float x, y;

    if (fresh || ms - found > 20000) { find(to); moved = found = ms; }
    x = places[0].at[0] - at[0]; y = places[0].at[1] - at[1];
    if (x * x + y * y > 1.0f) { at[0] = places[0].at[0]; at[1] = places[0].at[1]; moved = ms; }
    else if (ms - moved > 9000) { find(to); moved = ms; }
    x = to[0] - places[0].at[0]; y = to[1] - places[0].at[1];
    if (trailAt < trailCount && walk(trail[trailAt], s, ms) < (AFLOAT ? fast ? 22.0f : 8.0f : 0.8f)) trailAt++;
    if (trailAt >= trailCount) return walk(to, s, ms);
    return sqrtf(x * x + y * y);
}

/* R1 held, the view turned to a place, cross once it is in the middle. The stick's way is found by trying. */
static unsigned aim(const float* to, unsigned key, unsigned char s[4], unsigned ms)
{
    const float x = to[0] - eye.at[0], y = to[1] - eye.at[1], z = to[2] - eye.at[2];
    const float n = sqrtf(x * x + y * y + z * z) + 1e-6f, left = (eye.sight[0] * y - eye.sight[1] * x) / n, up = z / n - eye.sight[2];
    const float a = left < 0 ? -left : left, b = up < 0 ? -up : up, front = (eye.sight[0] * x + eye.sight[1] * y) / n;
    static unsigned told, last; static float was[3];
    unsigned char* t = lookStick ? s + 2 : s;
    float dt = (ms - last) / 1000.0f, px, py;

    if (ms - told > 1000)
    {
        told = ms;
        DBG_OutputDebugString("ESSAI: %u ms, vise : gauche %.2f, haut %.2f, devant %.2f, a %.1f m, tourne %.2f, monte %.2f, cible %.1f %.1f %.1f, oeil %.1f %.1f %.1f vers %.2f %.2f %.2f, camera %.1f %.1f %.1f vers %.2f %.2f %.2f\n",
                              ms, left, up, front, n, was[0] * eye.sight[1] - was[1] * eye.sight[0], eye.sight[2] - was[2], to[0], to[1], to[2],
                              eye.at[0], eye.at[1], eye.at[2], eye.sight[0], eye.sight[1], eye.sight[2],
                              places[1].at[0], places[1].at[1], places[1].at[2], sight[0], sight[1], sight[2]);
        memcpy(was, eye.sight, sizeof(was));
    }
    last = aiming = ms;
    {   /* off the mark and the view does not turn: a page is open. Triangle, over pictures and not over a time, closes it. */
        static float held[3]; static unsigned moved, shut, n_;

        if (ms - moved > 6000 && ms - shut > 6000) { moved = ms; }
        if (a < 0.1f && b < 0.1f && front > 0 || memcmp(held, eye.sight, sizeof(held))) { moved = ms; memcpy(held, eye.sight, sizeof(held)); }
        if (ms - moved > 4000) { shut = ms + 3000; moved = ms; n_ = 0; }
        if (shut > ms) return n_++ % 6 < 2 ? 0x1000 : 0;
    }
    if (dt > 0.5f) dt = 0.5f;
    if (dt < 0.016f) dt = 0.016f;
    /* The stick over is 1.4 rad/s sideways, 1.7 up and down: gently, and never more than half of what is missing in one picture. */
    dt = 0.35f / dt < 1.6f ? 0.35f / dt : 1.6f;
    px = (front < 0 ? (left > 0 ? 1.0f : -1.0f) : left) * dt; py = up * dt;
    px = px > 1 ? 1 : px < -1 ? -1 : px; py = py > 1 ? 1 : py < -1 ? -1 : py;
    t[0] = (unsigned char)(128 - 127 * px); t[1] = (unsigned char)(128 - 127 * py);
    {   /* pressed for two pictures, not for a time: Vita3K shows one or two a second here */
        static unsigned pictures;
        int i, take = 0, why = 0;

        for (i = 0; i < beastCount; i++)
        {
            if (ms - beasts[i].seen > 500) continue;
            if (beasts[i].good && !in_album(beasts[i].kind)) take = 1;
            if (beasts[i].key == key) why = beasts[i].why;
        }
        if (lookStick && !take && a < 0.15f && b < 0.15f && front > 0)   /* the left stick zooms: in when too small, out when it does not fit */
            s[1] = why == 1 ? 0 : why == 2 ? 255 : 128;
        if (!take) pictures = 0; else pictures++;
        return 0x200 | (pictures % 8 >= 1 && pictures % 8 < 3 ? 0x4000 : 0);
    }
}

/* The nearest animal of a kind the album has not: up to it, then its photo; what cannot be had is left. */
static unsigned hunt(unsigned char s[4], unsigned ms)
{
    static int now = -1; static unsigned began, near_, rest; static int had;
    int i, got;
    float best = 900.0f, near2;

    if (ms < rest)      /* leaves the photo mode, and the pages it may have opened */
        return ms % 1200 < 150 ? 0x1000 : ms % 1200 >= 600 && ms % 1200 < 750 ? 0x4000 : 0;
    if (now < 0)
    {
        for (i = 0; i < beastCount; i++)
        {
            const float x = beasts[i].at[0] - places[0].at[0], y = beasts[i].at[1] - places[0].at[1], z = beasts[i].at[2] - places[0].at[2];

            got = in_album(beasts[i].kind);
            if (got || beasts[i].tried || ms - beasts[i].seen > 2000 || z > 3.0f || z < -3.0f || beasts[i].fast || beasts[i].hidden || (near2 = x * x + y * y) > 900.0f) continue;
            if (beasts[i].kind == 55) near2 -= 900.0f;   /* Pey'j and two of the children: one is enough for the bill */
            if (near2 >= best) continue;
            best = near2; now = i;
        }
        if (now < 0) { for (i = 0; i < beastCount; i++) beasts[i].tried = 0; return 0; }
        had = album_count(); began = ms; near_ = 0;
        DBG_OutputDebugString("ESSAI: %u ms, vers l'espece %d (%08x) a %.1f m\n", ms, beasts[now].kind, beasts[now].key, sqrtf(best < 0 ? best + 900.0f : best));
    }
    got = in_album(beasts[now].kind);
    if (got || album_count() > had || (near_ && ms - near_ > 20000))
    {
        DBG_OutputDebugString("ESSAI: %u ms, espece %d %s\n", ms, beasts[now].kind, got ? "photographiee" : "manquee");
        beasts[now].tried = album_count() <= had; now = -1; rest = ms + 6000;
        return 0;
    }
    if (!near_ && walk(beasts[now].at, s, ms) > 4.0f && ms - began < 20000)
        return ms % 4000 < 150 ? 0x1000 : 0;
    if (!near_) near_ = ms;
    s[0] = s[1] = 128;
    return aim(beasts[now].at, beasts[now].key, s, ms);
}

static unsigned pilot(unsigned ms, unsigned char s[4])
{
    static unsigned since; static int hold = -1;
    /* It is in the level from the start, under the first fight: only what is near Jade is a fight. */
    const float bx = boss.at[0] - places[0].at[0], by = boss.at[1] - places[0].at[1], bz = boss.at[2] - places[0].at[2];
    const float away = sqrtf(bx * bx + by * by + bz * bz);
    static unsigned walked, closeTo;   /* since when it goes to the pearl, and is by it */
    static unsigned where;
    const int fight = boss.seen && ms - boss.seen < 1000 && away < 15.0f, charge = fight && !boss.stunned;

    if (ms - where > 10000)
    {
        where = ms;
        DBG_OutputDebugString("ESSAI: %u ms, Jade en %.1f %.1f %.1f, boss a %.1f m\n", ms, places[0].at[0], places[0].at[1], places[0].at[2], away);
    }
    if (calmMs && ms >= calmMs)
        return 0;
    if (boss.blows >= 4 && !calmMs && ms - places[2].seen < 1000 && (!walked || (!closeTo || ms - closeTo < 3000) && ms - walked < 90000))
    {
        /* The boss is dead: to its pearl, up on the stick being away from the camera. */
        if (!walked)
            walked = ms;
        if (walk(places[2].at, s, ms) > 1.6f)
            closeTo = 0;
        else if (!closeTo)
            closeTo = ms;
        return 0;
    }
    if (goalsMs && !walked)
    {
        if (ms < goalsMs)
            return 0;
        walked = ms; closeTo = ms - 40001;
    }
    if (closeTo || (walked && ms - walked >= 90000))
    {
        /* 40 s to leave the menus and the talk, then the goals. */
        static int goal; static unsigned began, reached;

        if (ms - closeTo > 40000 && goal < goalCount && (!reached || ms - reached > 12000))
        {
            static int had;

            const int fresh = !began;
            if (!began) { began = ms; had = album_count(); }
            if (goals[goal].flag && (goals[goal].flag < 10000 ? story[goals[goal].flag >> 5] >> (goals[goal].flag & 31) & 1   /* 1xxxx: until it is cleared */
                : ms - began > 3000 && !(story[(goals[goal].flag - 10000) >> 5] >> ((goals[goal].flag - 10000) & 31) & 1)))
            {
                DBG_OutputDebugString("ESSAI: %u ms, but %d fait, drapeau %d\n", ms, goal, goals[goal].flag);
                reached = goals[goal].chase >= 8 ? 0 : ms; goal++; began = 0;
                return 0;
            }
            if (goals[goal].chase == 3 && ms - began < goals[goal].ms)
                return goals[goal].hold | (ms % 1500 < 150 ? 0x4000 : 0);
            if (goals[goal].known && goals[goal].chase == 2 && album_count() == had && ms - began < goals[goal].ms)
                    return aim(goals[goal].at, goals[goal].key, s, ms);
            if (goals[goal].chase == 4 && ms - began < goals[goal].ms && !(story[2709 >> 5] >> (2709 & 31) & 1))
                return hunt(s, ms);
            straight = goals[goal].chase == 7;
            if (goals[goal].chase == 14 && ms - began < goals[goal].ms)
            {
                if (!goals[goal].known || ms - goals[goal].seen > 1000) return goals[goal].known && ms - goals[goal].seen > 4000 && ms % 1500 < 150 ? 0x1000 : 0;   /* dead: the page of its pearl is closed */
                straight = 1;
                return (walk(goals[goal].at, s, ms) > 120.0f ? 0x800 : 0) | (ms % 300 < 130 ? 0x4000 : 0);   /* R: faster */
            }
            if (goals[goal].chase == 13) { const unsigned press = (ms - began) % 900 < 150 ? goals[goal].hold : 0; if (goals[goal].hold == 1 || goals[goal].hold == 2) { s[0] = 128; s[1] = press || goals[goal].hold == 2 ? 0 : 128; if (ms - began >= goals[goal].ms) { goal++; began = 0; reached = 0; } return 0; } if (ms - began >= goals[goal].ms) { goal++; began = 0; reached = 0; } return press; }
            if (goals[goal].chase == 12) { places[0].key = goals[goal].key; if (goals[goal].known) memcpy(places[0].at, goals[goal].at, sizeof(places[0].at)); goal++; began = 0; reached = 0; return 0; }
            if (goals[goal].chase >= 8)
            {
                static int began_; int far_;

                if (fresh) began_ = 1;
                far_ = !goals[goal].known || ms - goals[goal].seen > 3000;
                if (goals[goal].chase == 11) { goals[goal].seen = ms; far_ = 0; }
                if (!far_ && (goals[goal].chase == 9 || goals[goal].chase == 10)) { far_ = follow(goals[goal].at, s, ms, began_, goals[goal].chase == 9 ? findTrail : soundGround) > 1.0f; began_ = 0; }
                else if (!far_) far_ = walk(goals[goal].at, s, ms) > (AFLOAT && !goals[goal].key ? fast ? 30.0f : 8.0f : 1.0f);

                if (!goals[goal].known || ms - goals[goal].seen > 3000) s[0] = s[1] = 128;
                if (far_ && ms - began < goals[goal].ms && !(goals[goal].known && ms - goals[goal].seen > 5000)) return fast && AFLOAT && (s[1] < 80 || ms % 4000 < 1500) && apart(places[0].at, goals[goal].at) > 60.0f ? 0x800 : 0;   /* gone: another level */
                DBG_OutputDebugString("ESSAI: %u ms, va %d %s\n", ms, goal, far_ ? "abandonne" : "atteint");
                goal++; began = 0; reached = 0;
                return 0;
            }
            if (goals[goal].known && goals[goal].chase == 7 && ms - began < goals[goal].ms)
            {
                if (walk(goals[goal].at, s, ms) >= 0.5f) return 0;
            }
            if (goals[goal].known && goals[goal].chase == 6 && ms - began < goals[goal].ms)
            {
                if (walk(goals[goal].at, s, ms) < 0.9f) { s[0] = 128; s[1] = ms % 2000 >= 800 && ms % 2000 < 1000 ? 0 : 128; }
                return ms % 2000 < 200 ? 0x4000 : 0;
            }
            if (goals[goal].known && goals[goal].chase == 5 && ms - began < goals[goal].ms)
            {
                if (walk(goals[goal].at, s, ms) < 0.7f) s[0] = s[1] = 128;
                return ms % 1600 < 150 ? 0x4000 : 0;
            }
            if (goals[goal].known && goals[goal].chase == 1 && ms - goals[goal].seen < 3000 && ms - began < goals[goal].ms)
                return walk(goals[goal].at, s, ms) < 3.5f && ms % 900 < 150 ? 0x8800 : 0x800;
            if (goals[goal].known && !goals[goal].chase && walk(goals[goal].at, s, ms) > 1.3f && ms - began < goals[goal].ms)
                return ms % 8000 < 150 ? 0x4000 : ms % 8000 >= 4000 && ms % 8000 < 4150 ? 0x1000 : 0;   /* a talk may be open */
            if (goals[goal].known || ms - began >= goals[goal].ms)
            {
                DBG_OutputDebugString("ESSAI: %u ms, but %d %s\n", ms, goal, ms - began < goals[goal].ms ? "atteint" : "abandonne");
                goal++; began = 0; reached = ms;
            }
            s[0] = s[1] = 128;
        }
        if (crossOnly && goal >= goalCount)
            return ms % crossOnly < 150 ? 0x4000 : 0;
        return (ms - walked) % 1200 < 150 ? 0x1000 : (ms - walked) % 1200 >= 600 && (ms - walked) % 1200 < 750 ? 0x4000 : 0;
    }
    if (charge != hold) { hold = charge; since = ms; }
    if (charge)
        return (ms - since) % 4800 < 4000 ? 0x4000 : 0;
    if (fight)
        s[1] = 0;
    return (ms - since) % (fight ? 450 : 600) < 150 ? 0x4000 : 0;
}

