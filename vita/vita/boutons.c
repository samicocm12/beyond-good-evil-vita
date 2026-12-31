/* The console's own buttons in the game's texts.

   Every command the game names, in any language, is one letter of page 16:
   the pictures of a pad's buttons in 2003 on consoles. The PC version turns
   the letter into the key that stands for it (STR_GetKeyName), and its page 16
   holds three pictures of a mouse. Here the page is drawn by this file when a
   level loads its fonts, in place of the mouse, and the letters are kept:

     0 1 2 3   cross, circle, square, triangle    < =     START, SELECT
     4         L                                  T U     D-pad, across and up/down
     6         the left half of the screen        V W X   left stick, across, up/down, both
     7         R                                  Y Z [   right stick, the same
     ! " #     cross, circle, triangle again: the three the game shows inside
               the rings of its panels, which are placed by the ring

   What each stands for is what pad_l_Touch (platform/gamepad.c) and the
   control modes (platform/inputbackend.c) do with them. Only plain shapes,
   made of discs, boxes and lines: no picture is stored, none is copied. */
#include "../gdi.h"
#include "../memory.h"
#include "../textures.h"
#include "../strings.h"
#include "../flatlayer.h"
#include "../platform/inputbackend.h"
#include "boutons.h"
#include <math.h>

void DBG_OutputDebugString(const char* format, ...);

#define CELL  50        /* the height of every picture, in texels... */
#define PITCH 51
#define SHOWN 164       /* ...and 32 of the game's 480 lines, as its keys had: 50 * 164 / 256 */

/* letter, where it is, how wide */
static const struct { char ch; unsigned char x, row, w; } btn_cell[] = {
    { '0',   0, 0, 50 }, { '1',  51, 0,  50 }, { '2', 102, 0, 50 }, { '3', 153, 0, 50 },
    { '4',   0, 1, 62 }, { '7',  64, 1,  62 }, { '6', 128, 1, 86 },
    { '<',   0, 2, 98 }, { '=', 100, 2, 114 },
    { 'T',   0, 3, 50 }, { 'U',  64, 3,  50 }, { 'V', 128, 3, 62 }, { 'W', 192, 3, 36 },
    { 'X',   0, 4, 50 }, { 'Y',  64, 4,  62 }, { 'Z', 128, 4, 36 }, { '[', 192, 4, 50 } };
#define CELLS (sizeof(btn_cell) / sizeof(*btn_cell))

/* The three rings of the panels (board_panel_bp_INTF_boutonces_update_new is
   the only script that writes in them), where their middle is, measured on the
   screen: fractions of the width and the height of the layout.
   The keys were letters 24 lines high, laid from the left, the right and the
   top; a picture of another size laid the same way is beside the middle. */
static const struct { char ch, as; float x, y; } btn_ring_at[] = {
    { '!', '0', 0.0852f, 0.3267f }, { '"', '1', 0.1587f, 0.2774f }, { '#', '3', 0.8982f, 0.3126f } };
#define RINGS (sizeof(btn_ring_at) / sizeof(*btn_ring_at))

/* ------------------------------------------------------------ the shapes */

#define EDGE   0x101014u    /* around everything, and under what is transparent */
#define RIM    0xA8A8B0u
#define BODY   0x34343Cu
#define SIGN   0xF6F6F6u
#define QUIET  0x62626Cu    /* a part of the thing that is not the one meant */

static unsigned int* btn_px;
static float btn_x0, btn_y0, btn_w;     /* the cell being drawn */

/* One shape of a single colour over what is there: `dist` is how far a point
   is outside of it. */
typedef struct { int kind; float a, b, c, d, r, e, f, g; } tBtnShape;     /* g: how much wider all around */
enum { BOX, LINE, RING, HEAD, ARM };

