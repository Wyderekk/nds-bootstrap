#ifdef B4DS
#include <stddef.h>
#include "igmGfx.h"

#ifdef IGM_HOST
#include <string.h>
#define copyFrame(dst, src) memcpy(dst, src, GFX_W * GFX_H)
#else
#include "tonccpy.h"
#define copyFrame(dst, src) tonccpy(dst, src, GFX_W * GFX_H)
#endif

// Every pixel is one of a few colours or a blend of two of them: palette
// entries 16 and up hold, for each pair in blends, 16 steps from one to the other.
enum { C_SURR, C_CARD, C_BORDER, C_BAR, C_WHITE, C_TEXT, C_GRAY, C_RED, C_DIM, C_STRIPE, C_TINT, C_COUNT };

static const u8 colours[C_COUNT][3] = {
	{7, 8, 10}, {18, 18, 22}, {48, 48, 54}, {58, 56, 66}, {244, 244, 248}, {208, 208, 214},
	{150, 150, 158}, {255, 99, 99}, {100, 100, 108}, {226, 40, 68}, {62, 25, 33},
};

// The stripes' grain counts as red from its midpoint up; the frosted panels'
// tint always counts as the panel colour, so text on it blends with that.
static const u8 blends[][2] = {
	{C_SURR, C_STRIPE}, {C_CARD, C_TINT},
	{C_SURR, C_BORDER}, {C_CARD, C_BORDER}, {C_CARD, C_BAR}, {C_CARD, C_WHITE}, {C_CARD, C_TEXT},
	{C_CARD, C_GRAY}, {C_CARD, C_RED}, {C_CARD, C_DIM}, {C_BAR, C_WHITE}, {C_BAR, C_GRAY},
	{C_BAR, C_RED}, {C_BAR, C_DIM},
};
#define BLEND_STRIPE 0
#define BLEND_TINT 1
// (17,17,20) to (62,25,33) is six steps of red in RGB555; the tint dithers across all of each
#define TINT_STEPS 6
#define BLEND_COUNT (int)(sizeof(blends) / sizeof(blends[0]))
// After the blends: the edge of a C_BAR fill a quarter, half and three quarters over each of the tint's steps 2 to 6
#define EDGE_BASE (16 + BLEND_COUNT * 16)
#define EDGE_FIRST_STEP 2
#define EDGE_COUNT ((TINT_STEPS - EDGE_FIRST_STEP + 1) * 3)

#define GLYPH_NEXT 95
#define GLYPH_PREVIOUS 96

u8 *gfxFb;
u8 *gfxBase;
const u8 *gfxFont1bpp;

// Which backdrop gfxBase holds: the stripes and panels take a while to draw, the rows on them do not.
enum { BASE_NONE, BASE_SCREEN, BASE_QUESTION };
static int baseLayout = BASE_NONE;

void gfxForgetBase(void) {
	baseLayout = BASE_NONE;
}

static bool useBase(int layout) {
	if (baseLayout == layout) {
		copyFrame(gfxFb, gfxBase);
		return true;
	}
	return false;
}

static void keepBase(int layout) {
	copyFrame(gfxBase, gfxFb);
	baseLayout = layout;
}

void gfxPalette(u16 *pal) {
	for (int i = 0; i < 256; i++) {
		int from = C_SURR, to = C_SURR, level = 0, levels = 15;
		if (i < C_COUNT) {
			from = i;
		} else if (i >= 16 && i < 16 + BLEND_COUNT * 16) {
			from = blends[(i - 16) >> 4][0];
			to = blends[(i - 16) >> 4][1];
			level = i & 15;
			if ((i - 16) >> 4 == BLEND_TINT) {
				levels = TINT_STEPS;
				level = level > TINT_STEPS ? TINT_STEPS : level;
			}
		}
		const bool edge = i >= EDGE_BASE && i < EDGE_BASE + EDGE_COUNT;
		const int step = EDGE_FIRST_STEP + (i - EDGE_BASE) / 3, quarters = 1 + (i - EDGE_BASE) % 3;
		u16 rgb = 0;
		for (int k = 0; k < 3; k++) {
			int v = colours[from][k] + (colours[to][k] - colours[from][k]) * level / levels;
			if (edge) {
				const int tint = colours[C_CARD][k] + (colours[C_TINT][k] - colours[C_CARD][k]) * step / TINT_STEPS;
				v = tint + (colours[C_BAR][k] - tint) * quarters / 4;
			}
			rgb |= ((v * 31 + 127) / 255) << (k * 5);
		}
		pal[i] = rgb;
	}
}

