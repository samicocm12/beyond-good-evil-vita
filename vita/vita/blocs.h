/* Textures in blocks: BC1 for the opaque ones, BC3 for the others.
 *
 * The game's own textures are 32 bits a pixel. In blocks they take an
 * eighth or a quarter of the room, and the graphics chip reads that
 * much less for each picture. The work is done on the console as the
 * textures are loaded, shared out between the cores: nothing of the
 * game is stored in this form. */
#ifndef BLOCS_H
#define BLOCS_H

/* Is every pixel (B, G, R, A) opaque? */
int BLC_b_Opaque(const unsigned char* pixels, int num);

/* One level, w x h pixels in packed rows, into rows of blocks of 8
   bytes (BC1) or of 16 (BC3) that are `pitch` bytes apart. Returns the
   mean of the squared errors on the colours. */
int BLC_Encode(const unsigned char* pixels, int w, int h, int bc3,
                unsigned char* blocks, int pitch);

/* The next level down, in place: the mean of four pixels, rounded as
   the graphics layer does it for the textures it reduces itself. */
void BLC_Halve(unsigned char* pixels, int w, int h);

#endif
