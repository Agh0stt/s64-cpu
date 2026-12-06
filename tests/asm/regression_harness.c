#include <stdio.h>
#include "../../include/s64.h"
#include "../../lib/memory.h"
#include "../../lib/mmio.h"

int main(void) {
    if (mem_init()) return 1;

    int ok = 1;

    /* mouse regs sit right after the widened VGA_CTRL window --
     * confirm nothing bled across the boundary */
    mmio_mouse_set(123, 456, MOUSE_BTN_LEFT | MOUSE_BTN_RIGHT);
    u32 x = mem_read32(MOUSE_X);
    u32 y = mem_read32(MOUSE_Y);
    u8  b = mem_read8(MOUSE_BUTTONS);
    u8  st = mem_read8(MOUSE_STATUS); /* clears on read */
    u8  st2 = mem_read8(MOUSE_STATUS); /* should be 0 now */

    printf("[mouse] x=%u y=%u buttons=0x%02x status=%u status2=%u\n", x, y, b, st, st2);
    if (x != 123) { printf("FAIL: mouse x\n"); ok = 0; }
    if (y != 456) { printf("FAIL: mouse y\n"); ok = 0; }
    if (b != (MOUSE_BTN_LEFT | MOUSE_BTN_RIGHT)) { printf("FAIL: mouse buttons\n"); ok = 0; }
    if (st != 1) { printf("FAIL: mouse status should be 1 on first read\n"); ok = 0; }
    if (st2 != 0) { printf("FAIL: mouse status should clear after read\n"); ok = 0; }

    /* also re-check the VGA_CTRL registers directly adjacent to the
     * new VGA_CTRL_OVERLAY register, to make sure widening the window
     * didn't disturb WIDTH/HEIGHT/BPP */
    u32 w = mem_read32(VGA_CTRL_WIDTH);
    u32 h = mem_read32(VGA_CTRL_HEIGHT);
    u32 bpp = mem_read32(VGA_CTRL_BPP);
    u32 ov = mem_read32(VGA_CTRL_OVERLAY);
    printf("[vga_ctrl] width=%u height=%u bpp=%u overlay=%u\n", w, h, bpp, ov);
    if (w != VGA_FB_DEFAULT_W) { printf("FAIL: width\n"); ok = 0; }
    if (h != VGA_FB_DEFAULT_H) { printf("FAIL: height\n"); ok = 0; }
    if (bpp != 32) { printf("FAIL: bpp\n"); ok = 0; }
    if (ov != 1) { printf("FAIL: overlay default\n"); ok = 0; }

    printf(ok ? "\n=== ALL CHECKS PASSED ===\n" : "\n=== FAILED ===\n");
    return ok ? 0 : 1;
}