static int pure(int index) {
	if (index < 16) {
		return index;
	}
	if (index >= EDGE_BASE) {
		return C_BAR;
	}
	const int blend = (index - 16) >> 4;
	if (blend == BLEND_STRIPE && (index & 15) >= 8) {
		return C_STRIPE;
	}
	return blends[blend][blend > BLEND_TINT && (index & 15) >= 8 ? 1 : 0];
}

static const u8 bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// Covers the pixel by level sixteenths of col.
static void plot(int x, int y, int col, int level) {
	if (level <= 0 || (unsigned)x >= GFX_W || (unsigned)y >= GFX_H) {
		return;
	}
	u8 *p = gfxFb + y * GFX_W + x;
	if (level >= 15) {
		*p = col;
		return;
	}
	// A fill's edge blended with the panel colour would ring a strongly tinted pixel in dark
	const int step = *p - (16 + BLEND_TINT * 16);
	if (col == C_BAR && step >= EDGE_FIRST_STEP && step <= TINT_STEPS) {
		const int quarters = (level + 2) >> 2;
		if (quarters >= 4) {
			*p = col;
		} else if (quarters > 0) {
			*p = EDGE_BASE + (step - EDGE_FIRST_STEP) * 3 + quarters - 1;
		}
		return;
	}
	const int base = pure(*p);
	if (base == col) {
		return;
	}
	for (int m = 0; m < BLEND_COUNT; m++) {
		if (blends[m][0] == base && blends[m][1] == col) {
			*p = 16 + m * 16 + level;
			return;
		}
		if (blends[m][1] == base && blends[m][0] == col) {
			*p = 16 + m * 16 + 15 - level;
			return;
		}
	}
	if (level >= 8) {
		*p = col;
	}
}

// How much of pixel (x, y), in sixteenths, a rectangle [x0, x1) x [y0, y1)
// with corners of radius r covers, sampled 4x4.
static int coverage(int x, int y, int x0, int y0, int x1, int y1, int r) {
	const int cx = x < x0 + r ? x0 + r : (x >= x1 - r ? x1 - r : -1);
	const int cy = y < y0 + r ? y0 + r : (y >= y1 - r ? y1 - r : -1);
	if (cx < 0 || cy < 0) {
		return 15;
	}
	int n = 0;
	for (int sy = 0; sy < 4; sy++) {
		const int dy = (y - cy) * 8 + sy * 2 + 1;
		for (int sx = 0; sx < 4; sx++) {
			const int dx = (x - cx) * 8 + sx * 2 + 1;
			n += dx * dx + dy * dy <= r * r * 64;
		}
	}
	return (n * 15 + 8) / 16;
}

static void roundRect(int x0, int y0, int x1, int y1, int r, int col) {
	for (int y = y0; y < y1; y++) {
		for (int x = x0; x < x1; x++) {
			plot(x, y, col, coverage(x, y, x0, y0, x1, y1, r));
		}
	}
}

// 0 to 255: how strongly the diagonal red stripes show at (x, y), softer when blurred.
// They fade out above the bottom row of cells, which shares one plain tile.
static int stripes(int x, int y, bool blurred) {
	const int period = 560, core = blurred ? 0 : 55, soft = blurred ? 250 : 90;
	int u = (x * 5 - y * 7 + 2240) % period - period / 2;
	if (u < 0) {
		u = -u;
	}
	int strength = u <= core ? 255 : (u >= core + soft ? 0 : (core + soft - u) * 255 / soft);
	if (blurred) {
		strength = strength * strength * (765 - 2 * strength) / 65025;	// smoothstep
	}
	if (y > 120) {
		strength = strength * (184 - y) / 64;
	}
	if (x < 64) {
		strength = strength * (x + 64) / 128;
	}
	return strength < 0 ? 0 : strength;
}

