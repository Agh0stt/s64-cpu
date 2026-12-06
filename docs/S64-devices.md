# S64 Devices — MMIO VGA, Keyboard, Mouse

Extends the memory map in `S64-overview.md` / `s64.h`. Every device here is
plain memory-mapped I/O: `LD`/`ST` to a fixed address talks to hardware
instead of RAM. No new opcodes, no hidden state — this stays SISC-legal
(Rule 1: one instruction, one effect; Rule 2: no implicit operands. A `ST8`
to a device register has exactly the same architectural shape as a `ST8` to
RAM — the *address* decides what happens, nothing about the instruction
itself is special-cased).

---

## 1. MMIO window

```
MEM_MMIO_BASE   0x0000000020000000     (512MB mark — clear of RAM growth)
```

All device addresses below are offsets **from** `MEM_MMIO_BASE`.

| Offset       | Device            | Size      |
|--------------|-------------------|-----------|
| `0x000000`   | VGA text buffer   | 4000 B    |
| `0x002000`   | VGA control regs  | 32 B      |
| `0x100000`   | VGA framebuffer   | up to 3MB |
| `0x600000`   | Keyboard          | 16 B      |
| `0x601000`   | Mouse             | 32 B      |
| `0x602000`   | IRQ cause         | 8 B       |

---

## 2. VGA — text mode

Identical cell layout to Eclipse32's own VGA text buffer, on purpose — code
ports over directly: `[char][attr]`, 80×25 cells, 2 bytes each = 4000 bytes.

```
VGA_TEXT_BASE = MMIO_BASE + 0x000000
cell(row,col)  = VGA_TEXT_BASE + (row*80 + col)*2
  byte 0: ASCII character
  byte 1: attribute (low nibble = fg, high nibble = bg — same as classic
          VGA text attributes)
```

Writing a cell is one `ST8` for the char, one `ST8` for the attribute —
two effects, two instructions, per Rule 1.

## 3. VGA — control registers

```
VGA_CTRL_BASE = MMIO_BASE + 0x002000
+0x00  u32  VGA_MODE     0 = text, 1 = framebuffer
+0x08  u32  VGA_WIDTH    framebuffer width in pixels  (read-only, informational)
+0x10  u32  VGA_HEIGHT   framebuffer height in pixels (read-only)
+0x18  u32  VGA_BPP      always 32 (ARGB8888)
+0x20  u32  VGA_OVERLAY  0 = off, 1 = on. Defaults to 1 at reset.
```

`VGA_MODE` and `VGA_OVERLAY` are the only writable registers here. Setting
`VGA_MODE` to 1 switches the display from rendering the text buffer to
rendering the framebuffer; the inactive buffer keeps its contents
(switching back doesn't lose anything).

`VGA_OVERLAY` controls whether the text buffer is drawn on top of the
framebuffer while `VGA_MODE = 1` (it has no visible effect in text mode,
since the text buffer is already the only thing shown). This is real
device state a guest program can read and write directly — not just a
debugging convenience bolted onto a display frontend — so an OS can turn
its own status text / debug HUD on or off over its GUI without ever
touching `VGA_MODE` or copying anything between the two buffers. Defaults
**on** at reset, matching the principle that the text buffer should be
visible unless something explicitly hides it.

## 4. VGA — linear framebuffer

```
VGA_FB_BASE = MMIO_BASE + 0x100000
pixel(x,y)   = VGA_FB_BASE + (y*width + x)*4     (ARGB8888, little-endian)
```

Default `width x height` is 800x600 (fits the 3MB reserved window with
headroom: 800*600*4 = 1,920,000 bytes). One `ST32` per pixel.

## 5. Keyboard

```
KBD_BASE = MMIO_BASE + 0x600000
+0x00  u8  KBD_STATUS   bit0 = 1 if a scancode is waiting
+0x08  u8  KBD_DATA     reading pops the FIFO and clears STATUS bit0
                         if the FIFO is now empty
```

16-entry FIFO, oldest key first. Scancodes are raw PS/2 set-1, same as
Eclipse32's existing keyboard driver already expects — no translation layer
needed to reuse that driver's scancode table.

Two ways to use it, both valid:
- **Poll**: loop reading `KBD_STATUS` until bit0 is set, then read `KBD_DATA`.
- **IRQ**: install a handler at `MEM_IRQ_VECTOR`; a keypress raises
  `IRQ_CAUSE = 1` (see §7) and the handler reads `KBD_DATA` itself.

## 6. Mouse

```
MOUSE_BASE = MMIO_BASE + 0x601000
+0x00  u8   MOUSE_STATUS    bit0 = 1 if an unread event is pending
+0x08  u32  MOUSE_X         absolute X, clamped to [0, VGA_WIDTH-1]
+0x10  u32  MOUSE_Y         absolute Y, clamped to [0, VGA_HEIGHT-1]
+0x18  u8   MOUSE_BUTTONS   bit0=left, bit1=right, bit2=middle (live state,
                             not a FIFO — always reflects current buttons)
```

Reading `MOUSE_STATUS` clears bit0. `MOUSE_X`/`MOUSE_Y`/`MOUSE_BUTTONS` can
be read any time regardless of STATUS — they always hold the latest values;
STATUS just tells you whether anything changed since you last checked.

## 7. IRQ cause

```
IRQ_CAUSE_BASE = MMIO_BASE + 0x602000
+0x00  u8  IRQ_CAUSE   1 = keyboard, 2 = mouse. Read-only; cleared to 0
                        the instant it's read.
```

Interrupt entry reuses the existing trap mechanism (`cpu_trap_enter`),
jumping through `MEM_IRQ_VECTOR` (`0x18`) instead of `MEM_FAULT_VECTOR`
(`0x10`) — separate vector, same save/restore shape as a fault or `TRAP`.
`trap_cause` on entry is `0x10 | IRQ_CAUSE` (keyboard = `0x11`, mouse =
`0x12`) so a handler can tell "this is a device IRQ, not a fault" without
also reading the IRQ_CAUSE register — though it still should, to clear
the flag and get a second reason code for multi-device dispatch consistency.

Interrupts are only ever checked **between** instructions (never mid-decode
mid-instruction) — this keeps every instruction's effect atomic, which is
what Rule 0 (hand-traceable) needs: a human tracing the program on paper
never has to worry about a keystroke landing *inside* an ADD.

If no handler is installed (`MEM_IRQ_VECTOR == 0`), a pending device IRQ is
simply left pending and re-checked next instruction — unlike a fault, it
does **not** halt the CPU, since "no keyboard driver yet" shouldn't crash a
program that never asked for one.

---

## 8. Design notes

- No auto-clear-on-write, no read-modify-write hidden behavior anywhere —
  every register does exactly what its one line above says, always
  (Rule 5: effect-determinism).
- The keyboard/mouse FIFO and event-pending bits are the *only* stateful
  device behavior, and it's visible state (you can read STATUS to inspect
  it) — nothing is buffered where software can't see it.
- Framebuffer and text mode are both always physically present in memory;
  `VGA_MODE` only picks which one the *display* renders, so an app can
  prep a framebuffer frame while the visible screen still shows the text
  console, then flip.