static float btn_dist(const tBtnShape* s, float x, float y)
{
    float dx, dy, t, len, base;

    switch (s->kind)
    {
    case BOX:                               /* centre, half sizes, corner */
        dx = fabsf(x - s->a) - s->c + s->r;
        dy = fabsf(y - s->b) - s->d + s->r;
        t = dx > dy ? dx : dy;
        if (dx < 0) dx = 0;
        if (dy < 0) dy = 0;
        return (t < 0 ? t : 0) + sqrtf(dx * dx + dy * dy) - s->r;
    case LINE:                              /* two ends, half thickness */
        dx = s->c - s->a; dy = s->d - s->b;
        len = dx * dx + dy * dy;
        t = len > 0 ? ((x - s->a) * dx + (y - s->b) * dy) / len : 0;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        dx = x - s->a - t * dx; dy = y - s->b - t * dy;
        return sqrtf(dx * dx + dy * dy) - s->r;
    case RING:                              /* centre, radius, half thickness (0: a disc) */
        t = sqrtf((x - s->a) * (x - s->a) + (y - s->b) * (y - s->b)) - s->c;
        return s->r > 0 ? fabsf(t) - s->r : t;
    case HEAD:                              /* an arrow around a stick: its middle, which way, how far the tip */
        dx = (x - s->a) * s->c + (y - s->b) * s->d;
        dy = fabsf((y - s->b) * s->c - (x - s->a) * s->d);
        base = sqrtf(s->f * s->f - s->e * s->e);        /* where its two corners, `e` aside, lie on the ring */
        len = sqrtf((s->r - base) * (s->r - base) + s->e * s->e);
        t = ((dx - s->r) * s->e + dy * (s->r - base)) / len;
        len = s->f - sqrtf(dx * dx + dy * dy);          /* its back, hollowed by the ring */
        t = t > len ? t : len;
        t = (t > dx - s->r ? t : dx - s->r) - s->g;
        return t > base - dx ? t : base - dx;           /* never further back, or its corners grow thorns */
    default:                                /* ARM, a block of the D-pad: the middle, which way, its end */
        dx = (x - s->a) * s->c + (y - s->b) * s->d;
        dy = fabsf((y - s->b) * s->c - (x - s->a) * s->d);
        t = (dy - dx + s->e) * 0.7071f;                 /* the point, towards the middle */
        len = dy - s->f;
        t = t > len ? t : len;
        return (t > dx - s->r ? t : dx - s->r) - s->g;
    }
}

static void btn_put(tBtnShape s, unsigned int color)
{
    int x, y, i, x0 = 0, y0 = 0, x1 = (int)btn_w, y1 = CELL;

    if (s.kind == LINE)     /* most of them, and small: only the box around */
    {
        x0 = (int)fmaxf(0, fminf(s.a, s.c) - s.r - 1);
        y0 = (int)fmaxf(0, fminf(s.b, s.d) - s.r - 1);
        x1 = (int)fminf(btn_w, fmaxf(s.a, s.c) + s.r + 2);
        y1 = (int)fminf(CELL, fmaxf(s.b, s.d) + s.r + 2);
    }
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++)
        {
            float cover = 0.5f - btn_dist(&s, x + 0.5f, y + 0.5f), old, all;
            unsigned int* p, out;

            if (cover <= 0) continue;
            if (cover > 1) cover = 1;
            p = &btn_px[(BTN_SIZE - 1 - ((int)btn_y0 + y)) * BTN_SIZE + (int)btn_x0 + x];
            old = (*p >> 24) / 255.0f * (1 - cover);
            all = old + cover;
            out = (unsigned int)(all * 255 + 0.5f) << 24;
            for (i = 0; i < 24; i += 8)
                out |= (unsigned int)((((*p >> i) & 255) * old + ((color >> i) & 255) * cover) / all + 0.5f) << i;
            *p = out;
        }
}

static void btn_box(float x, float y, float hw, float hh, float r, unsigned int c) { btn_put((tBtnShape){ BOX, x, y, hw, hh, r }, c); }
static void btn_line(float x, float y, float x2, float y2, float r, unsigned int c) { btn_put((tBtnShape){ LINE, x, y, x2, y2, r }, c); }
static void btn_ring(float x, float y, float radius, float r, unsigned int c) { btn_put((tBtnShape){ RING, x, y, radius, 0, r }, c); }

static void btn_disc(float x, float y, float r)
{
    btn_ring(x, y, r, 0, EDGE);
    btn_ring(x, y, r - 1.5f, 0, RIM);
    btn_ring(x, y, r - 3.5f, 0, BODY);
}

static void btn_key(float x, float y, float hw, float hh, float r)
{
    btn_box(x, y, hw, hh, r, EDGE);
    btn_box(x, y, hw - 1.5f, hh - 1.5f, r - 1.5f, RIM);
    btn_box(x, y, hw - 3.5f, hh - 3.5f, r - 3.5f, BODY);
}

