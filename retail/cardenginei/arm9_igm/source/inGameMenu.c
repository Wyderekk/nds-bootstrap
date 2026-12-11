#include "inGameMenu.h"

#include <nds/bios.h>
#include <nds/ndstypes.h>
#include <nds/input.h>
#include <nds/interrupts.h>
#include <nds/system.h>
#include <nds/arm9/background.h>
#include <nds/arm9/video.h>
#include <nds/dma.h>

#include "igm_text.h"
#include "locations.h"
#include "cardengine_header_arm9.h"
#include "nds_header.h"
#include "tonccpy.h"

void DC_InvalidateRange(const void *base, u32 size);
void DC_FlushRange(const void *base, u32 size);

#ifndef B4DS
	#define MAX_BRIGHTNESS 5
#else
	#define MAX_BRIGHTNESS 4
#endif

static u8 bgBak[sizeof(igmText.font) * 4];
static u16 bgMapBak[0x300];
static u16 palBak[256];

// For RAM viewer, global so it's persistant
vu32 *address = (vu32*)0x02000000;
static bool arm7Ram = false;
static u8 arm7RamBak[0xC0];

#ifndef B4DS
static u16* vramBak = (u16*)INGAME_MENU_EXT_LOCATION+(0x18200/sizeof(u16));
static u16* bmpBuffer = (u16*)INGAME_MENU_EXT_LOCATION;

#define refreshRateCount 5
static const char* refreshRateText[refreshRateCount] = {"29.9 Hz", "44.9 Hz", "50 Hz", "59.9 Hz", "74.9 Hz"};
static int refreshRates[refreshRateCount] = {30000, 45000, 50, 60000, 75000};
static int refreshRate = 3;
#else
cardengineArm9* volatile ce9 = NULL;

static u16* vramBak = (u16*)INGAME_MENU_EXT_LOCATION_B4DS+(0x18200/sizeof(u16));
static u16* bmpBuffer = (u16*)INGAME_MENU_EXT_LOCATION_B4DS;

// The menu drawn as a picture borrows VRAM H and I, mapped one after the other
// as 48 KiB of 8-bit tiles at 0x06200000, and the first 144 KiB of the menu's
// RAM area, which the card engine saves to the page file first: the frame
// being drawn, the game's H and I, and the backdrop the frames are drawn on.
#include "igmGfx.h"
#define GFX_FRAME ((u8*)INGAME_MENU_EXT_LOCATION_B4DS)
#define GFX_VRAM_BAK ((u8*)INGAME_MENU_EXT_LOCATION_B4DS + 0xC000)
#define GFX_BASE ((u8*)INGAME_MENU_EXT_LOCATION_B4DS + 0x18000)
#define GFX_VRAM ((u8*)0x06200000)
#define GFX_VRAM_SIZE 0xC000
#define GFX_MAP_BASE 23	// 0xB800, over the tiles of the bottom row of cells
#define GFX_TILE_CELLS 0x2E0	// every cell above that row has a tile of its own
#define GFX_PLAIN_TILE 760	// the bottom row is the plain backdrop colour

// Card engine calls that save and restore the RAM the menu borrows
#define SCRATCH_SCREENSHOT 0
#define SCRATCH_MENU 1

static bool bitmapMenu = false;
static u8 vramICr;
#endif

// Header for a 256x192 16 bit (RGBA 565) BMP
const static u8 bmpHeader[] = {
	0x42, 0x4D, 0x46, 0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46, 0x00,
	0x00, 0x00, 0x38, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0xC0, 0x00,
	0x00, 0x00, 0x01, 0x00, 0x10, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x80,
	0x01, 0x00, 0x13, 0x0B, 0x00, 0x00, 0x13, 0x0B, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF8, 0x00, 0x00, 0xE0, 0x07,
	0x00, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

#define KEYS sharedAddr[5]

bool swiDelayEnabled = true;
void mySwiDelay(int delay) {
	if (!swiDelayEnabled) {
		return;
	}

	swiDelay(delay);
}

void SetBrightness(u8 screen, s8 bright) {
	u8 mode = 1;

	if (bright < 0) {
		mode = 2;
		bright = -bright;
	}
	if (bright > 31) {
		bright = 31;
	}
	*(vu16*)(0x0400006C + (0x1000 * screen)) = bright | (mode << 14);
}

void print(int x, int y, const unsigned char *str, FontPalette palette, bool main) {
	u16 *dst = (main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15)) + y * 0x20 + x;
	while(*str)
		*(dst++) = *(str++) | palette << 12;
}

void printCenter(int x, int y, const unsigned char *str, FontPalette palette, bool main) {
	u16 *dst = (main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15)) + y * 0x20 + x;
	const unsigned char *start = str;
	while(*str)
		str++;
	dst += (str - start) / 2;
	while(str != start)
		*(--dst) = *(--str) | palette << 12;
}

void printRight(int x, int y, const unsigned char *str, FontPalette palette, bool main) {
	u16 *dst = (main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15)) + y * 0x20 + x;
	const unsigned char *start = str;
	while(*str)
		str++;
	while(str != start)
		*(dst--) = *(--str) | palette << 12;
}

int printMsg(int y, const unsigned char *str, FontPalette palette, bool main) {
	u16 *dst = main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15);
	while(*str) {
		bool endFound = false;
		int lineLen = 0;
		if (str[0] == 0x20) {
			str++;
		}
		for (int i = 0; i < 0x20; i++) {
			endFound = str[i] == 0;
			if (endFound) {
				break;
			}
			lineLen++;
		}
		if (!endFound) {
			for (int i = 0x20; i >= 0; i--) {
				if (str[i] == 0x20) {
					lineLen = i;
					break;
				}
			}
		}
		if (lineLen > 0) {
			if (igmText.rtl) {
				for (int i = 0; i < lineLen; i++) {
					dst[(y * 0x20) + (0x20 - lineLen) + i] = *(str++) | palette << 12;
				}
			} else {
				for (int i = 0; i < lineLen; i++) {
					dst[(y * 0x20) + i] = *(str++) | palette << 12;
				}
			}
			y++;
		}
		if (y == 0x18) break;
	}
	return y;
}

void printChar(int x, int y, unsigned char c, FontPalette palette, bool main) {
	(main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15))[y * 0x20 + x] = c | palette << 12;
}

void printDec(int x, int y, u32 val, int digits, FontPalette palette, bool main) {
	u16 *dst = (main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15)) + y * 0x20 + x;
	for(int i = digits - 1; i >= 0; i--) {
		*(dst + i) = ('0' + (val % 10)) | palette << 12;
		val /= 10;
	}
}