static int grain(int x, int y) {
	u32 h = (u32)x * 73856093u ^ (u32)y * 19349663u;
	h ^= h >> 13;
	h *= 0x5BD1E995u;
	h ^= h >> 15;
	return h & 255;
}

// Black with the stripes drawn in grain, as on the theme's top screen
static void background(void) {
	u8 *p = gfxFb;
	for (int y = 0; y < GFX_H; y++) {
		for (int x = 0; x < GFX_W; x++, p++) {
			const int strength = stripes(x, y, false);
			*p = strength > grain(x, y) ? 16 + BLEND_STRIPE * 16 + 6 + strength * 9 / 256 : C_SURR;
		}
	}
}

// A panel of dark frosted glass with a light edge, the stripes blurred behind it
static void frost(int x0, int y0, int x1, int y1, int r) {
	roundRect(x0, y0, x1, y1, r, C_BORDER);
	for (int y = y0 + 1; y < y1 - 1; y++) {
		for (int x = x0 + 1; x < x1 - 1; x++) {
			const int level = coverage(x, y, x0 + 1, y0 + 1, x1 - 1, y1 - 1, r - 1);
			if (level >= 15) {
				// dithered 4x4 between neighbouring steps like the theme's pictures
				const int steps = stripes(x, y, true) * TINT_STEPS;
				const int tint = (steps >> 8) + (((steps >> 4) & 15) > bayer[y & 3][x & 3]);
				gfxFb[y * GFX_W + x] = tint ? 16 + BLEND_TINT * 16 + tint : C_CARD;
			} else {
				plot(x, y, C_CARD, level);
			}
		}
	}
}

static int glyphIndex(unsigned char c) {
	return (c >= 0x20 && c < 0x7F) ? c - 0x20 : -1;
}

static int glyphAdvance(int glyph) {
	return glyph < 0 ? 8 : igmGlyphs[glyph].advance;
}

static int textWidth(const unsigned char *s, int len) {
	int width = 0;
	for (; len-- && *s; s++) {
		width += glyphAdvance(glyphIndex(*s));
	}
	return width;
}

// Draws a glyph of 4 bit coverage, or of 2 bits when small.
static void drawGlyph(const IgmGlyph *g, const u8 *bits, bool small, int x, int baseline, int col) {
	int i = 0;
	for (int y = 0; y < g->h; y++) {
		for (int gx = 0; gx < g->w; gx++, i++) {
			const int level = small ? ((bits[i >> 2] >> ((i & 3) * 2)) & 3) * 5 : (bits[i >> 1] >> ((i & 1) * 4)) & 15;
			plot(x + g->left + gx, baseline - g->top + y, col, level);
		}
	}
}

static void glyph(int x, int baseline, int index, int col) {
	drawGlyph(&igmGlyphs[index], igmGlyphBits + igmGlyphs[index].offset, false, x, baseline, col);
}

// One character of the small font centred in a cell of the given width; '.' for what it lacks
static void smallCell(int x, int baseline, int cell, unsigned char c, int col) {
	int index = glyphIndex(c);
	if (index < 0) {
		index = '.' - 0x20;
		col = C_DIM;
	}
	const IgmGlyph *g = &igmSmallGlyphs[index];
	drawGlyph(g, igmSmallGlyphBits + g->offset, true, x + (cell - g->advance) / 2, baseline, col);
}

// Draws len characters of s (all of it when len is negative) and returns the x after them.
static int text(int x, int baseline, const unsigned char *s, int len, int col) {
	for (; len-- && *s; s++) {
		const int index = glyphIndex(*s);
		if (index >= 0) {
			glyph(x, baseline, index, col);
		} else if (gfxFont1bpp && *s >= 0x80) {
			const u8 *rows = gfxFont1bpp + *s * 8;
			for (int y = 0; y < 8; y++) {
				for (int gx = 0; gx < 8; gx++) {
					plot(x + gx, baseline - 7 + y, col, ((rows[y] >> gx) & 1) * 15);
				}
			}
		}
		x += glyphAdvance(index);
	}
	return x;
}