/* The seven letters needed, in lines on a grid of 4 by 6. */
static void btn_word(const char* word, float x, float y, float w, float h, float gap, float thick)
{
    static const char* const lines[][2] = {
        { "L", "0006 0646" }, { "T", "0040 2026" }, { "E", "0040 0006 0333 0646" },
        { "A", "0620 2046 1434" }, { "C", "4130 3010 1001 0105 0516 1636 3645" },
        { "R", "0006 0030 3041 4142 4233 3303 2346" },
        { "S", "4130 3010 1001 0102 0213 1333 3344 4445 4536 3616 1605" } };

    for (; *word; word++, x += w + gap)
    {
        int i;
        const char* p;

        for (i = 0; i < 7; i++)
            if (lines[i][0][0] == *word)
                for (p = lines[i][1]; ; p += 5)
                {
                    btn_line(x + (p[0] - '0') * w / 4, y + (p[1] - '0') * h / 6, x + (p[2] - '0') * w / 4, y + (p[3] - '0') * h / 6, thick, SIGN);
                    if (!p[4]) break;
                }
    }
}

static const signed char btn_way[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };

/* A ring around a disc with its letter, and arrows bent around the ring. */
static void btn_stick(const char* name, int across, int along)
{
    float x = btn_w / 2, y = 25;
    float ring = along ? 14 : 17, tip = along ? 23.6f : 29, h = along ? 13 : 16, w = h * 0.6f;
    int pass, i;

    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < 4; i++)
            if (i < 2 ? across : along)
                btn_put((tBtnShape){ HEAD, x, y, btn_way[i][0], btn_way[i][1], tip, along ? across ? 10 : 11 : 13.5f, ring + 2.4f, pass ? 0 : 1.4f }, pass ? SIGN : EDGE);
    btn_ring(x, y, ring + 1.2f, 0, EDGE);
    btn_ring(x, y, ring, 0, SIGN);
    btn_ring(x, y, ring - 2.2f, 0, EDGE);
    btn_ring(x, y, ring - 3.2f, 0, BODY);
    btn_word(name, x - w / 2 + 0.3f, y - h / 2, w, h, 0, along ? 1.6f : 1.9f);
}

/* Four blocks, pointed towards the middle: full, the two that are meant. */
static void btn_cross(int along)
{
    int i;

    for (i = 0; i < 4; i++)
    {
        tBtnShape s = { ARM, 25, 25, btn_way[i][0], btn_way[i][1], 23.2f, 3, 8.6f, 1.4f };

        btn_put(s, EDGE);
        s.g = 0;
        btn_put(s, SIGN);
        s.g = -2.2f;
        if ((i >= 2) != along)
            btn_put(s, QUIET);      /* not BODY: on a light ground the darkest would seem the one meant */
    }
}

static void btn_draw(char ch)
{
    switch (ch)
    {
    case '0':
        btn_disc(25, 25, 24);
        btn_line(17, 17, 33, 33, 2.2f, SIGN);
        btn_line(33, 17, 17, 33, 2.2f, SIGN);
        break;
    case '1':
        btn_disc(25, 25, 24);
        btn_ring(25, 25, 10, 2.2f, SIGN);
        break;
    case '2':
        btn_disc(25, 25, 24);
        btn_line(16.5f, 16.5f, 33.5f, 16.5f, 2.2f, SIGN);
        btn_line(33.5f, 16.5f, 33.5f, 33.5f, 2.2f, SIGN);
        btn_line(33.5f, 33.5f, 16.5f, 33.5f, 2.2f, SIGN);
        btn_line(16.5f, 33.5f, 16.5f, 16.5f, 2.2f, SIGN);
        break;
    case '3':
        btn_disc(25, 25, 24);
        btn_line(25, 12.5f, 35.5f, 31, 2.2f, SIGN);
        btn_line(35.5f, 31, 14.5f, 31, 2.2f, SIGN);
        btn_line(14.5f, 31, 25, 12.5f, 2.2f, SIGN);
        break;
    case '4':
    case '7':
        btn_key(31, 25, 30, 19, 11);
        btn_word(ch == '4' ? "L" : "R", 25.5f, 16, 11, 18, 0, 2.2f);
        break;
    case '6':       /* the console held flat, the finger on its screen */
        btn_key(43, 25, 42, 24, 21);
        btn_box(43, 25, 26, 17, 2, EDGE);
        btn_box(56, 25, 11.5f, 15, 1, QUIET);
        btn_box(30, 25, 11.5f, 15, 1, SIGN);
        btn_ring(30, 25, 6, 1.6f, EDGE);
        btn_ring(30, 25, 2.2f, 0, EDGE);
        btn_ring(10, 25, 3, 0, RIM);
        btn_ring(76, 25, 3, 0, RIM);
        break;
    case '<':
        btn_key(49, 25, 48, 16, 14);
        btn_word("START", 13, 18, 10, 14, 5.4f, 1.6f);
        break;
    case '=':
        btn_key(57, 25, 56, 16, 14);
        btn_word("SELECT", 13, 18, 10, 14, 5.5f, 1.6f);
        break;
    case 'T': btn_cross(0); break;
    case 'U': btn_cross(1); break;
    case 'V': btn_stick("L", 1, 0); break;
    case 'W': btn_stick("L", 0, 1); break;
    case 'X': btn_stick("L", 1, 1); break;
    case 'Y': btn_stick("R", 1, 0); break;
    case 'Z': btn_stick("R", 0, 1); break;
    case '[': btn_stick("R", 1, 1); break;
    }
}

