#pragma once
/* The console's own buttons in the game's texts: see boutons.c. */
struct sFontData;
struct sEngTexIntermediateStruct;

/* `tex`, about to be filled from the picture of `font`: if that is the page
   of the mouse, ours takes its place. 1 if done, nothing touched if not. */
int VIT_b_ButtonPage(struct sFontData* font, struct sEngTexIntermediateStruct* tex);

/* What a text shows for the command `ch`; NULL to leave it to the game. */
char* VIT_sz_ButtonName(int ch, int combo);

/* The same for one of the three rings of the panels; NULL if none is for it. */
char* VIT_sz_RingButton(int ch);

/* Any other font, once its picture is known: where its capitals are. */
void VIT_MeasureFont(struct sFontData* font, const unsigned int* pixels, int width, int height);

/* When a text is drawn: whether `font` is our page, and then where the picture
   goes, given and returned as the left and the top (counted from the bottom) of
   its place. `fonts` has the font of each of the `count` pages, or NULL. */
struct sGEOSTRStruct; struct sGEOSTRStringData; struct sGEOSTRLetter;
int VIT_b_AreButtons(const struct sFontData* font);
void VIT_PlaceButton(struct sGEOSTRStruct* str, struct sGEOSTRStringData* sd, struct sGEOSTRLetter* letter,
                     struct sFontData** fonts, int count, int* left, int* top);

/* The picture alone: BTN_SIZE x BTN_SIZE, 0xAARRGGBB, last row first. */
#define BTN_SIZE 256
void VIT_DrawButtons(unsigned int* pixels);