static void textRight(int right, int baseline, const unsigned char *s, int len, int col) {
	text(right - textWidth(s, len), baseline, s, len, col);
}

static void textCenter(int center, int baseline, const unsigned char *s, int len, int col) {
	text(center - textWidth(s, len) / 2, baseline, s, len, col);
}

// Breaks s at spaces into lines no wider than width and returns the baseline after the last one.
static int wrap(int x, int baseline, int width, const unsigned char *s, int col, bool center, int lineHeight) {
	while (*s) {
		while (*s == ' ') {
			s++;
		}
		int len = 0, fit = 0, used = 0;
		while (s[len]) {
			used += glyphAdvance(glyphIndex(s[len]));
			if (used > width) {
				break;
			}
			len++;
			if (s[len] == ' ' || !s[len]) {
				fit = len;
			}
		}
		if (!fit) {
			fit = len ? len : 1;
		}
		if (center) {
			textCenter(x + width / 2, baseline, s, fit, col);
		} else {
			text(x, baseline, s, fit, col);
		}
		s += fit;
		baseline += lineHeight;
	}
	return baseline;
}

static void icon(int x, int y, int index, int col) {
	const u8 *bits = igmIcons[index];
	for (int i = 0; i < 144; i++) {
		plot(x + i % 12, y + i / 12, col, (bits[i >> 1] >> ((i & 1) * 4)) & 15);
	}
}

// Length of a label without the "..." that marks it as opening a screen of its own.
static int labelLength(const unsigned char *s, bool *more) {
	int len = 0;
	while (s[len]) {
		len++;
	}
	*more = len >= 3 && s[len - 1] == '.' && s[len - 2] == '.' && s[len - 3] == '.';
	return *more ? len - 3 : len;
}

#define LEFT 18
#define RIGHT 238
#define ROW_H 16
#define MENU_ROW_H 15
#define PANEL_TOP 34
#define PANEL_BOTTOM 184

// The stripes, a frosted bar with the title (and on the right, right), and the frosted panel below it
static void screen(const unsigned char *title, const unsigned char *right) {
	if (!useBase(BASE_SCREEN)) {
		background();
		frost(6, 6, 250, 28, 11);
		frost(6, PANEL_TOP, 250, PANEL_BOTTOM, 10);
		keepBase(BASE_SCREEN);
	}
	bool more;
	text(LEFT, 21, title, labelLength(title, &more), C_WHITE);
	if (right) {
		textRight(RIGHT, 21, right, -1, C_GRAY);
	}
}

static void row(int y, int height, bool selected) {
	if (selected) {
		roundRect(LEFT - 7, y, RIGHT + 7, y + height - 1, 5, C_BAR);
	}
}

void gfxDrawMenu(const unsigned char *title, const unsigned char *subtitle, const unsigned char *time,
		const GfxMenuRow *rows, int count, int cursor) {
	screen(title, time);
	for (int i = 0; i < count; i++) {
		const int y = PANEL_TOP + 3 + i * MENU_ROW_H;
		const bool selected = i == cursor;
		row(y, MENU_ROW_H, selected);
		icon(LEFT + 1, y + 1, rows[i].icon, selected ? C_RED : C_GRAY);
		bool more;
		text(LEFT + 20, y + 11, rows[i].label, labelLength(rows[i].label, &more), selected ? C_WHITE : C_TEXT);
		if (more) {
			glyph(RIGHT - igmGlyphs[GLYPH_NEXT].advance, y + 11, GLYPH_NEXT, selected ? C_GRAY : C_DIM);
		}
	}
	for (int x = 7; x < 249; x++) {
		plot(x, PANEL_BOTTOM - 17, C_BORDER, 15);
	}
	text(LEFT, PANEL_BOTTOM - 5, subtitle, -1, C_DIM);
}

#define SEGMENT_W 10
#define SEGMENT_GAP 3