void VIT_DrawButtons(unsigned int* pixels)
{
    unsigned i;

    for (i = 0; i < BTN_SIZE * BTN_SIZE; i++)
        pixels[i] = EDGE;
    btn_px = pixels;
    for (i = 0; i < CELLS; i++)
    {
        btn_x0 = btn_cell[i].x; btn_y0 = (float)btn_cell[i].row * PITCH; btn_w = btn_cell[i].w;
        btn_draw(btn_cell[i].ch);
    }
}

/* -------------------------------------------------------- in the game */

static int btn_there(const tFontData* font, int ch)
{
    return font->fge[ch - 32].y != font->fge[ch - 32].x;
}

int VIT_b_ButtonPage(struct sFontData* font, struct sEngTexIntermediateStruct* tex)
{
    unsigned i;

    /* known by what it holds, whatever its key: 0, 1 and 2, and nothing else */
    if (!font || !btn_there(font, '0') || !btn_there(font, '1') || !btn_there(font, '2'))
        return 0;
    for (i = 32; i < 256; i++)
        if ((i < '0' || i > '2') && btn_there(font, i))
            return 0;

    tex->imgDataPtr = (char*)MEM_p_AllocAligned(4 * BTN_SIZE * BTN_SIZE, 64);
    if (!tex->imgDataPtr)
        return 0;
    MEM_gst_MemoryInfo.usedMemoryByTextures += MEM_MemBlockSizeGetAligned(tex->imgDataPtr);
    VIT_DrawButtons((unsigned int*)tex->imgDataPtr);
    tex->tp.imageDataWidth = tex->tp.imageDataHeight = BTN_SIZE;
    tex->realWidth = tex->realHeight = BTN_SIZE;
    tex->realWidthResizeToThis = tex->realHeightResizeToThis = BTN_SIZE;
    tex->tp.flagsUnkAndProceduralUnkb1 |= 0x40;     /* a font: neither smaller levels nor blocks */

    /* its letters: x and y are the left and the right, h and w the top and the bottom */
    font->width = font->height = SHOWN;
    for (i = 0; i < CELLS; i++)
    {
        tFontGlypthElem* g = &font->fge[btn_cell[i].ch - 32];

        g->x = btn_cell[i].x / (float)BTN_SIZE;
        g->y = (btn_cell[i].x + btn_cell[i].w) / (float)BTN_SIZE;
        g->h = 1 - btn_cell[i].row * PITCH / (float)BTN_SIZE;
        g->w = 1 - (btn_cell[i].row * PITCH + CELL) / (float)BTN_SIZE;
    }
    for (i = 0; i < RINGS; i++)
        font->fge[btn_ring_at[i].ch - 32] = font->fge[btn_ring_at[i].as - 32];
    DBG_OutputDebugString("BOUTONS: page des boutons de la Vita posee\n");
    return 1;
}

/* A stick, as the current control mode has it: the PC version's table says
   the movement keys (10 to 13: the left stick here) or the mouse (255: the
   right stick), so that photo mode, which aims with one and zooms with the
   other, is told the way it plays. */