void printHex(int x, int y, u32 val, u8 bytes, FontPalette palette, bool main) {
	u16 *dst = (main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15)) + y * 0x20 + x;
	for(int i = bytes * 2 - 1; i >= 0; i--) {
		*(dst + i) = ((val & 0xF) >= 0xA ? 'A' + (val & 0xF) - 0xA : '0' + (val & 0xF)) | palette << 12;
		val >>= 4;
	}
}

static void waitForTime(void) {
	while (!(sharedAddr[7] & 0x10000000)) { // Wait for time to be received
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}
}

static void printTime(void) {
	waitForTime();
	#ifndef B4DS
	#define timeYpos 3
	#else
	#define timeYpos 2
	#endif

	u8 hours = (u8)sharedAddr[7];
	u8 minutes = (u8)sharedAddr[8];
	printDec(0x20 - 6, 0x18 - timeYpos, hours, 2, FONT_LIGHT_BLUE, false);
	printChar(0x20 - 4, 0x18 - timeYpos, ':', FONT_LIGHT_BLUE, false);
	printDec(0x20 - 3, 0x18 - timeYpos, minutes, 2, FONT_LIGHT_BLUE, false);
}

#ifndef B4DS
static void printBattery(void) {
	while ((u8)sharedAddr[6] == 0) { // Wait for battery level to be received
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}
	u8 batteryLevel = (u8)sharedAddr[6];
	const char *bars = "\3\3";
	if (batteryLevel & BIT(7)) {
		bars = "\6\6";	// Charging
	} else {
		switch (batteryLevel) {
			default:
				break;
			case 0x1:
			case 0x3:
				bars = "\3\4";
				break;
			case 0x7:
				bars = "\3\5";
				break;
			case 0xB:
				bars = "\4\5";
				break;
			case 0xF:
				bars = "\5\5";
				break;
		}
	}
	print(0x20 - 4, 0x18 - 2, (const unsigned char *)bars, FONT_LIGHT_BLUE, false);
}
#endif

static void waitKeys(u16 keys) {
	// Prevent key repeat for 10 frames
	for(int i = 0; i < 10 && (KEYS & keys); i++) {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}

	u32 status = sharedAddr[6]; // Battery, brightness, volume
	u8 hours = (u8)sharedAddr[7];
	u8 minutes = (u8)sharedAddr[8];

	do {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	} while(!(KEYS & keys) && sharedAddr[6] == status && (u8)sharedAddr[7] == hours && (u8)sharedAddr[8] == minutes);
}

void clearScreen(bool main) {
	toncset16(main ? BG_MAP_RAM(15) : BG_MAP_RAM_SUB(15), 0, 0x300);
}

// The palette and the 1 bit font, as 4 bit tiles, of the menu drawn in text
static void loadTextGraphics(bool exception) {
	toncset16(BG_PALETTE_SUB, igmPal[exception ? 7 : 6], 256);
	for(int i = 0; i < 6; i++) {
		BG_PALETTE_SUB[i * 0x10 + 1] = igmPal[i];
	}

	for(int i = 0; i < sizeof(igmText.font); i++) {	// Load font from 1bpp to 4bpp
		u8 val = igmText.font[i];
		BG_GFX_SUB[i * 2]     = (val & 1) | ((val & 2) << 3) | ((val & 4) << 6) | ((val & 8) << 9);
		val >>= 4;
		BG_GFX_SUB[i * 2 + 1] = (val & 1) | ((val & 2) << 3) | ((val & 4) << 6) | ((val & 8) << 9);
	}
}

#ifdef B4DS
static void scratch(u32 fn, int which) {
	codeJumpWord = fn;
	(*codeJump1)(which);
}

// Saves what the picture borrows: the RAM through the card engine, then VRAM H and I.
static void gfxBegin(void) {
	scratch(ce9->prepareScreenshot, SCRATCH_MENU);
	vramICr = VRAM_I_CR;
	VRAM_I_CR = VRAM_ENABLE | VRAM_I_SUB_BG_0x06208000;
	tonccpy(GFX_VRAM_BAK, GFX_VRAM, GFX_VRAM_SIZE);
	gfxFb = GFX_FRAME;
	gfxBase = GFX_BASE;
	gfxForgetBase();
	gfxFont1bpp = igmText.font;
}

static void gfxEnd(void) {
	tonccpy(GFX_VRAM, GFX_VRAM_BAK, GFX_VRAM_SIZE);
	VRAM_I_CR = vramICr;
	scratch(ce9->saveScreenshot, SCRATCH_MENU);
}

// Hides the screen until present() shows the next frame.
static void bitmapLayout(void) {
	REG_DISPCNT_SUB = MODE_0_2D;
	REG_BG3CNT_SUB = (u16)(BG_MAP_BASE(GFX_MAP_BASE) | BG_TILE_BASE(0) | BG_COLOR_256 | BgSize_T_256x256);
	gfxPalette(BG_PALETTE_SUB);
	u16 *map = (u16*)(GFX_VRAM + GFX_MAP_BASE * 0x800);
	for (int i = 0; i < 0x300; i++) {
		map[i] = i < GFX_TILE_CELLS ? i : GFX_PLAIN_TILE;
	}
	toncset16(GFX_VRAM + GFX_PLAIN_TILE * 64, 0, 32);
}

static void textLayout(void) {
	REG_DISPCNT_SUB = MODE_0_2D;
	REG_BG3CNT_SUB = (u16)(BG_MAP_BASE(15) | BG_TILE_BASE(0) | BgSize_T_256x256);
	loadTextGraphics(false);
	clearScreen(false);
	REG_DISPCNT_SUB = MODE_0_2D | DISPLAY_BG3_ACTIVE;
}

// Copies the frame into the tiles at the start of vertical blank, before the screen draws again.
static void present(void) {
	while (REG_VCOUNT != 191) mySwiDelay(100);
	while (REG_VCOUNT == 191) mySwiDelay(100);
	u32 *dst = (u32*)GFX_VRAM;
	for (int cell = 0; cell < GFX_TILE_CELLS; cell++) {
		const u32 *src = (const u32*)(GFX_FRAME + (cell >> 5) * 8 * GFX_W + (cell & 31) * 8);
		for (int y = 0; y < 8; y++) {
			*dst++ = src[0];
			*dst++ = src[1];
			src += GFX_W / 4;
		}
	}
	REG_DISPCNT_SUB = MODE_0_2D | DISPLAY_BG3_ACTIVE;
}

static const unsigned char *gameTitle(unsigned char *out) {
	const char *title = ((const tNDSHeader*)NDS_HEADER)->gameTitle;
	int len = 0;
	for (; len < 12 && title[len]; len++) {
		if (title[len] < 0x20 || title[len] > 0x7E) {
			return igmText.ndsBootstrap;
		}
		out[len] = title[len];
	}
	while (len > 0 && out[len - 1] == ' ') {
		len--;
	}
	out[len] = 0;
	return len > 0 ? out : igmText.ndsBootstrap;
}

