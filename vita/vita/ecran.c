/* The shape of the picture, and its line in the game's own Options menu.

   The 2003 game masks a band above and below at all times. Three choices:
     0 bands   as in 2003
     1 zoom    the strip between the bands fills the screen (the sides lose a fifth)
     2 whole   what the bands hid is shown; cutscenes, framed for them, keep them

   The menu's scripts already know a two-state video line (number 7) that the
   PC version never lists, and list the mouse's speed (number 8), of no use
   here. The first is put in the place of the second when the menu opens, and
   its two texts are ours. Nothing of the game's data is changed. */
#include "../ai.h"
#include "../cinebands.h"
#include "../textget.h"
#include <stdio.h>
#include <string.h>

#ifndef VIT_DATA
#define VIT_DATA "ux0:data/bgevita/"
#endif
#define CHOICE_FILE VIT_DATA "user/ecran.txt"

void DBG_OutputDebugString(const char* format, ...);

struct sGameObjectMain* VIT_gpst_Gauges;    /* the menu's frame: the last object a script moved a gauge of */
void AI_EvalFunc_OBJ_SetChannelProg_C(struct sGameObjectMain* gao, int channel, float prog);

static int saved, texts;     /* the choice when the menu opened; how many texts are still ours */

static void choose(int shape, int keep)
{
    FILE* f;

    CIN_SetShape(shape);
    DBG_OutputDebugString("ECRAN: forme %d\n", CIN_gi_Shape);
    if (keep && (f = fopen(CHOICE_FILE, "w")))
    {
        fprintf(f, "%d\n", CIN_gi_Shape);
        fclose(f);
    }
}

void VIT_ScreenInit(void)
{
    FILE* f = fopen(CHOICE_FILE, "r");
    int   shape = CIN_SHAPE_ZOOM;

    if (f)
    {
        if (fscanf(f, "%d", &shape) != 1) shape = CIN_SHAPE_ZOOM;
        fclose(f);
    }
    choose(shape, 0);
}

/* The menu being opened has just emptied its list of ten lines and may have
   put the mouse's speed first: the list is the array of ten that lies last
   in the script's data (they are not looked at in that order). */
static void list_the_line(void)
{
    const tAI* ai = AI_gpst_CurrentInstance;
    const tAIVars* v = ai && ai->model ? ai->model->vars : NULL;
    int* list = NULL; unsigned i;

    if (!v || !ai->instanceVarDataCurrent) return;
    for (i = 0; i < v->varNum; i++)
        if (v->variables[i].variableArrayCount == (1u << 30 | 10))
        {
            int* a = (int*)&ai->instanceVarDataCurrent[v->variables[i].varOffset] + 1;
            int  k, used = 0;
            for (k = 1; k < 10; k++) used |= a[k];
            if (!used && (a[0] == 8 || a[0] == 0) && a > list) list = a;
        }
    if (list) list[0] = 7;
    DBG_OutputDebugString("ECRAN: menu des options, ligne %s, langue %d\n", list ? "ajoutee" : "ABSENTE", TEXT_i_GetLang());
}

/* The video part of the scripts' ConsoleSpecificOption. */
int VIT_ScreenOption(int option)
{
    switch (option)
    {
    case 4:  texts = 0; saved = CIN_gi_Shape; list_the_line(); return 0;
    case 16: texts = 2; return 1;                                        /* asked just before the two texts */
    case 17: texts = 0; choose((CIN_gi_Shape + 1) % CIN_SHAPES, 1); return 1;
    default: texts = 0; choose(saved, 1); return 1;                      /* 18: the menu is left without keeping */
    }
}

/* The next text of the menu, if it is ours. Language 0 is French, 1 English. */
char* VIT_ScreenText(char* text)
{
    static const char* const words[2][1 + CIN_SHAPES] = {
        { "Picture", "Black bars", "Zoom", "Full" },
        { "Image", "Bandes noires", "Zoom", "Plein" } };
    const char* const* w = words[TEXT_i_GetLang() == 0];

    if (texts <= 0) return text;
    if (texts == 2 && VIT_gpst_Gauges)
        AI_EvalFunc_OBJ_SetChannelProg_C(VIT_gpst_Gauges, 14, 0);     /* the mouse line's gauge: away */
    return (char*)(texts-- == 2 ? w[0] : w[1 + CIN_gi_Shape]);
}