static int btn_stick_letter(int slot, int combo)
{
    int across = combo != 1315, along = combo != 1214;
    int right = slot == 18, to;

    if (combo != 1214 && combo != 1315 && combo != 2345)
        return 0;
    if (!pcINO_keyMaps)
        return 0;
    to = (unsigned char)pcINO_keyMaps[slot + (across ? 0 : 1)];
    if (to == 255)
        /* the inventory's wheel and mode 129 take the left stick as it is */
        right = !(pcINO_SelectedControlMode == 4 && !pcINO_SelectedControlSubmode) && pcINO_SelectedControlMode != 129;
    else if (across ? to == 12 : to == 10)
        right = 0;
    return (right ? 'Y' : 'V') + (across && along ? 2 : along);
}

char* VIT_sz_ButtonName(int ch, int combo)
{
    static char name[8] = "\\p16\\?";
    int c;

    switch (ch)
    {
    case '6':                                           /* R1, which is the R trigger on the map */
        c = pcINO_SelectedControlMode == 4 && pcINO_SelectedControlSubmode == 2 ? '7' : '6'; break;
    case '0': case '1': case '2': case '3': case '4': case '7': case '<': case '=':
    case 'T': case 'U': case 'V': case 'W': case 'X': case 'Y': case 'Z': case '[':
    case '!': case '"': case '#':                       /* ours, read back from a text */
        c = ch; break;
    case '?': c = '3'; break;                           /* back */
    case '5': c = '4'; break;                           /* L2: the scripts take L1 for it */
    case '8': case ':': c = 'T'; break;
    case '9': case ';': c = 'U'; break;
    case 'O': c = combo == 24 ? 'T' : 'U'; break;       /* choosing an object */
    case 'A': c = btn_stick_letter(14, combo); break;
    case 'F': c = btn_stick_letter(18, combo); break;
    default: return NULL;
    }
    if (!c)
        return "";
    name[5] = c;
    return name;
}

char* VIT_sz_RingButton(int ch)
{
    unsigned i;

    for (i = 0; i < RINGS; i++)
        if (btn_ring_at[i].as == ch)
            return VIT_sz_ButtonName(btn_ring_at[i].ch, 0);
    return NULL;
}

/* ------------------------------------------ on the line of the words beside

   A line of text is laid by the top of its letters, and scripts that lay it by
   the middle use the middle of the cells. Neither is the middle of what is
   seen: the pictures are 32 lines high, the letters of the small font 24, drawn
   in lines 3 to 17. The layout is the game's and stays as it is; only the
   picture is drawn higher or lower, so that its middle is that of the capitals
   beside it. */

/* where the middle of the capitals is, from the top of a letter's cell */
static struct { int key; float middle; } btn_font[32];

void VIT_MeasureFont(struct sFontData* font, const unsigned int* pixels, int width, int height)
{
    const tFontGlypthElem* g;
    int x, y, first = -1, last = -1;
    unsigned i;

    /* a font of words: the pages of pictures have no such letters */
    if (!font || !btn_there(font, 'H') || !btn_there(font, 'R') || !btn_there(font, 'T') || !btn_there(font, 'Z'))
        return;
    g = &font->fge['H' - 32];
    if (g->h <= g->w)
        return;
    for (y = (int)(g->w * height + 0.5f); y < (int)(g->h * height + 0.5f) && y < height; y++)     /* from the bottom */
        for (x = (int)(g->x * width + 0.5f); x < (int)(g->y * width + 0.5f) && x < width; x++)
        {
            unsigned int p = pixels[y * width + x];

            if ((p >> 24) * (p >> 8 & 255) > 128 * 128)
            {
                if (first < 0) first = y;
                last = y;
                break;
            }
        }
    if (first < 0)
        return;
    for (i = 0; i < 31 && btn_font[i].middle && btn_font[i].key != font->texKey; i++);
    btn_font[i].key = font->texKey;
    btn_font[i].middle = (g->h * height - (first + last + 1) * 0.5f) / ((g->h - g->w) * height);
    DBG_OutputDebugString("BOUTONS: police %08x, milieu des majuscules a %d pour mille\n", font->texKey, (int)(btn_font[i].middle * 1000));
}

int VIT_b_AreButtons(const struct sFontData* font)
{
    return font->width == SHOWN && font->height == SHOWN;
}

