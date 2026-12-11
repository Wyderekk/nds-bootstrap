#ifndef IGM_GFX_H
#define IGM_GFX_H

// The B4DS in-game menu drawn as a picture: a 256x192 frame of palette indices
// in main RAM, which the menu copies into 8-bit tiles on the bottom screen.

#ifdef IGM_HOST
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef int8_t s8;
typedef uint16_t u16;
typedef uint32_t u32;
#else
#include <nds/ndstypes.h>
#endif

#define GFX_W 256
#define GFX_H 192

typedef struct {
	u16 offset;
	u8 w, h;
	s8 left, top;
	u8 advance;
} IgmGlyph;

extern const IgmGlyph igmGlyphs[97];
extern const u8 igmGlyphBits[];
extern const IgmGlyph igmSmallGlyphs[95];
extern const u8 igmSmallGlyphBits[];
extern const u8 igmIcons[8][72];

// The frame being drawn, GFX_W * GFX_H palette indices.
extern u8 *gfxFb;
// As much again, where the backdrop of the last screen is kept to draw the next frame on.
extern u8 *gfxBase;
// The menu's own 8x8 font, 1 bit per pixel, for characters past ASCII.
extern const u8 *gfxFont1bpp;

void gfxPalette(u16 *pal);
// gfxBase no longer holds a backdrop drawn before.
void gfxForgetBase(void);

typedef struct {
	const unsigned char *label;
	int icon;
} GfxMenuRow;

void gfxDrawMenu(const unsigned char *title, const unsigned char *subtitle, const unsigned char *time,
		const GfxMenuRow *rows, int count, int cursor);
// A value that is NULL is drawn as levelCount segments with levels[i] of them lit.
void gfxDrawOptions(const unsigned char *title, const unsigned char *const *labels, const unsigned char *const *values,
		const int *levels, int levelCount, int count, int cursor, const unsigned char *description);
void gfxDrawQuestion(const unsigned char *message, const unsigned char *yes, const unsigned char *no);
// Banks not set in the usable mask are drawn faded.
void gfxDrawBanks(const unsigned char *title, int bank, int usable, const unsigned char *countLabel, int count, int max);

#define GFX_RAM_ROWS 13
// rows lines of eight bytes from address; mode 1 marks the byte at cursor, mode 2 edits it.
void gfxDrawRamViewer(const unsigned char *title, bool arm7, u32 address, const u8 *bytes, int rows, int cursor, int mode);
// The eight hex digits of address, with digit (from the left) selected.
void gfxDrawJump(const unsigned char *title, u32 address, int digit);

#endif // IGM_GFX_H
