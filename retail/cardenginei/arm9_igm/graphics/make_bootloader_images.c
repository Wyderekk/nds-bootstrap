// Draws nitrofiles/bootloader_images.lz77: nds-bootstrap's Please wait and error
// screens, two 256x192 BMP16 pictures, with the in-game menu's renderer.
//
//   gcc -DIGM_HOST -DB4DS -I../source make_bootloader_images.c ../source/igmGfx.c ../source/igmGraphicsData.c -o make_bootloader_images
//   ./make_bootloader_images ../../../nitrofiles/bootloader_images.lz77
//   lzss -ewo ../../../nitrofiles/bootloader_images.lz77
//
// The loader turns the pictures, with the ESRB notice, into one 256-colour
// palette, so between them they may use at most 241 colours; this counts them.
#include <stdio.h>
#include "igmGfx.h"

void gfxDrawSplash(const unsigned char *message, bool error, const unsigned char *credit);

static u8 frame[256 * 192];
static u16 picture[2][256 * 192];

int main(int argc, char **argv) {
	if (argc != 2) {
		fprintf(stderr, "usage: %s output\n", argv[0]);
		return 1;
	}
	u16 palette[256];
	gfxPalette(palette);
	gfxFb = frame;
	const unsigned char *credit = (const unsigned char *)"2016-2026 ahezard & Rocket Robz";
	const unsigned char *messages[2] = {(const unsigned char *)"Please wait...", (const unsigned char *)"An error has occurred."};
	static bool used[0x10000];
	int colours = 0;
	for (int i = 0; i < 2; i++) {
		gfxDrawSplash(messages[i], i == 1, credit);
		for (int p = 0; p < 256 * 192; p++) {
			// Bit 15 set: the loader takes a colour of 0 for an empty palette entry
			picture[i][p] = palette[frame[p]] | 0x8000;
			if (!used[picture[i][p]]) {
				used[picture[i][p]] = true;
				colours++;
			}
		}
	}
	FILE *out = fopen(argv[1], "wb");
	if (!out || fwrite(picture, sizeof(picture), 1, out) != 1) {
		perror(argv[1]);
		return 1;
	}
	fclose(out);
	printf("%d colours\n", colours);
	return colours > 241;
}