// levelCount segments, the first level of them lit
static void segments(int right, int y, int level, int levelCount, bool selected) {
	int x = right - levelCount * (SEGMENT_W + SEGMENT_GAP) + SEGMENT_GAP;
	for (int i = 0; i < levelCount; i++, x += SEGMENT_W + SEGMENT_GAP) {
		const int col = i < level ? (selected ? C_RED : C_GRAY) : (selected ? C_DIM : C_BORDER);
		roundRect(x, y, x + SEGMENT_W, y + 6, 3, col);
	}
}

void gfxDrawOptions(const unsigned char *title, const unsigned char *const *labels, const unsigned char *const *values,
		const int *levels, int levelCount, int count, int cursor, const unsigned char *description) {
	screen(title, NULL);
	for (int i = 0; i < count; i++) {
		const int y = PANEL_TOP + 4 + i * ROW_H;
		const bool selected = i == cursor;
		row(y, ROW_H, selected);
		text(LEFT + 2, y + 12, labels[i], -1, selected ? C_WHITE : C_TEXT);
		const int next = RIGHT - igmGlyphs[GLYPH_NEXT].advance;
		glyph(next, y + 12, GLYPH_NEXT, selected ? C_RED : C_DIM);
		const int valueRight = next - 4;
		int valueWidth;
		if (values[i]) {
			textRight(valueRight, y + 12, values[i], -1, selected ? C_WHITE : C_GRAY);
			valueWidth = textWidth(values[i], -1);
		} else {
			segments(valueRight, y + 5, levels[i], levelCount, selected);
			valueWidth = levelCount * (SEGMENT_W + SEGMENT_GAP) - SEGMENT_GAP;
		}
		glyph(valueRight - valueWidth - 4 - igmGlyphs[GLYPH_PREVIOUS].advance, y + 12, GLYPH_PREVIOUS,
				selected ? C_RED : C_DIM);
	}
	wrap(LEFT, PANEL_TOP + 4 + count * ROW_H + 18, RIGHT - LEFT, description, C_GRAY, false, 14);
}

static void button(int x0, int x1, int y, const unsigned char *label, int col) {
	roundRect(x0, y, x1, y + 20, 10, C_BAR);
	textCenter((x0 + x1) / 2, y + 14, label, -1, col);
}

void gfxDrawQuestion(const unsigned char *message, const unsigned char *yes, const unsigned char *no) {
	if (!useBase(BASE_QUESTION)) {
		background();
		frost(14, 44, 242, 150, 12);
		keepBase(BASE_QUESTION);
	}
	wrap(LEFT + 6, 72, RIGHT - LEFT - 12, message, C_WHITE, true, 15);
	button(30, 124, 118, yes, C_WHITE);
	button(132, 226, 118, no, C_GRAY);
}

static unsigned char *decimal(unsigned char *out, int value, int digits) {
	for (int i = digits - 1; i >= 0; i--) {
		out[i] = '0' + value % 10;
		value /= 10;
	}
	return out + digits;
}

void gfxDrawBanks(const unsigned char *title, int bank, int usable, const unsigned char *countLabel, int count, int max) {
	screen(title, NULL);
	for (int i = 0; i < 4; i++) {
		const int x = 33 + i * 50;
		if (i == bank) {
			roundRect(x, 58, x + 40, 86, 8, C_BAR);
		}
		const unsigned char letter[2] = {'A' + i, 0};
		textCenter(x + 20, 77, letter, -1, i == bank ? C_RED : (usable & (1 << i)) ? C_GRAY : C_BORDER);
	}
	unsigned char counter[8];
	unsigned char *end = decimal(counter, count, 2);
	*end++ = '/';
	*decimal(end, max, 2) = 0;
	text(40, 116, countLabel, -1, C_TEXT);
	textRight(216, 116, counter, -1, count >= max ? C_RED : C_GRAY);
}

static const char hexDigits[] = "0123456789ABCDEF";

#define RAM_TOP (PANEL_TOP + 3)
#define RAM_ROW_H 11
#define RAM_CELL 6
#define RAM_BYTES_X 52
#define RAM_TEXT_X 190

static int ramByteX(int column) {
	return RAM_BYTES_X + column * 16 + (column >= 4 ? 6 : 0);
}

