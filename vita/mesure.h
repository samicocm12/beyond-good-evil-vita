/* Where a picture's time goes, in the builds with MESURE_AB only (vita/essai.c); in the others this makes no code.

   Some of these lie inside others: scripts in the logic, everything from the lights to the sorted list in the display,
   signals and waiting in the team, and the team in whichever loop called it. Sounds, log and the wait for a picture's
   place fall wherever they happen. Only the game's thread is timed. */
#ifndef MESURE_H
#define MESURE_H
enum
{
    MES_LOGIQUE, MES_SCRIPTS, MES_AFFICHAGE, MES_SCRIPTS_AFFICHAGE, MES_COULEURS, MES_LUMIERES, MES_PEAU, MES_NORMALES,
    MES_OMBRES, MES_MATIERES, MES_EAU, MES_TRIEE, MES_EQUIPE, MES_LANCEMENT, MES_ATTENTE, MES_SONS, MES_JOURNAL, MES_PLACE,
    MES_OMB_CALCUL, MES_OMB_TRI, MES_OMB_DESSIN, MES_OMB_RENDU,
    MES_DES_TRIANGLES, MES_DES_COULEURS, MES_DES_SOMMETS, MES_DES_ENVOI_T, MES_DES_ENVOI_I, MES_DES_ETATS, MES_SONS_LECTURE, MES_SONS_DECODAGE,
    MES_MAJ_SONS, MES_MAJ_TEXTURES, MES_SONS_ORDRES, MES_COUNT
};
#ifdef MESURE_AB
#include <psp2/kernel/threadmgr.h>
extern unsigned MES_gu_Us[MES_COUNT], MES_gu_Calls[MES_COUNT], MES_gu_Lit;
enum { NB_OMBRES, NB_SOMMETS, NB_TRIANGLES, NB_GARDES, NB_VIDES, NB_ECARTABLES, NB_ENVOIS, NB_RANGEES,
       NB_DES_T, NB_DES_TT, NB_DES_I, NB_DES_FLUX, NB_DES_C, NB_COUNT };
extern unsigned MES_gu_N[NB_COUNT];     /* the shadows, in numbers */
#define MES_Nb(what, num) (MES_gu_N[what] += (num))
extern int MES_gi_Phase;                /* MES_LOGIQUE, MES_AFFICHAGE, or -1 */
#define MES_Now() ((unsigned)sceKernelGetSystemTimeWide())
#define MES_Start(what) const unsigned mes_##what = MES_Now()
#define MES_Add(what, since) (MES_gu_Us[what] += MES_Now() - (since), MES_gu_Calls[what]++)
#define MES_Stop(what) MES_Add(what, mes_##what)
/* for what other threads do as well */
#define MES_StopGame(what) (MES_b_Game() ? (void)MES_Stop(what) : (void)0)
int  MES_b_Game(void);
/* The logic and the display. The picture is shown in the middle of one of them, so they are not simply timed: what is
   under way is cut there, and showing and waiting for the next picture are left out. */
void MES_Phase(int what);
#else
#define MES_Start(what) ((void)0)
#define MES_Stop(what) ((void)0)
#define MES_StopGame(what) ((void)0)
#define MES_Phase(what) ((void)0)
#define MES_Nb(what, num) ((void)0)
#endif
#endif
