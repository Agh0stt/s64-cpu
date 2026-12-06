/* render_ppm.c -- takes a raw 80x25x2-byte VGA text cell dump (as
 * produced by dump_screen) on stdin and rasterizes it to a binary PPM
 * on stdout, using the exact glyph font and 16-color VGA palette that
 * emu/sdl_main.c uses -- just without needing SDL/a display. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "../emu/font_cell.h"

#define COLS 80
#define ROWS 25
#define CELL_W FONT_CELL_W
#define CELL_H FONT_CELL_H
#define IMG_W (COLS * CELL_W)
#define IMG_H (ROWS * CELL_H)

typedef struct { uint8_t r, g, b; } RGB;

static const RGB vga_palette[16] = {
    {0x00,0x00,0x00}, {0x00,0x00,0xAA}, {0x00,0xAA,0x00}, {0x00,0xAA,0xAA},
    {0xAA,0x00,0x00}, {0xAA,0x00,0xAA}, {0xAA,0x55,0x00}, {0xAA,0xAA,0xAA},
    {0x55,0x55,0x55}, {0x55,0x55,0xFF}, {0x55,0xFF,0x55}, {0x55,0xFF,0xFF},
    {0xFF,0x55,0x55}, {0xFF,0x55,0xFF}, {0xFF,0xFF,0x55}, {0xFF,0xFF,0xFF},
};

static RGB img[IMG_H][IMG_W];

static void draw_glyph(int cell_x, int cell_y, uint8_t ch, RGB fg, RGB bg) {
    const uint16_t *rows = (ch >= FONT_CELL_FIRST && ch <= FONT_CELL_LAST)
                          ? font_cell[ch - FONT_CELL_FIRST]
                          : font_cell['?' - FONT_CELL_FIRST];
    for (int y = 0; y < CELL_H; y++) {
        uint16_t bits = rows[y];
        for (int x = 0; x < CELL_W; x++) {
            int set = (bits >> (15 - x)) & 1;
            img[cell_y + y][cell_x + x] = set ? fg : bg;
        }
    }
}

int main(void) {
    uint8_t buf[COLS * ROWS * 2];
    size_t n = fread(buf, 1, sizeof(buf), stdin);
    if (n != sizeof(buf)) {
        fprintf(stderr, "render_ppm: expected %zu bytes, got %zu\n", sizeof(buf), n);
        return 1;
    }

    for (int row = 0; row < ROWS; row++) {
        for (int col = 0; col < COLS; col++) {
            int idx = (row * COLS + col) * 2;
            uint8_t ch   = buf[idx];
            uint8_t attr = buf[idx + 1];
            RGB fg = vga_palette[attr & 0x0F];
            RGB bg = vga_palette[(attr >> 4) & 0x0F];
            draw_glyph(col * CELL_W, row * CELL_H, ch, fg, bg);
        }
    }

    printf("P6\n%d %d\n255\n", IMG_W, IMG_H);
    fwrite(img, sizeof(RGB), IMG_W * IMG_H, stdout);
    return 0;
}