void gfxDrawRamViewer(const unsigned char *title, bool arm7, u32 address, const u8 *bytes, int rows, int cursor, int mode) {
	unsigned char where[14] = {'A', 'R', 'M', arm7 ? '7' : '9', ' '};
	for (int i = 0; i < 8; i++) {
		where[5 + i] = hexDigits[(address >> (28 - i * 4)) & 15];
	}
	where[13] = 0;
	screen(title, where);
	for (int row = 0; row < rows; row++) {
		const int y = RAM_TOP + row * RAM_ROW_H;
		const int baseline = y + 9;
		const u32 rowAddress = address + row * 8;
		for (int i = 0; i < 4; i++) {
			smallCell(LEFT - 2 + i * RAM_CELL, baseline, RAM_CELL, hexDigits[(rowAddress >> (12 - i * 4)) & 15], C_DIM);
		}
		for (int column = 0; column < 8; column++) {
			const int index = row * 8 + column;
			const u8 value = bytes[index];
			const bool selected = mode > 0 && index == cursor;
			int col = column & 1 ? C_GRAY : C_TEXT;
			if (selected) {
				col = mode == 1 ? C_RED : C_WHITE;
				roundRect(ramByteX(column) - 2, y, ramByteX(column) + 2 * RAM_CELL + 2, y + RAM_ROW_H, 4, C_BAR);
				roundRect(RAM_TEXT_X + column * 6 - 1, y, RAM_TEXT_X + column * 6 + 7, y + RAM_ROW_H, 3, C_BAR);
				if (mode == 2) {
					roundRect(ramByteX(column), y + RAM_ROW_H - 2, ramByteX(column) + 2 * RAM_CELL, y + RAM_ROW_H - 1, 0, C_RED);
				}
			}
			smallCell(ramByteX(column), baseline, RAM_CELL, hexDigits[value >> 4], col);
			smallCell(ramByteX(column) + RAM_CELL, baseline, RAM_CELL, hexDigits[value & 15], col);
			smallCell(RAM_TEXT_X + column * 6, baseline, 6, value, selected ? col : C_TEXT);
		}
	}
}

void gfxDrawJump(const unsigned char *title, u32 address, int digit) {
	screen(title, NULL);
	const int cell = 14, x0 = 128 - 4 * cell;
	for (int i = 0; i < 8; i++) {
		const int x = x0 + i * cell;
		if (i == digit) {
			roundRect(x - 1, 92, x + cell + 1, 116, 6, C_BAR);
		}
		const unsigned char c[2] = {hexDigits[(address >> (28 - i * 4)) & 15], 0};
		textCenter(x + cell / 2, 109, c, 1, i == digit ? C_RED : C_WHITE);
	}
}

#ifdef IGM_HOST
// nds-bootstrap's own Please wait and error screens, drawn on a PC by graphics/make_bootloader_images.c
void gfxDrawSplash(const unsigned char *message, bool error, const unsigned char *credit) {
	background();
	frost(14, 50, 242, 142, 14);
	if (error) {
		// An exclamation mark drawn on the circle's centre, as the font's sits off it
		roundRect(119, 62, 137, 80, 9, C_RED);
		roundRect(127, 65, 129, 73, 1, C_WHITE);
		roundRect(127, 75, 129, 77, 1, C_WHITE);
	} else {
		// One still frame of a spinner: eight dots fading behind the brightest
		static const s8 dots[8][2] = {{0, -7}, {5, -5}, {7, 0}, {5, 5}, {0, 7}, {-5, 5}, {-7, 0}, {-5, -5}};
		static const u8 shades[8] = {C_WHITE, C_TEXT, C_GRAY, C_GRAY, C_DIM, C_DIM, C_BORDER, C_BORDER};
		for (int i = 0; i < 8; i++) {
			const int x = 128 + dots[i][0], y = 71 + dots[i][1];
			roundRect(x - 2, y - 2, x + 2, y + 2, 2, shades[(8 - i) & 7]);
		}
	}
	textCenter(128, 96, (const unsigned char *)"nds-bootstrap", -1, C_WHITE);
	textCenter(128, 113, message, -1, error ? C_RED : C_GRAY);
	textCenter(128, 132, credit, -1, C_DIM);
}
#endif
#endif