static void drawMenuBitmap(const MenuItem *menuItems, int menuItemCount, int cursorPosition) {
	GfxMenuRow rows[8];
	for (int i = 0; i < menuItemCount; i++) {
		rows[i].label = igmText.menu[menuItems[i]];
		rows[i].icon = menuItems[i];
	}

	waitForTime();
	const u8 hours = (u8)sharedAddr[7];
	const u8 minutes = (u8)sharedAddr[8];
	const unsigned char time[6] = {'0' + hours / 10, '0' + hours % 10, ':', '0' + minutes / 10, '0' + minutes % 10, 0};

	unsigned char subtitle[sizeof(igmText.ndsBootstrap) + sizeof(igmText.version) + 1];
	unsigned char *end = subtitle;
	for (const unsigned char *s = igmText.ndsBootstrap; *s; s++) *end++ = *s;
	*end++ = ' ';
	for (const unsigned char *s = igmText.version; *s; s++) *end++ = *s;
	*end = 0;

	unsigned char title[13];
	gfxDrawMenu(gameTitle(title), subtitle, time, rows, menuItemCount, cursorPosition);
	present();
}

// Shows a screen that only knows how to draw in text, then goes back to the picture.
static void inTextLayout(void (*screen)(void)) {
	if (bitmapMenu) textLayout();
	screen();
	if (bitmapMenu) bitmapLayout();
}
#endif

bool boolQuestion(const unsigned char *str) {
	#ifdef B4DS
	if (bitmapMenu) {
		gfxDrawQuestion(str, igmText.aYes, igmText.bNo);
		present();
	} else
	#endif
	{
		clearScreen(false);

		const int y = printMsg(0, str, FONT_WHITE, false) + 1;
		if (igmText.rtl) {
			printRight(0x20 - 1, y, igmText.aYes, FONT_WHITE, false);
			printRight(0x20 - 1, y + 1, igmText.bNo, FONT_WHITE, false);
		} else {
			print(0, y, igmText.aYes, FONT_WHITE, false);
			print(0, y + 1, igmText.bNo, FONT_WHITE, false);
		}
	}

	do {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	} while(KEYS & KEY_A);

	waitKeys(KEY_A | KEY_B);

	if (KEYS & KEY_A) {
		do {
			while (REG_VCOUNT != 191) mySwiDelay(100);
			while (REG_VCOUNT == 191) mySwiDelay(100);
		} while(KEYS & KEY_A);
		return true;
	} else {
		do {
			while (REG_VCOUNT != 191) mySwiDelay(100);
			while (REG_VCOUNT == 191) mySwiDelay(100);
		} while(KEYS & KEY_B);
	}
	return false;
}

#define VRAM_x(bank) ((u16*)(0x6800000 + (0x0020000 * (bank))))
#define VRAM_x_CR(bank) (((vu8*)0x04000240)[bank])

// VRAM C or D given to the ARM7 can hold code it is running, often the
// wireless library's, so taking it hangs the ARM7, which reads the keys.
static bool bankHeldByArm7(int bank) {
	const u8 cr = VRAM_x_CR(bank);
	return bank >= 2 && (cr & VRAM_ENABLE) && (cr & 7) == 2;
}

// Disabled or mapped to the LCD, so nothing on screen draws from it
static bool bankUnused(int bank) {
	const u8 cr = VRAM_x_CR(bank);
	return !(cr & VRAM_ENABLE) || (cr & 7) == 0;
}

static int nextUsableBank(int bank, int step) {
	for (int b = bank + step; b >= 0 && b <= 3; b += step) {
		if (!bankHeldByArm7(b)) {
			return b;
		}
	}
	return bank;
}

static void screenshot(void) {
	// Try to find the safest bank to capture to: an unused one, else one the ARM7 does not hold
	int vramBank = -1;
	for (int b = 3; b >= 0 && vramBank < 0; b--) {
		if (bankUnused(b)) {
			vramBank = b;
		}
	}
	for (int b = 3; b >= 0 && vramBank < 0; b--) {
		if (!bankHeldByArm7(b)) {
			vramBank = b;
		}
	}
	u8 usableBanks = 0;
	for (int b = 0; b <= 3; b++) {
		if (!bankHeldByArm7(b)) {
			usableBanks |= BIT(b);
		}
	}

	// Use capture mode B if no banks are mapped for main engine
	u8 captureMode = DCAP_MODE_B;
	for(int i = 0; i <= 6; i++) {
		if(VRAM_x_CR(i) & 1)
			captureMode = DCAP_MODE_A;
	}

	// Select bank. It is only taken from the game for the capture itself:
	// mapping each bank to the LCD as the cursor passes it pulled graphics
	// from under the game's screen, or the ARM7's code from under it.
	while(1) {
		#ifdef B4DS
		if (bitmapMenu) {
			gfxDrawBanks(igmText.selectBank, vramBank, usableBanks, igmText.count, igmText.currentScreenshot, 50);
			present();
		} else
		#endif
		{
			clearScreen(false);

			toncset16(BG_MAP_RAM_SUB(15) + 0x20 * 9 + 5, '-', 20);
			printCenter(15, 10, igmText.selectBank, FONT_WHITE, false);
			printChar(15, 12, 'A' + vramBank, FONT_LIGHT_BLUE, false);
			toncset16(BG_MAP_RAM_SUB(15) + 0x20 * 13 + 5, '-', 20);

			FontPalette color = igmText.currentScreenshot == 50 ? FONT_RED : FONT_LIME;
			if(igmText.rtl) {
				printDec(6, 14, igmText.currentScreenshot, 2, color, false);
				printChar(8, 14, '/', color, false);
				printDec(9, 14, 50, 2, color, false);
				printRight(23, 14, igmText.count, 0, false);
			} else {
				print(6, 14, igmText.count, 0, false);
				printDec(19, 14, igmText.currentScreenshot, 2, color, false);
				printChar(21, 14, '/', color, false);
				printDec(22, 14, 50, 2, color, false);
			}
		}

		waitKeys(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_A | KEY_B);

		if (KEYS & (KEY_UP | KEY_LEFT)) {
			vramBank = nextUsableBank(vramBank, -1);
		} else if (KEYS & (KEY_DOWN | KEY_RIGHT)) {
			vramBank = nextUsableBank(vramBank, 1);
		} else if(KEYS & KEY_A && igmText.currentScreenshot < 50) {
			break;
		} else if(KEYS & KEY_B) {
			return;
		}
	}

	#ifdef B4DS
	scratch(ce9->prepareScreenshot, SCRATCH_SCREENSHOT);
	#else
	sharedAddr[4] = 0x50505353;
	while (sharedAddr[4] == 0x50505353) {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}
	#endif

	const u8 vramCr = VRAM_x_CR(vramBank);
	VRAM_x_CR(vramBank) = VRAM_ENABLE; // LCD

	// Backup VRAM bank
	tonccpy(vramBak, VRAM_x(vramBank), 0x18000);

	// A capture ends with the frame after it starts; give up after a few, so it cannot hang the menu
	REG_DISPCAPCNT = DCAP_BANK(vramBank) | DCAP_SIZE(DCAP_SIZE_256x192) | DCAP_MODE(captureMode) | DCAP_ENABLE;
	for (int frame = 0; frame < 4 && (REG_DISPCAPCNT & DCAP_ENABLE); frame++) {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}
	REG_DISPCAPCNT &= ~DCAP_ENABLE;

	tonccpy(bmpBuffer, bmpHeader, sizeof(bmpHeader));

	// ABGR 1555 -> RGB 565
	for (int i = 0; i < 256 * 192; i++) {
		u16 val = VRAM_x(vramBank)[i];
		VRAM_x(vramBank)[i] = ((val >> 10) & 31) | ((val & (31 << 5)) << 1) | ((val & 31) << 11);
	}

	// Write image data, upside down as that's how BMPs want it
	u16 *bmp = bmpBuffer + sizeof(bmpHeader) / sizeof(u16);
	for(int i = 191; i >= 0; i--) {
		tonccpy(bmp, VRAM_x(vramBank) + (i * 256), 256 * sizeof(u16));
		bmp += 256;
	}

	// Restore VRAM bank
	tonccpy(VRAM_x(vramBank), vramBak, 0x18000);
	VRAM_x_CR(vramBank) = vramCr;

	#ifdef B4DS
	scratch(ce9->saveScreenshot, SCRATCH_SCREENSHOT);
	#else
	sharedAddr[4] = 0x544F4853;
	while (sharedAddr[4] == 0x544F4853) {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	}
	DC_InvalidateRange(&igmText.currentScreenshot, 1);
	DC_InvalidateRange((char*)INGAME_MENU_EXT_LOCATION, 0x40000);
	#endif
}

