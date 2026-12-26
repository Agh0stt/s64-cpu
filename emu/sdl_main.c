/* sdl_main.c — SDL2 window frontend for s64emu.
 *
 * This is a SECOND frontend, separate from emu/main.c (the terminal
 * debugger). Same CPU/memory/mmio libraries underneath -- this one
 * just opens a real window, uploads the VGA framebuffer to it every
 * frame, and forwards real host keyboard/mouse events into the
 * emulated KBD/MOUSE MMIO registers instead of a test harness
 * faking them.
 *
 * Build (needs libsdl2-dev):
 *   gcc -Wall -Wextra -std=c99 -O2 -I include $(pkg-config --cflags sdl2) \
 *       emu/sdl_main.c -L. -lS64 $(pkg-config --libs sdl2) -lm -o s64emu-sdl
 *
 * Run:
 *   ./s64emu-sdl path/to/program.x64 [--max-steps N] [--nooverlay]
 *
 * Window title bar shows halted/running state and overlay on/off.
 * Close the window or press ESC to quit. Press O to toggle the text
 * overlay live (draws the VGA text buffer on top of the framebuffer
 * while in FB mode -- see docs/S64-devices.md §8: both buffers are
 * always present in memory, VGA_MODE just picks which one is
 * *displayed*). The overlay is real device state (VGA_CTRL_OVERLAY,
 * §3) -- ON by default at reset, guest code can read/write it too,
 * and the O key here just flips the same register a program would.
 * --nooverlay starts it off instead.
 */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/s64.h"
#include "../lib/cpu.h"
#include "../lib/memory.h"
#include "../lib/loader.h"
#include "../lib/mmio.h"
#include "font_cell.h"

/* text-mode cell colors: classic 16-color VGA palette, indexed by the
 * low/high nibble of each cell's attribute byte (see docs/S64-devices.md
 * §2). */
static const Uint32 vga_palette[16] = {
    0xFF000000, 0xFF0000AA, 0xFF00AA00, 0xFF00AAAA,
    0xFFAA0000, 0xFFAA00AA, 0xFFAA5500, 0xFFAAAAAA,
    0xFF555555, 0xFF5555FF, 0xFF55FF55, 0xFF55FFFF,
    0xFFFF5555, 0xFFFF55FF, 0xFFFFFF55, 0xFFFFFFFF,
};

/* Draw one text cell's glyph. font_cell.h is rasterized directly at
 * FONT_CELL_W x FONT_CELL_H (10x24 by default -- the real cell size
 * for the 800x600 / 80x25 default grid), so no stretching happens for
 * the common case; if the window is resized to a different cell size
 * this still scales, just from the correct native proportions instead
 * of a square 8x8 glyph, so distortion is far less visible. If
 * bg_opaque is nonzero, every pixel in the cell is written (normal
 * text mode: solid bg fill). If zero, only glyph-set pixels are
 * written and everything else is left untouched -- this is what makes
 * the overlay path draw text "on top of" the framebuffer instead of
 * stomping it with black. */
static void draw_glyph(Uint32 *pixels, int win_w, int win_h,
                        int cell_x, int cell_y, int cell_w, int cell_h,
                        u8 ch, Uint32 fg, Uint32 bg, int bg_opaque) {
    const uint16_t *rows = (ch >= FONT_CELL_FIRST && ch <= FONT_CELL_LAST)
                          ? font_cell[ch - FONT_CELL_FIRST]
                          : font_cell['?' - FONT_CELL_FIRST];
    for (int y = 0; y < cell_h; y++) {
        int fy = (y * FONT_CELL_H) / cell_h;
        uint16_t bits = rows[fy];
        for (int x = 0; x < cell_w; x++) {
            int fx = (x * FONT_CELL_W) / cell_w;
            int set = (bits >> (15 - fx)) & 1;
            int px = cell_x + x, py = cell_y + y;
            if (px >= win_w || py >= win_h) continue;
            if (set) pixels[py * win_w + px] = fg;
            else if (bg_opaque) pixels[py * win_w + px] = bg;
        }
    }
}

/* minimal syscall handler, same shape as emu/main.c's -- SDL frontend
 * doesn't need stdin/stdout interaction, only exit() matters here */
void cpu_syscall(S64CPU *cpu, u8 num) {
    switch (num) {
    case SYS_EXIT: cpu->halted = 1; break;
    default: cpu->regs[0] = (u64)-1; break;
    }
}