/* what the letter's own flags take off its position */
static int btn_raise(const tGEOSTRLetter* l)
{
    return l->flagsAndChar & 0x2000000 ? l->height >> 1 : l->flagsAndChar & 0x8000000 ? l->height : 0;
}

/* The middle of `l` as the eye has it, if it is a letter or a figure. */
static int btn_middle(const tGEOSTRLetter* l, struct sFontData** fonts, int count, float* middle)
{
    int ch = l->flagsAndChar & 255, page = (l->flagsAndChar >> 12 & 63) % count;
    unsigned i;

    if (!(ch >= '0' && ch <= '9') && !((ch | 32) >= 'a' && (ch | 32) <= 'z') && ch < 128)
        return 0;
    if (page > 23 || !fonts[page])
        return 0;
    for (i = 0; i < 32 && btn_font[i].middle; i++)
        if (btn_font[i].key == fonts[page]->texKey)
        {
            *middle = l->y - btn_raise(l) + l->height * btn_font[i].middle;
            return 1;
        }
    return 0;
}

void VIT_PlaceButton(struct sGEOSTRStruct* str, struct sGEOSTRStringData* sd, struct sGEOSTRLetter* letter,
                     struct sFontData** fonts, int count, int* left, int* top)
{
    tGEOSTRLetter* first = &str->letters[sd->index];
    tGEOSTRLetter* end = first + sd->number;
    tGEOSTRLetter *back = letter, *on = letter;
    float middle, own = letter->y - btn_raise(letter) + letter->height * 0.5f;
    int width = (int)gpst_DX_stDD->ct.cam.width, height = (int)gpst_DX_stDD->ct.cam.height, s;
    unsigned i;

    for (i = 0; i < RINGS; i++)
        if ((letter->flagsAndChar & 255) == (unsigned char)btn_ring_at[i].ch)
        {
            *left = FLY_i_OffsetX(width, height) + (int)floorf(str->width * btn_ring_at[i].x - letter->width * 0.5f + 0.5f);
            *top = (int)floorf(str->height * (1 - btn_ring_at[i].y) + letter->height * 0.5f + 0.5f);
            return;
        }

    /* the nearest letter of its line */
    while (back || on)
    {
        if (back && (back == first || back[-1].flagsAndChar & 0x20000000)) back = NULL;
        if (back && btn_middle(--back, fonts, count, &middle)) break;
        if (on && (on->flagsAndChar & 0x20000000 || on + 1 >= end)) on = NULL;
        if (on && btn_middle(++on, fonts, count, &middle)) break;
    }
    if (!back && !on)
    {
        /* alone: a cursor, set by the middle of its cell on that of a line of
           another string, which is looked for. Only for the letters drawn
           in the top of their cell: beside the big ones of the menus the game
           has it right within a pixel, and they are seen two pixels higher
           than their cell says. */
        float at = str->height - *top + letter->height * 0.5f, best = 3, m;

        own = middle = 0;
        for (s = 0; s < str->stringNum; s++)
        {
            tGEOSTRStringData* other = &str->stringData[s];
            tGEOSTRLetter* l = &str->letters[other->index + other->index2];
            tGEOSTRLetter* last = l + other->number2;
            int pivot = (int)((double)(unsigned short)str->height * other->pivotPoint.y);
            Vec3 min, max;

            if (other == sd || other->flags & 0x400 || l >= last)
                continue;
            if (other->flags & 0xC)         /* as STR_ComputeFrame has it */
            {
                STR_GetRectShort(str, s, 0, -1, &min, &max);
                pivot -= (other->flags & 0xC) == 4 ? (int)(max.y + min.y) / 2 : (other->flags & 0xC) == 8 ? (int)(max.y - min.y) : 0;
            }
            if (other->index2)
                pivot += str->letters[other->index].y - l->y;
            for (; l < last; l++)
            {
                float cell = pivot + l->y - btn_raise(l) + l->height * 0.5f;

                if (fabsf(cell - at) < best && btn_middle(l, fonts, count, &m) && pivot + m < cell)
                {
                    best = fabsf(cell - at);
                    own = at; middle = pivot + m;
                }
            }
        }
    }
    if (fabsf(middle - own) <= letter->height * 0.5f)       /* further, it was put there */
        *top -= (int)floorf(middle - own + 0.5f);
}