static void manual(void) {
	#ifdef B4DS
	codeJumpWord = ce9->prepareManual;
	(*codeJump)();
	#else
	sharedAddr[4] = 0x4E414D50; // PMAN
	do {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	} while (sharedAddr[4] == 0x4E414D50);
	#endif

	while (1) {
		#ifdef B4DS
		codeJumpWord = ce9->readManual;
		(*codeJump1)(igmText.manualLine);

		print(0, 0, (unsigned char *)0x027FF200, FONT_WHITE, false);
		#else
		DC_InvalidateRange((unsigned char *)INGAME_MENU_EXT_LOCATION, 32 * 24);
		sharedAddr[0] = igmText.manualLine;
		sharedAddr[4] = 0x554E414D; // MANU
		do {
			while (REG_VCOUNT != 191) mySwiDelay(100);
			while (REG_VCOUNT == 191) mySwiDelay(100);
		} while (sharedAddr[4] == 0x554E414D);

		print(0, 0, (unsigned char *)INGAME_MENU_EXT_LOCATION, FONT_WHITE, false);
		#endif

		waitKeys(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_B);
		if(KEYS & KEY_UP) {
			igmText.manualLine -= (KEYS & KEY_R) ? 100 : 1;
		} else if(KEYS & KEY_DOWN) {
			igmText.manualLine += (KEYS & KEY_R) ? 100 : 1;
		} else if(KEYS & KEY_LEFT) {
			igmText.manualLine -= (KEYS & KEY_R) ? 1000 : 23;
			
		} else if(KEYS & KEY_RIGHT) {
			igmText.manualLine += (KEYS & KEY_R) ? 1000 : 23;
		} else if(KEYS & KEY_B) {
			break;
		}

		if(igmText.manualLine < 0)
			igmText.manualLine = 0;
		else if(igmText.manualLine > igmText.manualMaxLine - 23)
			igmText.manualLine = igmText.manualMaxLine - 23 > 0 ? igmText.manualMaxLine - 23 : 0;
	}

	#ifdef B4DS
	codeJumpWord = ce9->restorePreManual;
	(*codeJump)();
	#else
	sharedAddr[4] = 0x4E414D52; // RMAN
	do {
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	} while (sharedAddr[4] == 0x4E414D52);
	#endif
}

static void drawCursor(u8 line) {
	u8 pos = igmText.rtl ? 0x1F : 0;
	// Clear other cursors
	for(int i = 0; i < 0x18; i++)
		BG_MAP_RAM_SUB(15)[i * 0x20 + pos] = 0;

	// Set cursor on the selected line
	BG_MAP_RAM_SUB(15)[line * 0x20 + pos] = igmText.rtl ? '<' : '>';
}

static void drawMainMenu(MenuItem *menuItems, int menuItemCount) {
	clearScreen(false);

	// Print labels
	for(int i = 0; i < menuItemCount; i++) {
		if(igmText.rtl)
			printRight(0x1D, i, igmText.menu[menuItems[i]], FONT_WHITE, false);
		else
			print(2, i, igmText.menu[menuItems[i]], FONT_WHITE, false);
	}

	// Print info
	print(1, 0x18 - 3, igmText.ndsBootstrap, FONT_LIGHT_GRAY, false);
	print(1, 0x18 - 2, igmText.version, FONT_LIGHT_GRAY, false);

	#ifndef B4DS
	// Print battery
	printChar(0x20 - 5, 0x18 - 2, '\2', FONT_LIGHT_BLUE, false);
	printChar(0x20 - 2, 0x18 - 2, '\7', FONT_LIGHT_BLUE, false);
	#endif
}