/* PS/2 set-1 scancodes for the handful of keys we bother mapping --
 * extend this table as you need more keys */
static u8 sdl_scancode_to_ps2(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_A: return 0x1E;
    case SDL_SCANCODE_B: return 0x30;
    case SDL_SCANCODE_C: return 0x2E;
    case SDL_SCANCODE_D: return 0x20;
    case SDL_SCANCODE_E: return 0x12;
    case SDL_SCANCODE_SPACE: return 0x39;
    case SDL_SCANCODE_RETURN: return 0x1C;
    case SDL_SCANCODE_ESCAPE: return 0x01;
    case SDL_SCANCODE_UP: return 0x48;
    case SDL_SCANCODE_DOWN: return 0x50;
    case SDL_SCANCODE_LEFT: return 0x4B;
    case SDL_SCANCODE_RIGHT: return 0x4D;
    default: return 0x00; /* unmapped -- dropped, not pushed */
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr,
                "usage: %s [file.x64] [--firmware fw.x64] [--disk img.img]\n"
                "          [--cdrom img.img] [--max-steps N] [--nooverlay]\n"
                "\n"
                "The OS file is optional if --firmware and --disk are both\n"
                "given and the disk image already contains a bootloader/kernel\n"
                "at sector 0 -- same real-boot rule as s64emu, see emu/main.c.\n",
                argv[0]);
        return 1;
    }

    u64 max_steps = 0; /* 0 = unlimited */
    int force_no_overlay = 0;
    const char *file       = NULL;
    const char *fw_path    = NULL;
    const char *disk_path  = NULL;
    const char *cdrom_path = NULL;

    /* flexible any-order parsing, same shape as emu/main.c -- argv[1]
     * is no longer assumed to always be the file, since it can now be
     * legitimately absent (disk-boot path) */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--max-steps") && i + 1 < argc)
            max_steps = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--nooverlay"))
            force_no_overlay = 1;
        else if (!strcmp(argv[i], "--firmware") && i + 1 < argc)
            fw_path = argv[++i];
        else if (!strcmp(argv[i], "--disk") && i + 1 < argc)
            disk_path = argv[++i];
        else if (!strcmp(argv[i], "--cdrom") && i + 1 < argc)
            cdrom_path = argv[++i];
        else if (argv[i][0] != '-')
            file = argv[i];
    }

    if (!file && !fw_path) {
        fprintf(stderr, "sdl frontend: need a program file or --firmware\n");
        return 1;
    }

    if (mem_init()) return 1;
    /* mem_init() -> mmio_init() already defaults VGA_CTRL_OVERLAY to ON
     * (see docs/S64-devices.md §3) -- this is real device reset state,
     * not a frontend default, so a guest program sees it too. */
    if (force_no_overlay) mmio_vga_set_overlay(0);

    S64CPU cpu;
    cpu_init(&cpu, S64_MODE_64BIT);
    /* cpu_init() follows MEM_RESET_VECTOR (seeded to MEM_FW_BASE by
     * mem_init). loader_load_fw() later updates the vector and resets
     * through it, matching the terminal frontend. */

    if (disk_path  && mmio_disk_attach(disk_path, 0))  { return 1; }
    if (cdrom_path && mmio_cdrom_attach(cdrom_path))   { return 1; }

    /* stage the OS in RAM if given -- this also sets cpu.pc to the
     * OS's own entry, which is only correct as a final state when no
     * firmware follows (dev-shortcut path, old behavior preserved) */
    if (file && loader_load(file, &cpu)) {
        fprintf(stderr, "sdl frontend: failed to load '%s'\n", file);
        return 1;
    }

    /* Firmware load sets the reset vector to its SXF entry and resets
     * through that vector. */
    if (fw_path && loader_load_fw(fw_path, &cpu)) {
        fprintf(stderr, "sdl frontend: failed to load firmware '%s'\n", fw_path);
        return 1;
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    int win_w = (int)mmio_vga_width();
    int win_h = (int)mmio_vga_height();
    if (win_w <= 0) win_w = VGA_FB_DEFAULT_W;
    if (win_h <= 0) win_h = VGA_FB_DEFAULT_H;

    SDL_Window *win = SDL_CreateWindow("s64emu",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        win_w, win_h, SDL_WINDOW_SHOWN);
    if (!win) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);

    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, win_w, win_h);

    Uint32 *pixels = malloc((size_t)win_w * win_h * 4);

    int running = 1;
    u64 steps = 0;
    /* run a batch of CPU steps between each rendered frame -- rendering
     * every single instruction would be needlessly slow */
    const u64 STEPS_PER_FRAME = 20000;

    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) running = 0;
            else if (ev.type == SDL_KEYDOWN) {
                if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) running = 0;
                else if (ev.key.keysym.scancode == SDL_SCANCODE_O)
                    mmio_vga_set_overlay(!mmio_vga_overlay());
                    /* same register a guest program can write to --
                     * see docs/S64-devices.md §3 / VGA_CTRL_OVERLAY */
                u8 sc = sdl_scancode_to_ps2(ev.key.keysym.scancode);
                if (sc) mmio_kbd_push(sc);
            }
            else if (ev.type == SDL_MOUSEMOTION || ev.type == SDL_MOUSEBUTTONDOWN
                     || ev.type == SDL_MOUSEBUTTONUP) {
                int mx, my;
                Uint32 btns = SDL_GetMouseState(&mx, &my);
                u8 b = 0;
                if (btns & SDL_BUTTON(SDL_BUTTON_LEFT))   b |= MOUSE_BTN_LEFT;
                if (btns & SDL_BUTTON(SDL_BUTTON_RIGHT))  b |= MOUSE_BTN_RIGHT;
                if (btns & SDL_BUTTON(SDL_BUTTON_MIDDLE)) b |= MOUSE_BTN_MIDDLE;
                mmio_mouse_set((u32)mx, (u32)my, b);
            }
        }

        if (!cpu.halted) {
            for (u64 i = 0; i < STEPS_PER_FRAME && !cpu.halted; i++) {
                if (cpu_step(&cpu) != 0) break;
                steps++;
                if (max_steps && steps >= max_steps) { cpu.halted = 1; break; }
            }
        }

        /* ── render current frame ── */
        int fb_mode = (mmio_vga_mode() == VGA_MODE_FB);
        int cell_w = win_w / VGA_TEXT_COLS;
        int cell_h = win_h / VGA_TEXT_ROWS;
        const u8 *text = mmio_vga_text_ptr();

        if (fb_mode) {
            const u8 *fb = mmio_vga_fb_ptr();
            memcpy(pixels, fb, (size_t)win_w * win_h * 4);
            if (mmio_vga_overlay()) {
                /* text-over-graphics: both buffers are always live in
                 * memory (docs/S64-devices.md §8), so the text buffer's
                 * content is still there even though VGA_MODE picked the
                 * framebuffer for display -- draw it on top, glyph-only
                 * (bg_opaque=0) so the framebuffer shows through
                 * everywhere the glyph doesn't have ink. */
                for (int row = 0; row < VGA_TEXT_ROWS; row++) {
                    for (int col = 0; col < VGA_TEXT_COLS; col++) {
                        int idx = (row * VGA_TEXT_COLS + col) * 2;
                        u8 ch = text[idx];
                        if (!ch || ch == ' ') continue;
                        u8 attr = text[idx + 1];
                        Uint32 fg = vga_palette[attr & 0x0F];
                        draw_glyph(pixels, win_w, win_h, col * cell_w,
                                   row * cell_h, cell_w, cell_h, ch, fg,
                                   0, 0);
                    }
                }
            }
        } else {
            for (int i = 0; i < win_w * win_h; i++) pixels[i] = 0xFF000000;
            for (int row = 0; row < VGA_TEXT_ROWS; row++) {
                for (int col = 0; col < VGA_TEXT_COLS; col++) {
                    int idx = (row * VGA_TEXT_COLS + col) * 2;
                    u8 ch = text[idx];
                    u8 attr = text[idx + 1];
                    Uint32 fg = vga_palette[attr & 0x0F];
                    Uint32 bg = vga_palette[(attr >> 4) & 0x0F];
                    draw_glyph(pixels, win_w, win_h, col * cell_w,
                               row * cell_h, cell_w, cell_h,
                               ch ? ch : ' ', fg, bg, 1);
                }
            }
        }

        SDL_UpdateTexture(tex, NULL, pixels, win_w * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);

        char title[160];
        snprintf(title, sizeof(title),
                 "s64emu — %s — steps=%llu — [O] overlay: %s",
                 cpu.halted ? "HALTED" : "running",
                 (unsigned long long)steps,
                 mmio_vga_overlay() ? "ON" : "off");
        SDL_SetWindowTitle(win, title);

        if (cpu.halted) SDL_Delay(16); /* idle without busy-looping */
    }

    free(pixels);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