static void optionsMenu(s32 *mainScreen, u32 consoleModel) {
	OptionsItem optionsItems[8];
	int optionsItemCount = 0;
	optionsItems[optionsItemCount++] = OPTIONS_MAIN_SCREEN;
	#ifndef B4DS
	if(consoleModel < 2) // Not on 3DS
	#endif
		optionsItems[optionsItemCount++] = OPTIONS_BRIGHTNESS;
	#ifndef B4DS
	optionsItems[optionsItemCount++] = OPTIONS_VOLUME;
	optionsItems[optionsItemCount++] = OPTIONS_REFRESH_RATE;
	optionsItems[optionsItemCount++] = OPTIONS_CLOCK_SPEED;
	optionsItems[optionsItemCount++] = OPTIONS_VRAM_MODE;
	#endif

	bool mainScreenChanged = false;

	u8 cursorPosition = 0;
	while(1) {
		#ifdef B4DS
		const unsigned char *labels[8];
		const unsigned char *values[8];
		int levels[8];
		if (!bitmapMenu)
		#endif
			clearScreen(false);

		// Print options
		for(int i = 0; i < optionsItemCount; i++) {
			const unsigned char *optionValue = NULL;
			int optionPercent = 0;
			bool isString = true;
			switch(optionsItems[i]) {
				case OPTIONS_MAIN_SCREEN:
					optionValue = igmText.optionsValues[*mainScreen];
					break;
				case OPTIONS_BRIGHTNESS:
					optionPercent = (u8)(sharedAddr[6] >> 8) * 100 / MAX_BRIGHTNESS;
					isString = false;
					break;
				#ifndef B4DS
				case OPTIONS_VOLUME:
					optionPercent = (u8)(sharedAddr[6] >> 16) * 100 / 31;
					isString = false;
					break;
				case OPTIONS_REFRESH_RATE:
					optionValue = (unsigned char*)refreshRateText[refreshRate];
					break;
				case OPTIONS_CLOCK_SPEED:
					optionValue = igmText.optionsValues[3 + ((REG_SCFG_CLK == 0 ? scfgClkBak : REG_SCFG_CLK) & 1)];
					break;
				case OPTIONS_VRAM_MODE:
					optionValue = igmText.optionsValues[5 + (((REG_SCFG_EXT == 0 ? scfgExtBak : REG_SCFG_EXT) & BIT(13)) >> 13)];
					break;
				#endif
			}

			int digits = optionPercent == 100 ? 3 : (optionPercent >= 10 ? 2 : 1);
			#ifdef B4DS
			if (bitmapMenu) {
				// Brightness is one of the backlight's four levels, or off, so it is drawn as a bar
				labels[i] = igmText.optionsLabels[optionsItems[i]];
				values[i] = optionValue;
				levels[i] = (u8)(sharedAddr[6] >> 8);
			} else
			#endif
			if(igmText.rtl) {
				printRight(0x1D, i, igmText.optionsLabels[optionsItems[i]], FONT_WHITE, false);
				if(isString) {
					print(0, i, optionValue, FONT_WHITE, false);
				} else {
					printDec(0, i, optionPercent, digits, FONT_WHITE, false);
					printChar(0 + digits, i, '%', FONT_WHITE, false);
				}
			} else {
				print(2, i, igmText.optionsLabels[optionsItems[i]], FONT_WHITE, false);
				if(isString) {
					printRight(0x1E, i, optionValue, FONT_WHITE, false);
				} else {
					printDec(0x1E - digits, i, optionPercent, digits, FONT_WHITE, false);
					printChar(0x1E, i, '%', FONT_WHITE, false);
				}
			}
		}
		#ifdef B4DS
		if (bitmapMenu) {
			gfxDrawOptions(igmText.menu[MENU_OPTIONS], labels, values, levels, MAX_BRIGHTNESS, optionsItemCount,
					cursorPosition, igmText.optionsDescriptions[cursorPosition]);
			present();
		} else
		#endif
		{
			drawCursor(cursorPosition);
			printMsg(17, igmText.optionsDescriptions[cursorPosition], FONT_WHITE, false);
		}

		waitKeys(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_B | KEY_SELECT);

		if (KEYS & KEY_UP) {
			if(cursorPosition > 0)
				cursorPosition--;
			else
				cursorPosition = optionsItemCount - 1;
		} else if (KEYS & KEY_DOWN) {
			if(cursorPosition < (optionsItemCount - 1))
				cursorPosition++;
			else
				cursorPosition = 0;
		} else if (KEYS & (KEY_LEFT | KEY_RIGHT)) {
			switch(optionsItems[cursorPosition]) {
				case OPTIONS_MAIN_SCREEN:
					(KEYS & KEY_LEFT) ? (*mainScreen)-- : (*mainScreen)++;
					if(*mainScreen > 2)
						*mainScreen = 0;
					else if(*mainScreen < 0)
						*mainScreen = 2;
					mainScreenChanged = true;
					break;
				case OPTIONS_BRIGHTNESS:
				{
					u8 brightness = (u8)(sharedAddr[6] >> 8);
					if(KEYS & KEY_LEFT && brightness > 0)
						brightness--;
					else if (KEYS & KEY_RIGHT && brightness < MAX_BRIGHTNESS)
						brightness++;

					sharedAddr[0] = brightness;
					sharedAddr[4] = 0x4554494C; // LITE
					while(sharedAddr[4] == 0x4554494C) {
						while (REG_VCOUNT != 191) mySwiDelay(100);
						while (REG_VCOUNT == 191) mySwiDelay(100);
					}
					break;
				}
				#ifndef B4DS
				case OPTIONS_VOLUME:
				{
					u8 volume = (u8)(sharedAddr[6] >> 16);
					if(KEYS & KEY_LEFT && volume > 0)
						volume--;
					else if (KEYS & KEY_RIGHT && volume < 31)
						volume++;

					sharedAddr[0] = volume;
					sharedAddr[4] = 0x554C4F56; // VOLU
					while(sharedAddr[4] == 0x554C4F56) {
						while (REG_VCOUNT != 191) mySwiDelay(100);
						while (REG_VCOUNT == 191) mySwiDelay(100);
					}
					break;
				}
				case OPTIONS_REFRESH_RATE:
					const int prevRefreshRate = refreshRate;
					if (KEYS & KEY_LEFT) {
						refreshRate--;
						if (refreshRate < 0) refreshRate = 0;
					} else {
						refreshRate++;
						if (refreshRate == refreshRateCount) refreshRate = refreshRateCount-1;
					}
					if (refreshRate != prevRefreshRate) {
						sharedAddr[0] = refreshRates[refreshRate];
						sharedAddr[4] = 0x41535046; // FPSA
						while(sharedAddr[4] == 0x41535046) {
							while (REG_VCOUNT != 191) mySwiDelay(100);
							while (REG_VCOUNT == 191) mySwiDelay(100);
						}
						if (sharedAddr[0] == 0xFFFFFFFF) {
							refreshRate = prevRefreshRate;
						} else {
							DC_FlushRange(&refreshRate, 4);
						}
					}
					break;
				case OPTIONS_CLOCK_SPEED:
					REG_SCFG_CLK ^= 1;
					if (waitSysCyclesLoc) {
						if (waitSysCyclesLoc[0] == 0xE92D4008) {
							waitSysCyclesLoc[1] = (REG_SCFG_CLK & BIT(1)) ? 0xE1A00100 : 0xE1A00080;
						} else {
							u16* offsetThumb = (u16*)waitSysCyclesLoc;
							offsetThumb[1] = (REG_SCFG_CLK & BIT(1)) ? 0x0080 : 0x0040;
						}
					}
					break;
				case OPTIONS_VRAM_MODE:
					REG_SCFG_EXT ^= BIT(13);
					break;
				#endif
				default:
					break;
			}
		} else if (KEYS & KEY_B) {
			if (mainScreenChanged) {
				sharedAddr[0] = *mainScreen;
				sharedAddr[4] = 0x53435049; // IPCS
				while(sharedAddr[4] == 0x53435049) {
					while (REG_VCOUNT != 191) mySwiDelay(100);
					while (REG_VCOUNT == 191) mySwiDelay(100);
				}
				#ifdef B4DS
				codeJumpWord = ce9->saveMainScreenSetting;
				(*codeJump)();
				#endif
			}
			return;
		}
	}
}

// The text map lies inside the picture's tiles, so the bitmap menu never clears it
#ifdef B4DS
#define clearTextScreen() do { if (!bitmapMenu) clearScreen(false); } while (0)
#else
#define clearTextScreen() clearScreen(false)
#endif

static void jumpToAddress(void) {
	clearTextScreen();

	u8 cursorPosition = 0;
	while(1) {
		#ifdef B4DS
		if (bitmapMenu) {
			gfxDrawJump(igmText.jumpAddress, (u32)address, 6 - cursorPosition);
			present();
		} else
		#endif
		{
			toncset16(BG_MAP_RAM_SUB(15) + 0x20 * 9 + 5, '-', 20);
			printCenter(15, 10, igmText.jumpAddress, FONT_WHITE, false);
			printHex(11, 12, (u32)address, 4, FONT_LIGHT_BLUE, false);
			BG_MAP_RAM_SUB(15)[0x20 * 12 + 11 + 6 - cursorPosition] = (BG_MAP_RAM_SUB(15)[0x20 * 12 + 11 + 6 - cursorPosition] & ~(0xF << 12)) | 4 << 12;
			toncset16(BG_MAP_RAM_SUB(15) + 0x20 * 13 + 5, '-', 20);
		}

		waitKeys(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_A | KEY_B);

		if(KEYS & KEY_UP) {
			address = (vu32*)(((u32)address & ~(0xF0 << cursorPosition * 4)) | (((u32)address + (0x10 << (cursorPosition * 4))) & (0xF0 << cursorPosition * 4)));
		} else if(KEYS & KEY_DOWN) {
			address = (vu32*)(((u32)address & ~(0xF0 << cursorPosition * 4)) | (((u32)address - (0x10 << (cursorPosition * 4))) & (0xF0 << cursorPosition * 4)));
		} else if(KEYS & KEY_LEFT) {
			if(cursorPosition < 6)
				cursorPosition++;
		} else if(KEYS & KEY_RIGHT) {
			if(cursorPosition > 0)
				cursorPosition--;
		} else if(KEYS & (KEY_A | KEY_B)) {
			return;
		}
	}
}

static void ramViewer(void) {
	clearTextScreen();
	(*changeMpu)();
	#ifdef B4DS
	const int rows = bitmapMenu ? GFX_RAM_ROWS : 23;
	#else
	const int rows = 23;
	#endif

	u8 *arm7RamBuffer = ((u8*)sharedAddr) - 0x74C;
	tonccpy(arm7RamBak, arm7RamBuffer, 0xC0);
	bool ramLoaded = false;
	u8 cursorPosition = 0, mode = 0;
	while(1) {
		u8 *ramPtr = arm7Ram ? arm7RamBuffer : (u8*)address;

		if (arm7Ram && !ramLoaded) {
			sharedAddr[0] = (vu32)arm7RamBuffer;
			sharedAddr[1] = (vu32)address;
			sharedAddr[4] = 0x524D4152; // RAMR
			while (sharedAddr[4] == 0x524D4152) {
				while (REG_VCOUNT != 191) mySwiDelay(100);
				while (REG_VCOUNT == 191) mySwiDelay(100);
			}
		}
		ramLoaded = true;

		#ifdef B4DS
		if (bitmapMenu) {
			gfxDrawRamViewer(igmText.ramViewer, arm7Ram, (u32)address, ramPtr, rows, cursorPosition, mode);
			present();
		} else
		#endif
		{
			unsigned char armText[5] = {'A', 'R', 'M', arm7Ram ? '7' : '9', 0};
			printCenter(14, 0, igmText.ramViewer, FONT_WHITE, false);
			print(27, 0, armText, FONT_LIGHT_BLUE, false);
			printHex(0, 0, (u32)address >> 0x10, 2, FONT_LIGHT_BLUE, false);

			for(int i = 0; i < rows; i++) {
				printHex(0, i + 1, (u32)(address + (i * 2)) & 0xFFFF, 2, FONT_LIGHT_BLUE, false);
				for(int j = 0; j < 4; j++)
					printHex(5 + (j * 2), i + 1, ramPtr[(i * 8) + j], 1, 1 + j % 2, false);
				for(int j = 0; j < 4; j++)
					printHex(14 + (j * 2), i + 1, ramPtr[4 + (i * 8) + j], 1, 1 + j % 2, false);
				for(int j = 0; j < 8; j++)
					printChar(23 + j, i + 1, ramPtr[i * 8 + j], FONT_WHITE, false);
			}

			// Change color of selected byte
			if(mode > 0) {
				// Hex
				u16 loc = 0x20 * (1 + (cursorPosition / 8)) + 5 + ((cursorPosition % 8) * 2) + (cursorPosition % 8 >= 4);
				BG_MAP_RAM_SUB(15)[loc] = (BG_MAP_RAM_SUB(15)[loc] & ~(0xF << 12)) | (3 + mode) << 12;
				BG_MAP_RAM_SUB(15)[loc + 1] = (BG_MAP_RAM_SUB(15)[loc + 1] & ~(0xF << 12)) | (3 + mode) << 12;

				// Text
				loc = 0x20 * (1 + (cursorPosition / 8)) + 23 + (cursorPosition % 8);
				BG_MAP_RAM_SUB(15)[loc] = (BG_MAP_RAM_SUB(15)[loc] & ~(0xF << 12)) | (3 + mode) << 12;
			}
		}

		waitKeys(KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT | KEY_A | KEY_B | KEY_Y | KEY_SELECT);

		if(mode == 0) {
			if(KEYS & KEY_R && KEYS & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT)) {
				if (KEYS & KEY_UP) {
					address -= 0x400;
					ramLoaded = false;
				} else if (KEYS & KEY_DOWN) {
					address += 0x400;
					ramLoaded = false;
				} else if (KEYS & KEY_LEFT) {
					address -= 0x4000;
					ramLoaded = false;
				} else if (KEYS & KEY_RIGHT) {
					address += 0x4000;
					ramLoaded = false;
				}
			} else {
				if (KEYS & KEY_UP) {
					address -= 2;
					ramLoaded = false;
				} else if (KEYS & KEY_DOWN) {
					address += 2;
					ramLoaded = false;
				} else if (KEYS & KEY_LEFT) {
					address -= 2 * rows;
					ramLoaded = false;
				} else if (KEYS & KEY_RIGHT) {
					address += 2 * rows;
					ramLoaded = false;
				} else if (KEYS & KEY_A) {
					mode = 1;
				} else if (KEYS & KEY_B) {
					return;
				} else if(KEYS & KEY_Y) {
					jumpToAddress();
					clearTextScreen();
					ramLoaded = false;
				}else if (KEYS & KEY_SELECT) {
					arm7Ram = !arm7Ram;
					ramLoaded = false;
				}
			}
		} else if(mode == 1) {
			if (KEYS & KEY_UP) {
				if(cursorPosition >= 8)
					cursorPosition -= 8;
				else
					address -= 2;
			} else if (KEYS & KEY_DOWN) {
				if(cursorPosition < 8 * (rows - 1))
					cursorPosition += 8;
				else
					address += 2;
			} else if (KEYS & KEY_LEFT) {
				if(cursorPosition > 0)
					cursorPosition--;
			} else if (KEYS & KEY_RIGHT) {
				if(cursorPosition < 8 * rows - 1)
					cursorPosition++;
			} else if (KEYS & KEY_A) {
				mode = 2;
			} else if (KEYS & KEY_B) {
				mode = 0;
			} else if(KEYS & KEY_Y) {
				jumpToAddress();
				clearTextScreen();
			}
		} else if(mode == 2) {
			if (KEYS & KEY_UP) {
				ramPtr[cursorPosition]++;
			} else if (KEYS & KEY_DOWN) {
				ramPtr[cursorPosition]--;
			} else if (KEYS & KEY_LEFT) {
				ramPtr[cursorPosition] -= 0x10;
			} else if (KEYS & KEY_RIGHT) {
				ramPtr[cursorPosition] += 0x10;
			} else if (KEYS & (KEY_A | KEY_B)) {
				if(arm7Ram) {
					sharedAddr[0] = (vu32)arm7RamBuffer;
					sharedAddr[1] = (vu32)address;
					sharedAddr[2] = cursorPosition;
					sharedAddr[4] = 0x574D4152; // RAMW
					while (sharedAddr[4] == 0x574D4152) {
						while (REG_VCOUNT != 191) mySwiDelay(100);
						while (REG_VCOUNT == 191) mySwiDelay(100);
					}
					ramLoaded = false;
				}
				mode = 1;
			}
		}
	}
	tonccpy(arm7RamBuffer, arm7RamBak, 0xC0);
	(*revertMpu)();
}

// The game's ARM7, and its sound with it, runs on as soon as it hears EXIT,
// so the borrowed RAM is given back before that, the screen dark meanwhile.
static void leaveBitmap(void) {
	#ifdef B4DS
	if (bitmapMenu) {
		SetBrightness(1, -16);
		gfxEnd();
		bitmapMenu = false;
	}
	#endif
}

u32 inGameMenu(s32 *mainScreen, u32 consoleModel, s32 *exceptionRegisters) {
	// If we were given exception registers, then we're handling an exception
	bool exception = (exceptionRegisters != 0);

	#ifdef B4DS
	static bool ce9Set = false;
	if (!ce9Set) {
		ce9 = (cardengineArm9*)consoleModel;
		ce9Set = true;
	}
	#endif

	u32 res = 0;

	u32 dispcnt = REG_DISPCNT_SUB;
	u16 bg0cnt = REG_BG0CNT_SUB;
	u16 bg1cnt = REG_BG1CNT_SUB;
	u16 bg2cnt = REG_BG2CNT_SUB;
	u16 bg3cnt = REG_BG3CNT_SUB;

	u8 vramCCr = VRAM_C_CR;
	u8 vramHCr = VRAM_H_CR;

	u16 powercnt = REG_POWERCNT;

	u16 masterBright = *(vu16*)0x0400106C;

	#ifdef B4DS
	// A repeating DMA started by each line or frame of the display walks on
	// through RAM while the game, which restarts it each frame, is stopped
	// here, and draws what it finds there; stop those until the menu closes.
	u32 displayDmas[4];
	for (int i = 0; i < 4; i++) {
		displayDmas[i] = DMA_CR(i);
		const u32 timing = (displayDmas[i] >> 27) & 7;
		if ((displayDmas[i] & DMA_ENABLE) && (displayDmas[i] & DMA_REPEAT) && timing >= 1 && timing <= 4) {
			DMA_CR(i) = displayDmas[i] & ~DMA_ENABLE;
		} else {
			displayDmas[i] = 0;
		}
	}
	#endif

	REG_DISPCNT_SUB = MODE_0_2D | DISPLAY_BG3_ACTIVE;
	REG_BG0CNT_SUB = 0;
	REG_BG1CNT_SUB = 0;
	REG_BG2CNT_SUB = 0;
	REG_BG3CNT_SUB = (u16)(BG_MAP_BASE(15) | BG_TILE_BASE(0) | BgSize_T_256x256);

	if(VRAM_C_CR & 4) // If VRAM C is mapped to sub bg, unmap it
		VRAM_C_CR = VRAM_C_LCD;
	VRAM_H_CR = VRAM_ENABLE | VRAM_H_SUB_BG;

	REG_BG3VOFS_SUB = 0;
	REG_BG3HOFS_SUB = 0;

	// If main screen is on auto, then force the bottom
	REG_POWERCNT |= POWER_SWAP_LCDS;

	SetBrightness(1, 0);
	REG_MOSAIC_SUB = 0; // Register is write only, can't back up
	REG_BLDCNT_SUB = 0; // Register is write only, can't back up
	REG_BLDALPHA_SUB = 0; // Register is write only, can't back up
	REG_BLDY_SUB = 0; // Register is write only, can't back up

	#ifdef B4DS
	// Hebrew is drawn right to left, which only the text menu knows how to do
	bitmapMenu = !exception && !igmText.rtl;
	if (bitmapMenu) {
		// Dark until the menu is drawn: saving the borrowed RAM takes a moment
		SetBrightness(1, -16);
		gfxBegin();
	}
	#endif

	tonccpy(bgMapBak, BG_MAP_RAM_SUB(15), sizeof(bgMapBak));	// Backup BG_MAP_RAM
	clearScreen(false);

	tonccpy(palBak, BG_PALETTE_SUB, sizeof(palBak));	// Backup the palette
	tonccpy(bgBak, BG_GFX_SUB, sizeof(igmText.font) * 4);	// Backup the original graphics
	loadTextGraphics(exception);

	// Let ARM7 know the menu loaded
	sharedAddr[5] = 0x59444552; // 'REDY'

	MenuItem menuItems[8];
	int menuItemCount = 0;
	if(!exception)
		menuItems[menuItemCount++] = MENU_EXIT;
	menuItems[menuItemCount++] = MENU_RESET;
	menuItems[menuItemCount++] = MENU_SCREENSHOT;
	if(igmText.manualMaxLine > 0 && !exception)
		menuItems[menuItemCount++] = MENU_MANUAL;
	menuItems[menuItemCount++] = MENU_RAM_DUMP;
	if(!exception)
		menuItems[menuItemCount++] = MENU_OPTIONS;
	menuItems[menuItemCount++] = MENU_RAM_VIEWER;
	menuItems[menuItemCount++] = MENU_QUIT;

	if(exception) {
		showException(exceptionRegisters);
	}

	// Wait for keys to be released
	#ifdef B4DS
	if (bitmapMenu) {
		bitmapLayout();
		drawMenuBitmap(menuItems, menuItemCount, 0);
		SetBrightness(1, 0);
	} else
	#endif
	{
		drawMainMenu(menuItems, menuItemCount);
		drawCursor(0);
	}
	do {
		#ifdef B4DS
		if (!bitmapMenu)
		#endif
			printTime();
		#ifndef B4DS
		printBattery();
		#endif
		while (REG_VCOUNT != 191) mySwiDelay(100);
		while (REG_VCOUNT == 191) mySwiDelay(100);
	} while(KEYS & igmText.hotkey);

	u8 cursorPosition = 0;
	while (sharedAddr[4] == 0x554E454D) {
		#ifdef B4DS
		if (bitmapMenu) {
			drawMenuBitmap(menuItems, menuItemCount, cursorPosition);
		} else
		#endif
		{
			drawMainMenu(menuItems, menuItemCount);
			drawCursor(cursorPosition);
			printTime();
			#ifndef B4DS
			printBattery();
			#endif
		}

		if(exception)
			waitKeys(KEY_UP | KEY_DOWN | KEY_A);
		else
			waitKeys(KEY_UP | KEY_DOWN | KEY_A | KEY_B);

		if (KEYS & KEY_UP) {
			if (cursorPosition > 0)
				cursorPosition--;
			else
				cursorPosition = menuItemCount - 1;
		} else if (KEYS & KEY_DOWN) {
			if (cursorPosition < (menuItemCount - 1))
				cursorPosition++;
			else
				cursorPosition = 0;
		} else if (KEYS & KEY_A) {
			switch(menuItems[cursorPosition]) {
				case MENU_EXIT:
					do {
						while (REG_VCOUNT != 191) mySwiDelay(100);
						while (REG_VCOUNT == 191) mySwiDelay(100);
					} while(KEYS & KEY_A);
					// sharedAddr[1] = 0;
					leaveBitmap();
					sharedAddr[4] = 0x54495845; // EXIT
					while (sharedAddr[4] != 0) swiDelay(100);
					break;
				case MENU_RESET:
					if (boolQuestion(igmText.resetGameMessage)) {
						extern bool exceptionPrinted;
						exceptionPrinted = false;
						res = 0x52534554; // TESR
						sharedAddr[3] = res;
						sharedAddr[4] = 0x54455352; // RSET
					}
					break;
				case MENU_SCREENSHOT:
					screenshot();
					break;
				case MENU_MANUAL:
					#ifdef B4DS
					inTextLayout(manual);
					#else
					manual();
					#endif
					break;
				case MENU_RAM_DUMP:
					#ifndef B4DS
					sharedAddr[4] = 0x444D4152; // RAMD
					while (sharedAddr[4] == 0x444D4152) {
						while (REG_VCOUNT != 191) mySwiDelay(100);
						while (REG_VCOUNT == 191) mySwiDelay(100);
					}
					#else
					// sharedAddr[1] = 0;
					res = 0x444D4152; // RAMD
					sharedAddr[3] = res;
					leaveBitmap();
					sharedAddr[4] = 0x54495845; // EXIT
					while (sharedAddr[4] != 0) swiDelay(100);
					#endif
					break;
				case MENU_OPTIONS:
					optionsMenu(mainScreen, consoleModel);
					break;
				case MENU_RAM_VIEWER:
					ramViewer();
					break;
				case MENU_QUIT:
					if (boolQuestion(igmText.quitGameMessage)) {
						res = 0x54495845; // EXIT
						sharedAddr[3] = res;
						sharedAddr[4] = 0x54495551; // QUIT
					}
					break;
				default:
					break;
			}
		} else if (KEYS & KEY_B && !exception) {
			do {
				while (REG_VCOUNT != 191) mySwiDelay(100);
				while (REG_VCOUNT == 191) mySwiDelay(100);
			} while(KEYS & KEY_B);
			// sharedAddr[1] = 0;
			leaveBitmap();
			sharedAddr[4] = 0x54495845; // EXIT
			while (sharedAddr[4] != 0) swiDelay(100);
		} /* else if (KEYS & KEY_R && !exception) {
			do {
				while (REG_VCOUNT != 191) mySwiDelay(100);
				while (REG_VCOUNT == 191) mySwiDelay(100);
			} while(KEYS & KEY_R);
			sharedAddr[1] = 1;
			sharedAddr[4] = 0x54495845; // EXIT
			while (sharedAddr[4] != 0) swiDelay(100);
		} */
	}

	leaveBitmap();
	tonccpy(BG_MAP_RAM_SUB(15), bgMapBak, sizeof(bgMapBak));	// Restore BG_MAP_RAM
	tonccpy(BG_PALETTE_SUB, palBak, sizeof(palBak));	// Restore the palette
	tonccpy(BG_GFX_SUB, bgBak, sizeof(igmText.font) * 4);	// Restore the original graphics

	*(vu16*)0x0400106C = masterBright;

	#ifdef B4DS
	for (int i = 0; i < 4; i++) {
		if (displayDmas[i]) {
			DMA_CR(i) = displayDmas[i];
		}
	}
	#endif

	REG_DISPCNT_SUB = dispcnt;
	REG_BG0CNT_SUB = bg0cnt;
	REG_BG1CNT_SUB = bg1cnt;
	REG_BG2CNT_SUB = bg2cnt;
	REG_BG3CNT_SUB = bg3cnt;

	VRAM_C_CR = vramCCr;
	VRAM_H_CR = vramHCr;

	REG_POWERCNT = powercnt;

	if(*mainScreen == 1)
		REG_POWERCNT &= ~POWER_SWAP_LCDS;
	else if(*mainScreen == 2)
		REG_POWERCNT |= POWER_SWAP_LCDS;

	return res;
}