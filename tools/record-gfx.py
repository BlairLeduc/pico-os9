#!/usr/bin/env python3
"""record-gfx.py — record what real NitrOS-9 draws, for test_gfx_oracle.

  tools/record-gfx.py            # record every case into test/host/gfx/
  tools/record-gfx.py arcs tins  # only these
  tools/record-gfx.py --cpu 6809 # from the 6809 disk, into out/gfx-6809/

Each case below is a list of writes to a window. They are replayed on
NitrOS-9 3.3.0 in XRoar by tools/gfx_replay.asm, which logs the error each
write returned and the bytes of screen memory. A recording is committed, so
the test itself needs no XRoar; only a new or changed case does. A new case
also goes in test/host/test_gfx_oracle.c's table.

The 6309 disk is the reference: 3.3.0's 6809 GrfDrv rejects arcs with
negative coordinates. GrfDrv has four more faults that pico-os9 does not copy,
so cases keep clear of them, and of a negative radius, which it draws as noise:
  - the arc's clip test (L1ADF) compares the low 16 bits of its products as
    signed, so an arc whose products pass 32,767 comes out in pieces;
  - a pattern runs upside down along a sloping line (L1760: `addr d,x` sets the
    sign that is meant to be the line's direction; the 6809 has it right);
  - PutBlk under AND, OR or XOR, at the pixel-in-byte the block was got from
    (L0DD5), does not mask its first byte, and so draws left of the block;
  - DWSet on the screen displayed, while its pointer is shown, leaves the picture
    behind (L15FE takes the type asked for, $FF, to be a text screen's).

Needs xroar and lwasm on PATH, the disks (tools/setup.sh), and the CoCo 3 and
disk ROMs, which are not this project's to distribute, in $XROAR_ROMS or
~/.xroar/roms. Boots copies of the disks, in out/gfx/, with CoWin in place of
the CoGrf that the released one boots, which does not follow the mouse.
"""
import os
import shutil
import struct
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, 'out', 'gfx')

# ---- The cases -------------------------------------------------------------


def w16(*v):
    return b''.join(struct.pack('>H', x & 0xFFFF) for x in v)


def esc(code, *a):
    return bytes([0x1B, code]) + b''.join(x if isinstance(x, bytes) else bytes([x]) for x in a)


def at(x, y): return esc(0x40, w16(x, y))          # SetDPtr
def line(x, y): return esc(0x44, w16(x, y))
def box(x, y): return esc(0x48, w16(x, y))
def bar(x, y): return esc(0x4A, w16(x, y))
def circle(r): return esc(0x50, w16(r))
def ellipse(x, y): return esc(0x51, w16(x, y))
def arc(*v): return esc(0x52, w16(*v))
def fcircle(r): return esc(0x53, w16(r))
def fellipse(x, y): return esc(0x54, w16(x, y))
def fg(c): return esc(0x32, c)
def bg(c): return esc(0x33, c)
def cwarea(x, y, w, h): return esc(0x25, x, y, w, h)
def dwset(*v): return esc(0x20, *v)
def xy(x, y): return bytes([2, 0x20 + x, 0x20 + y])
def gcset(g, b): return esc(0x39, g, b)            # the graphics pointer's picture
def putgc(x, y): return esc(0x4E, w16(x, y))


FFILL = b'\x1b\x4f'
CLS = b'\x0c'
CURSON, CURSOFF = b'\x05\x21', b'\x05\x20'
NOSCALE = b'\x1b\x35\x00'
INS, DEL = b'\x1f\x30', b'\x1f\x31'
FBRGS = 0x96                                      # SS.FBRgs: the window's and border's colours
JOY = 0x13                                        # SS.Joy: a joystick's buttons and position
STRIDE = {1: 80, 2: 160, 5: 80, 6: 80, 7: 160, 8: 160}
COLS = {1: 40, 2: 80, 5: 80, 6: 40, 7: 80, 8: 40}


class Case:
    """One case: op records, starting with a window of type `sty`."""

    def __init__(self, name, sty, fore=0, back=1, border=1, rows=24):
        self.name, self.sty, self.ops = name, sty, []
        self.at = None
        self.alone = False                      # in a boot of its own
        self.w(esc(0x20, sty, 0, 0, COLS[sty], rows, fore, back, border))
        self.w(b'\x1b\x21')                     # Select
        self.w(b'\x05\x20')                     # cursor off
        self.ops.append((8, b''))

    def w(self, *b):
        self.ops.append((1, b''.join(b)))

    def getstat(self, code, x=0):
        self.ops.append((2, bytes([code]) + w16(x, 0)))

    def fill(self, group, buf, data):
        """Write bytes into a buffer, through SS.MpGPB."""
        self.ops.append((10, bytes([group, buf]) + data))

    def info(self):
        """SS.ScInf: the screen's blocks, and where the working area is."""
        self.ops.append((11, b''))

    def poke(self, offset, data):
        """Write to the screen's memory, through SS.ScInf and F$MapBlk."""
        self.ops.append((12, w16(offset) + data))

    def follow(self, on):
        """SS.Mouse: no reads of the joystick, no button timeout, and auto-follow."""
        self.ops.append((9, struct.pack('>BHH', 0x89, 0, on)))

    def mouse(self, x, y, a=0, b=0):
        self.ops.append((3, struct.pack('>HHBBB', x, y, a, b, (x, y) != self.at)))
        self.at = (x, y)

    def open(self, slot, path=b'/w'):
        self.ops.append((5, bytes([slot]) + path + b'\r'))
        self.use(slot)

    def use(self, slot):
        self.ops.append((7, bytes([slot])))

    def close(self, slot):
        """Close this, and leave its window as it is."""
        self.ops.append((6, bytes([slot])))

    def setstat(self, code, x=0, y=0):
        self.ops.append((9, bytes([code]) + w16(x, y)))

    def vdg(self):
        """A VDG screen's characters and cursor, by SS.AlfaS."""
        self.ops.append((13, b''))

    def vgfx(self):
        """A VDG device's graphics screen, by SS.DStat: what is on it, its colour and mode,
        and where its cursor is."""
        self.ops.append((14, b''))

    def add_buffer(self):
        """SS.AAGBf: another graphics screen."""
        self.ops.append((15, b''))

    def shut(self, *slots):
        """End and close these, and go back to the first window."""
        for slot in slots:
            self.use(slot)
            self.w(esc(0x24))
            self.close(slot)
        self.use(0)

    def dump(self, slot=None):
        if slot is not None:
            self.use(slot)
        size = STRIDE[self.sty] * (24 if self.sty < 5 else 192)
        self.ops.append((4, struct.pack('>H', size)))


def lines(n, width=12):
    return b''.join(b'%02d %s\r\n' % (i, b'abcdefghijklmnopqrstuvwxyz'[:width]) for i in range(n))


def cases():
    out = []

    def new(*a, **k):
        out.append(Case(*a, **k))
        return out[-1]

    # Text in graphics windows.
    c = new('gtext', 6)
    c.w(esc(0x3A, 0xC8, 2), bytes(range(0x20, 0x7F)), b'\r\nWrap ' * 12)
    c.w(b'\r\n\x1f\x20Inv\x1f\x21 \x1f\x22Under\x1f\x23 ', esc(0x3D, 1), b'Bold', esc(0x3D, 0))
    c.w(b' ', esc(0x3F, 1), b'Proportional will it', esc(0x3F, 0))
    c.dump()
    c = new('gtchar', 6)
    c.w(at(0, 0), bar(639, 50), fg(3), b'default ')
    c.w(esc(0x3C, 1), b'clear \x1f\x20inverse\x1f\x21\r\n', esc(0x3C, 0), b'solid')
    c.dump()
    for name, sty in (('ginsdel', 6), ('ginsdel8', 8)):
        c = new(name, sty)
        c.w(lines(23), xy(4, 3), INS, b'INS', xy(4, 7), DEL, b'DEL')
        c.dump()
        c.w(xy(9, 23), INS, b'last', xy(2, 23), DEL, b'LAST', xy(1, 0), DEL, b'FIRST')
        c.dump()
        c.w(cwarea(5, 5, 20, 10), bg(2), xy(3, 2), INS, b'ins', xy(3, 5), DEL, b'del', xy(0, 9), INS)
        c.dump()
    c = new('gctrl', 6)
    c.w(lines(26), xy(4, 3), b'\x03X', xy(4, 5), b'\x04', xy(4, 16), b'\x0b')
    c.w(b'\x01Home\x06\x06R\x08\x08L\x0aD\x09U')
    c.dump()
    c = new('gcurxy', 6)
    c.w(lines(5), xy(3, 3), bytes([2, 0x60, 0x23]), b'offx', bytes([2, 0x22, 0x60]), b'offy')
    c.w(bytes([2, 0x10, 0x22]), b'lowx', bytes([2, 0x22, 0x10]), b'lowy', xy(39, 23), b'Zq')
    c.dump()
    c = new('gcwarea', 6)
    c.w(cwarea(5, 5, 20, 10), bg(2), CLS, b'Text in a working area that wraps ' * 7)
    c.getstat(0x26)
    c.dump()

    # Shapes, on each screen type with the default scaling.
    for sty in (5, 6, 7, 8):
        c = new('shapes%d' % sty, sty, fore=1 if sty == 5 else 0, back=0 if sty == 5 else 1)
        c.w(at(20, 10), box(200, 60), at(30, 15), bar(101, 50), at(110, 20), esc(0x49, w16(70, 20)))
        c.w(at(320, 96), circle(100), circle(33), ellipse(200, 60), ellipse(15, 90), at(110, 140))
        c.w(fcircle(71), at(540, 140), fellipse(60, 40), at(5, 100), esc(0x46, w16(90, 100)))
        c.w(esc(0x47, w16(0, 30)), esc(0x42, w16(630, 5)), at(540, 30), circle(2), circle(1), circle(0))
        c.dump()
    c = new('circles', 6)
    c.w(NOSCALE, at(160, 96), circle(90), circle(31), fcircle(20), ellipse(150, 90), ellipse(5, 80))
    c.w(at(20, 20), circle(60), fg(3), at(300, 180), fcircle(50), at(60, 150), fellipse(50, 21))
    c.dump()
    c = new('circles-cw', 6)
    c.w(cwarea(10, 5, 20, 10), bg(2), CLS, at(320, 96), circle(200), fg(3), fcircle(100))
    c.w(ellipse(300, 90), NOSCALE, at(80, 40), circle(60), fg(0), fcircle(13))
    c.dump()

    # Arcs: the clip line each way along both axes and both diagonals.
    c = new('arcs', 6)
    for i, v in enumerate([(-80, 0, 80, 0), (80, 0, -80, 0), (0, -30, 0, 30), (0, 30, 0, -30),
                           (70, 25, -70, -25), (-70, -25, 70, 25), (70, -25, -70, 25),
                           (-70, -20, 70, -20), (40, -30, 40, 30), (60, 10, 60, 10)]):
        c.w(at(90 + 150 * (i % 4), 35 + 60 * (i // 4)), arc(70, 25, *v))
    c.dump()
    c = new('arcs-raw', 7)
    c.w(NOSCALE, at(320, 96), arc(200, 90, 10, 0, 100, 50), arc(180, 80, 100, 50, 10, 0))
    c.w(fg(3), arc(160, 70, 0, 0, -1, 1), at(10, 10), arc(60, 60, -60, 0, 60, 0), arc(80, 80, 60, 0, -60, 0))
    c.dump()

    # A shape drawn over itself: GrfDrv goes over some points twice, seen under XOR.
    c = new('logic', 6)
    c.w(NOSCALE, at(0, 40), bar(319, 80), fg(3), at(0, 120), bar(319, 160))
    for i in range(4):
        c.w(esc(0x2F, i), fg(2), at(40 + 80 * i, 45), fcircle(35), circle(39), at(40 + 80 * i, 120))
        c.w(fellipse(25, 45), fg(0), arc(38, 50, -38, 0, 38, 0), at(15 + 80 * i, 30), bar(30 + 80 * i, 170))
    c.dump()

    c = new('ffill', 6)
    c.w(NOSCALE, at(20, 20), box(120, 120), at(70, 70), circle(30), fg(3), at(25, 25), FFILL)
    c.w(fg(2), at(70, 70), FFILL, fg(0))
    for i in range(20):
        c.w(at(160 + i * 7, 20), line(160 + i * 7, 100 if i % 2 else 110))
    c.w(at(150, 15), box(305, 115), fg(3), at(155, 18), FFILL)
    c.dump()
    c = new('getput', 6)
    c.w(NOSCALE, at(5, 5), box(40, 30), at(10, 10), bar(20, 20), fg(3), at(22, 8), bar(38, 12))
    c.w(esc(0x2C, 7, 1, w16(5, 5, 36, 26)), esc(0x2C, 7, 2, w16(7, 6, 13, 17)))
    for i in range(6):
        c.w(esc(0x2D, 7, 1, w16(50 + 41 * i, 40 + 11 * i)), esc(0x2D, 7, 2, w16(3 + 19 * i, 60)))
    for i in range(4):
        c.w(esc(0x2F, i), esc(0x2D, 7, 1, w16(10 + 44 * i, 110)), esc(0x2D, 7, 1, w16(19 + 44 * i, 117)))
    c.w(esc(0x2F, 0), esc(0x2D, 7, 1, w16(300, 100)), esc(0x2D, 7, 1, w16(200, 180)), esc(0x2A, 7, 0))
    c.dump()

    # Overlays: saved and not, nested, on graphics and text screens.
    for name, sty in (('goverlay', 6), ('toverlay40', 1), ('toverlay80', 2)):
        c = new(name, sty, fore=2, back=0)
        c.w(b'the quick brown fox ' * 25, b'\x1f\x22under\x1f\x23', esc(0x22, 1, 5, 5, 20, 10, 1, 3))
        c.w(b'overlay text wraps in the box ' * 8)
        c.dump()
        c.w(esc(0x22, 1, 12, 8, 25, 12, 3, 1), b'the second one', esc(0x22, 0, 0, 0, 9, 3, 0, 2), b'no save')
        c.dump()
        c.w(b'\x1b\x23back in two\x1b\x23back in one')
        c.dump()
        c.w(b'\x1b\x23back')
        c.getstat(0x26)
        c.dump()

    # Overlays nested as deep as they go: each one a window table of CoWin's 32.
    for name, sty in (('ovnest', 2), ('govnest', 6)):
        c = new(name, sty, fore=2, back=0)
        c.w(b'under them all ' * 40)
        for i in range(12):
            c.w(esc(0x22, 1, 1, 1, 36 - 2 * i, 20 - i, i % 4, 3 - i % 4))
            c.w(b'overlay %d' % (i + 1))
        c.dump()
        for i in range(12):
            c.w(b'\x1b\x23')
            c.w(b'back %d' % (11 - i))
        c.dump()
    # /term and this window have two tables, the overlays the other 30. One more is
    # error 193, and an OWEnd with none left 195. Another window's overlays count too,
    # and a window opened and not yet used.
    c = new('ovfull', 2, fore=2, back=0)
    for i in range(31):
        c.w(esc(0x22, 1, 2 * i, i % 3, 2, 1, i % 4, 3 - i % 4))
        c.w(bytes([0x41 + i]))
    c.w(esc(0x22, 1, 0, 0, 0, 0, 1, 2))           # the table is looked for first
    c.dump()
    for i in range(31):
        c.w(b'\x1b\x23')
    c.dump()
    c.open(1)
    c.w(dwset(2, 0, 0, 80, 24, 2, 0, 1))
    for i in range(10):
        c.w(esc(0x22, 1, i, i, 10, 5, 1, 2), b'w%d' % i)
    c.open(2)                                      # opened, and no more: a table too
    c.use(0)
    for i in range(20):
        c.w(esc(0x22, 0, 3 * i, 4, 3, 2, 3, 1), b'%02d' % i)
    c.dump()
    for i in range(20):
        c.w(b'\x1b\x23')
    c.use(1)
    for i in range(10):
        c.w(b'\x1b\x23')
    c.close(2)
    c.shut(1)
    c.dump()

    # VDG screens, from CoVDG: /w6 and /w5, which the startup makes so with xmode.
    def vdg(name, path=b'/w6'):
        c = new(name, 2, fore=2, back=0)
        c.open(1, path)
        c.vdg()
        return c

    c = vdg('vtext')
    c.w(bytes(range(0x20, 0x80)))
    c.vdg()
    c.w(b'\r\nBlocks ', bytes(range(0x80, 0x100)))
    c.vdg()
    c.w(b'\r\nand a line that is longer than the thirty two there are, so it wraps')
    c.vdg()
    c.w(CLS, lines(18, 20))                       # and scrolls
    c.vdg()
    c.w(xy(31, 15), b'X')                         # the last place scrolls too
    c.vdg()
    c.shut(1)

    c = vdg('vctrl')
    fill = b''.join(b'%02d the quick brown fox jumps over' % i for i in range(16))[:32 * 15 + 20]
    for code in (0x01, 0x03, 0x04, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x00):
        c.w(CLS, fill, xy(7, 5), bytes([code]))
        c.vdg()
        c.w(b'*')
        c.vdg()
    # At the edges: up and left from home, right and down from the end.
    c.w(CLS, fill, b'\x01\x08\x09a', xy(31, 15), b'\x06')
    c.vdg()
    c.w(b'\x0a')
    c.vdg()
    c.w(b'\x01\x0ab\x06\x06c\x08\x08d')
    c.vdg()
    for x, y in ((0, 0), (31, 15), (32, 3), (90, 2), (0, 16), (40, 15), (60, 14)):
        c.w(b'\x01', xy(x, y))
        c.vdg()                                   # off the screen, there is no cursor
        c.w(b'@')
        c.vdg()
    c.w(b'\x01', bytes([2, 0x10, 0x22]), b'<', b'\x01', bytes([2, 0x22, 0x10]), b'>')
    c.vdg()
    c.shut(1)

    c = vdg('vcursor')
    c.w(b'cursors')
    for n in range(0x1E, 0x30):
        c.w(bytes([5, n]))
        c.vdg()
        c.w(b'x')
        c.vdg()
    c.w(b'\x05')                                  # its argument in another write
    c.w(b' ')
    c.w(b'off\x02', b'$', b'$', b'on\x05!')
    c.vdg()
    c.shut(1)

    # Escape codes: the palette's two, and what a window's are taken for.
    c = vdg('vescape')
    for a in ((0x31, 3, 63), (0x31, 15, 64), (0x31, 16, 5), (0x31, 17, 5), (0x31, 200, 200), (0x30,),
              (0x20, 2, 0, 0, 80, 24, 2, 0, 1), (0x24,), (0x32, 1), (0x40, 0x41, 0x42, 0x43, 0x44)):
        c.w(CLS, b'before', b'\x1b', bytes(a), b'after')
        c.vdg()
    for n in range(0x10, 0x20):
        if n not in (0x1B, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1C):
            c.w(CLS, b'no graphics', bytes([n]), b'yet')
            c.vdg()
    c.w(b'\x1f\x20inverse?\x1f\x21')
    c.vdg()
    c.shut(1)

    # Lower case, and what SS.Cursr reads back: on /w6, and on /w5, whose descriptor
    # says lower case is inverse capitals (PD.PAR bit 0 clear).
    for name, path in (('vcase', b'/w6'), ('vcase-caps', b'/w5')):
        c = vdg(name, path)
        chars = bytes(range(0x20, 0x90))
        c.w(CLS, chars)
        c.vdg()
        for i in range(len(chars)):
            c.w(xy(i % 32, i // 32))
            c.getstat(0x25)
        c.shut(1)

    # What it answers, and what is a window's only.
    c = vdg('vstat')
    c.w(xy(5, 3), b'here')
    for code in (0x12, 0x25, 0x26, 0x93, 0x96, 0x8B, 0x8F, 0x92, 0x9A):
        c.getstat(code)
    for code in (0x80, 0x81, 0x84, 0x8C, 0x8D, 0x8E, 0x8F, 0x97):
        c.setstat(code)
    c.w(b'!')
    c.vdg()
    c.shut(1)

    # The CoCo 2's graphics screens, on the same devices. CoVDG maps each into the system
    # and never lets go, and the system has few places for them: one of these to a boot.
    def vgfx(name, mode, colour):
        c = new(name, 2, fore=2, back=0)
        c.alone = True
        c.open(1, b'/w6')
        c.w(bytes([0x0F, mode, colour]))
        c.vgfx()
        return c

    def end(c):
        c.w(b'\x12')
        c.vgfx()                                  # not there any more
        c.vdg()
        c.shut(1)

    def g(code, *a): return bytes([code, *a])

    for name, mode in (('vg256', 0), ('vg128', 1)):
        c = vgfx(name, mode, 1)
        c.w(b'text goes on the other screen')
        c.vdg()
        c.w(g(0x18, 3, 5), g(0x18, 0, 0), g(0x18, 255, 191), g(0x18, 254, 250), g(0x18, 9, 5))
        c.vgfx()
        # Lines: every slope from the middle, to and from each end.
        for i in range(0, 256, 24):
            c.w(g(0x15, 128, 96), g(0x16, i, 0), g(0x15, 128, 96), g(0x16, 255 - i, 191))
        c.vgfx()
        for i in range(0, 192, 24):
            c.w(g(0x15, 0, i), g(0x16, 128, 96), g(0x15, 255, i), g(0x16, 128, 96))
        c.vgfx()
        for x, y in ((40, 7), (42, 9), (42, 15), (42, 14), (38, 13), (30, 12), (27, 12), (27, 12),
                     (28, 13), (31, 14), (10, 14), (3, 220)):
            c.w(g(0x16, x, y))
            c.vgfx()
        # In each colour, and taken off again: the erasing codes are for one shape.
        for n in range(4):
            c.w(g(0x11, n), g(0x15, 60 + 40 * n, 60), g(0x1A, 30), g(0x16, 20, 180))
            c.vgfx()
        c.w(g(0x15, 100, 60), g(0x1C, 30), g(0x1A, 20), g(0x17, 20, 180), g(0x16, 40, 180),
            g(0x19, 40, 180), g(0x18, 60, 180))
        c.vgfx()
        end(c)

        c = vgfx(name + '-circles', mode, 3)
        for r in (0, 1, 2, 3, 4, 5, 7, 10, 20, 50, 90, 95, 96, 127, 128, 200, 255):
            c.w(g(0x13), g(0x15, 128, 96), g(0x1A, r))
            c.vgfx()
        c.w(g(0x13))
        for x, y in ((0, 0), (255, 191), (255, 0), (3, 180), (1, 96)):
            c.w(g(0x15, x, y), g(0x1A, 40), g(0x1A, 7))
        c.vgfx()
        end(c)

        # Fills: round a circle and in it, the corners, a comb, a spiral, and one with more
        # to come back to than the stack has room for.
        c = vgfx(name + '-fill', mode, 1)
        c.w(g(0x15, 128, 96), g(0x1A, 60), g(0x1D))
        c.vgfx()
        c.w(g(0x1D))                              # what is that colour already
        c.vgfx()
        c.w(g(0x11, 2), g(0x15, 0, 0), g(0x1D))
        c.vgfx()
        c.w(g(0x11, 0), g(0x15, 128, 96), g(0x1D), g(0x11, 3), g(0x15, 255, 191), g(0x1D))
        c.vgfx()
        c.w(g(0x13), g(0x11, 1))
        for x in range(10, 240, 8):
            c.w(g(0x15, x, 20 + x % 24), g(0x16, x, 150 - x % 40))
        c.w(g(0x15, 0, 10), g(0x1D))
        c.vgfx()
        c.w(g(0x13), g(0x15, 20, 20))
        for i in range(0, 80, 10):
            c.w(g(0x16, 235 - i, 20 + i), g(0x16, 235 - i, 180 - i), g(0x16, 20 + i, 180 - i),
                g(0x16, 20 + i, 30 + i))
        c.w(g(0x11, 3), g(0x15, 128, 100), g(0x1D))
        c.vgfx()
        c.w(g(0x13), g(0x11, 1))
        for y in range(4, 188, 4):
            for x in range(4, 250, 8):
                c.w(g(0x18, x + y % 8, y), g(0x18, x + 2 + y % 8, y))
        c.vgfx()
        c.w(g(0x15, 0, 0), g(0x1D), b'not in this write')
        c.vgfx()
        end(c)

    # Which mode and colour, with a screen there already; and what clears it.
    c = vgfx('vgmode', 0, 0)
    c.w(g(0x18, 200, 100))
    c.vgfx()
    for mode, colour in ((0, 1), (0, 6), (1, 2), (1, 5), (1, 0x0B), (1, 0xFF), (2, 1), (0, 0), (0xFF, 3)):
        c.w(g(0x0F, mode, colour), b'text')
        c.vgfx()
        c.w(g(0x18, 10 * colour & 0xFF, 50), g(0x16, 200, 20 + 5 * colour & 0x7F))
        c.vgfx()
    for mode in (0, 1):
        c.w(g(0x0F, mode, 1))
        for n in (0, 1, 2, 3, 6, 0xFF):
            c.w(g(0x18, 77, 88), g(0x10, n))
            c.vgfx()
        c.w(g(0x18, 77, 88), g(0x14))
        c.vgfx()
        c.w(g(0x18, 77, 88), g(0x13))
        c.vgfx()
    c.w(g(0x0E), b'\x1e\x1f1more text')          # the text screen is as it was
    c.vdg()
    c.w(g(0x18, 5, 5))                            # and the other is still drawn on
    c.vgfx()
    for code in (0x25, 0x26):
        c.getstat(code)
    c.w(g(0x0F, 0, 2), g(0x15, 200, 100), g(0x0F, 1, 2))  # a cursor off this mode's edge
    c.vgfx()
    c.w(g(0x16, 20, 90))
    c.vgfx()
    end(c)

    # Up to two more of them, and which is drawn on.
    c = vgfx('vgbuf', 1, 1)
    c.setstat(0x81, 0, 1)                         # not there yet
    c.setstat(0x81, 0, 3)
    c.setstat(0x81, 0, 0x100)
    for i in range(3):
        c.add_buffer()                            # the third is one too many
    for x, n in ((1, 1), (0, 2), (1, 0), (0, 1), (1, 2), (0, 0)):
        c.setstat(0x81, x, n)
        c.w(g(0x13), g(0x18, 50 + 10 * n, 60))
        c.vgfx()
    for n in (2, 1, 0):
        c.setstat(0x81, 0, n)
        c.vgfx()
    c.setstat(0x81, 0, 1)
    end(c)

    # Text windows.
    for n, sty in (('40', 1), ('80', 2)):
        c = new('ttext' + n, sty, fore=2, back=0)
        c.w(b'A\x1f\x20Inv\x1f\x21 \x1f\x22Under\x1f\x23 ', esc(0x3D, 1), b'Bold', esc(0x3D, 0))
        c.w(fg(4), bg(1), b'col\r\n', b'wrap at the edge ' * 8)
        c.w(cwarea(3, 12, 10, 5), b'\x0cIn the area wraps and scrolls here we go again and again')
        c.dump()
        c = new('tinsdel' + n, sty, fore=2, back=0)
        c.w(lines(23), xy(4, 3), INS, b'INS', xy(4, 7), DEL, b'DEL', xy(9, 23), INS, b'last')
        c.w(xy(2, 23), DEL, b'LAST', cwarea(5, 5, 20, 10), bg(1), xy(3, 2), INS, b'ins', xy(3, 5), DEL, b'del')
        c.dump()
        c = new('tctrl' + n, sty, fore=2, back=0)
        c.w(lines(26), xy(4, 3), b'\x03X', xy(4, 5), b'\x04', xy(4, 16), b'\x0b')
        c.w(b'\x01Home\x06\x06R\x08\x08L\x0aD\x09U\x09|\x0d>')
        c.w(xy(6, 10), bytes([2, 0x20 + COLS[sty], 0x23]), b'offx', bytes([2, 0x22, 0x60]), b'offy')
        c.w(bytes([2, 0x10, 0x22]), b'lowx', bytes([2, 0x22, 0x10]), b'lowy', xy(COLS[sty] - 1, 11), b'Z')
        c.dump()

    # Lines: every slope, both ways, scaled, in a working area and over themselves.
    c = new('lines', 6)
    c.w(NOSCALE)
    for x in range(0, 320, 40):
        c.w(at(160, 96), line(x, 0), at(160, 96), line(x, 191))
    for y in range(0, 192, 32):
        c.w(at(160, 96), line(0, y), at(160, 96), line(319, y))
    c.dump()
    for name, sty in (('lines5', 5), ('lines8', 8)):
        c = new(name, sty, fore=1, back=0)
        for i in range(12):
            c.w(at(50 * i, 0), line(639 - 50 * i, 191), at(639, 16 * i), line(0, 191 - 15 * i))
        c.dump()
        c.w(cwarea(10, 5, 20, 10), bg(2), CLS, fg(3), esc(0x2F, 3), at(320, 96))
        for x, y in ((639, 191), (0, 191), (0, 0), (639, 0), (320, 0), (639, 96), (321, 191), (0, 97)):
            c.w(line(x, y))
        c.w(at(40, 20), box(600, 170), box(40, 60), esc(0x46, w16(100, 90)), esc(0x47, w16(-30, 20)))
        c.w(esc(0x45, w16(200, 7)), esc(0x47, w16(7, -70)), esc(0x41, w16(10, 5)), esc(0x49, w16(0, 0)))
        c.dump()

    # A pattern lies under everything drawn, at a fixed place in the window.
    for name, sty, grp in (('patterns', 6, 0xCC), ('patterns5', 5, 0xCB), ('patterns7', 7, 0xCC),
                           ('patterns8', 8, 0xCD), ('patterns-cw', 6, 0xCD)):
        c = new(name, sty, fore=1, back=0)
        c.w(cwarea(5, 3, 21, 17), bg(1), CLS, fg(2)) if name == 'patterns-cw' else None
        for i in range(8):
            c.w(esc(0x2E, grp, 1 + i % 7), fg(1 + i % 3))
            c.w(at(5 + 79 * i, 3), bar(77 + 79 * i, 40), at(7 + 79 * i, 45), box(71 + 79 * i, 60))
        c.w(fg(3), at(100, 100), fcircle(60), circle(90), at(250, 100), ellipse(60, 33))
        c.w(arc(75, 45, 0, -45, 0, 45), esc(0x42, w16(5, 180)), esc(0x42, w16(6, 180)), at(320, 63))
        # A slope, but not where GrfDrv's upside-down pattern would show.
        c.w(at(100, 100), line(301, 188), at(320, 63)) if name != 'patterns-cw' else None
        for i in range(4):
            c.w(esc(0x2F, i), bar(400 + 70 * i, 100), esc(0x41, w16(50, 11)))
        c.dump()
        # Put with a pattern takes one byte of it. The block starts and ends on bytes.
        c.w(esc(0x2F, 0), esc(0x2E, 0, 0), esc(0x2C, 7, 1, w16(0, 0, 32, 16)), esc(0x2E, grp, 2))
        for i in range(4):
            c.w(esc(0x2F, i), esc(0x2D, 7, 1, w16(320 + 64 * i, 130 + 9 * i)))
        c.w(esc(0x2F, 0), esc(0x2A, 7, 0))
        c.dump()
    # The disk's patterns repeat every 8 pixels. This one does not, in 32.
    for name, sty, bits in (('patterns-own5', 5, 1), ('patterns-own6', 6, 2), ('patterns-own8', 8, 4)):
        data = bytes((i * i * 37 + i * 91 + 5) >> 2 & 0xFF for i in range(32 * bits))
        c = new(name, sty, fore=1, back=0)
        c.w(esc(0x2B, 9, 1, sty, w16(32, 8, len(data))), data, NOSCALE)
        c.w(cwarea(5, 3, 30, 19), bg(2), CLS, fg(3), esc(0x2E, 9, 1), at(100, 70), FFILL, at(3, 3), bar(90, 41))
        c.w(at(95, 2), box(140, 50), at(150, 3), line(150, 60), at(155, 7), line(230, 7))
        c.w(at(60, 90), fcircle(50), circle(57), esc(0x2E, 0, 0))
        c.w(esc(0x2C, 7, 1, w16(8, 8, 24, 16)), esc(0x2E, 9, 1))
        for i in range(5):
            c.w(esc(0x2D, 7, 1, w16(112 + 8 * i, 60 + 18 * i)))
        for i in range(4):
            c.w(esc(0x2F, i), at(160 + 15 * i, 20), bar(172 + 15 * i, 130))
        c.w(esc(0x2F, 0), esc(0x2A, 7, 0), esc(0x2A, 9, 0))
        c.dump()
    # Not pattern 7, whose fill 3.3.0 never finishes.
    c = new('ffill-pat', 6, fore=3, back=0)
    c.w(NOSCALE)
    for i in range(8):
        x, y = 80 * (i % 4), 96 * (i // 4)
        c.w(esc(0x2E, 0, 0), fg(3), at(x + 2, y + 2), box(x + 76, y + 90), at(x + 37, y + 50), circle(22))
        c.w(at(x + 37, y + 5), line(x + 20 + i, y + 70), esc(0x2E, 0xCC, 1 + i % 6), fg(1 + i % 2))
        c.w(at(x + 35 + i, y + 52), FFILL, at(x + 4 + i, y + 4), FFILL)
    c.dump()
    c = new('ffill-logic', 6, fore=3, back=0)
    c.w(NOSCALE)
    for i in range(8):
        x, y = 80 * (i % 4), 96 * (i // 4)
        c.w(esc(0x2E, 0, 0), esc(0x2F, 0), fg(2), at(x + 2, y + 2), bar(x + 76, y + 90), fg(3))
        c.w(at(x + 37, y + 50), circle(22), at(x + 37, y + 5), line(x + 20 + i, y + 70))
        c.w(esc(0x2E, 0xCC, 3) if i > 3 else b'', esc(0x2F, i % 4), fg(1), at(x + 5, y + 4), FFILL)
    c.dump()

    # A comb owes a span for each gap between its teeth, then too many of them.
    c = new('ffill-comb', 5, fore=1, back=0)
    for n, y in ((130, 5), (150, 100)):
        c.w(NOSCALE, fg(1), at(5, y), box(630, y + 80), at(10, y + 20), line(10 + 4 * n, y + 20))
        for i in range(n):
            c.w(at(10 + 4 * i, y + 20), line(10 + 4 * i, y + 80))
        c.w(at(10 + 4 * n, y + 20), line(10 + 4 * n, y + 80))
        for i in range(n):
            c.w(fg(0), esc(0x42, w16(12 + 4 * i, y + 20)))
        c.w(fg(1), at(300, y + 5), FFILL)
    c.dump()

    # A coordinate off the window is an error, and nothing is drawn.
    off = (line(50, 250), box(700, 50), bar(700, 50), esc(0x42, w16(640, 10)), esc(0x42, w16(-1, 10)),
           esc(0x42, w16(639, 191)), esc(0x42, w16(639, 192)), esc(0x42, w16(639, 200)), line(-5, 5),
           esc(0x45, w16(-11, 0)), esc(0x45, w16(-10, -20)), esc(0x46, w16(12, 300)), line(30, 30),
           at(10, 20), esc(0x47, w16(700, 0)), line(60, 60), esc(0x47, w16(-700, 5)), line(60, 70),
           at(-1, 50), line(50, 60), circle(5), FFILL, arc(10, 10, 0, 0, 5, 5), bar(60, 80), at(300, 96),
           circle(639), circle(640), circle(-9), ellipse(700, 5), ellipse(5, 199), ellipse(5, 300),
           arc(40, 30, 0, 700, 0, 0), arc(40, 30, 0, 0, 640, 0),
           arc(40, 30, -300, 0, 300, 0), arc(40, 30, -640, 0, 300, 0), at(640, 0), circle(50), FFILL,
           esc(0x2C, 7, 1, w16(630, 5, 16, 8)), esc(0x2C, 7, 2, w16(640, 5, 16, 8)),
           esc(0x2C, 7, 3, w16(8, 8, 641, 8)), esc(0x2C, 7, 3, w16(8, 8, 0, 8)), esc(0x2C, 7, 3, w16(8, 8, 8, 0)),
           esc(0x2C, 7, 4, w16(8, 16, 33, 17)), esc(0x2D, 7, 4, w16(500, 100)),
           esc(0x2D, 7, 4, w16(640, 100)), esc(0x2D, 7, 4, w16(500, 192)), esc(0x2D, 7, 4, w16(-1, 5)),
           esc(0x2D, 7, 4, w16(600, 185)), esc(0x2D, 7, 9, w16(700, 5)))
    for name, sty in (('offscreen', 6), ('offscreen-raw', 7), ('offscreen-cw', 8)):
        c = new(name, sty, fore=1, back=0)
        c.w(NOSCALE) if name == 'offscreen-raw' else None
        c.w(cwarea(5, 3, 21, 17), bg(2), CLS) if name == 'offscreen-cw' else None
        c.w(at(10, 20))
        for b in off:
            c.w(b)
        c.w(esc(0x2A, 7, 0))
        c.dump()
    c = new('textdraw', 2, fore=2, back=0)
    c.w(b'a text window')
    for b in (at(10, 20), line(50, 60), box(60, 70), bar(60, 70), esc(0x42, w16(5, 5)), circle(5), FFILL,
              line(700, 20), bar(5, 300), esc(0x42, w16(700, 5)), at(700, 5), line(5, 5), ellipse(5, 5),
              arc(5, 5, 0, 0, 5, 5), esc(0x46, w16(5, 5)), esc(0x41, w16(5, 5))):
        c.w(b)
    c.dump()

    # Blocks got and put with scaling, when sizes scale too.
    for name, sty in (('gpscale', 6), ('gpscale-cw', 7)):
        c = new(name, sty, fore=1, back=0)
        c.w(cwarea(5, 3, 41, 17), bg(2), CLS) if name == 'gpscale-cw' else None
        c.w(b'some words to pick up ' * 12)
        for i in range(6):
            c.w(esc(0x2C, 7, 1 + i, w16(8 + 33 * i, 3 + 5 * i, 40 + 11 * i, 9 + 7 * i)))
        for i in range(6):
            c.w(esc(0x2D, 7, 1 + i, w16(10 + 101 * i, 90 + 3 * i)))
        c.w(esc(0x2A, 7, 0))
        c.dump()

    # Windows that share a screen: 0 is the process's, $FF the one displayed.
    c = new('shared', 6, rows=12)
    c.w(b'window A')
    c.open(1)
    c.w(dwset(0, 0, 12, 40, 12, 2, 0))
    c.w(b'\x05\x20window B')
    c.use(0)
    c.dump()
    c.shut(1)
    for name, sty in (('split6', 6), ('split7', 7), ('split8', 8), ('split40', 1), ('split80', 2)):
        cols = COLS[sty]
        half = cols // 2
        c = new(name, sty, fore=2, back=1, border=3, rows=10)
        c.w(b'top ' * cols)
        c.open(1)
        c.w(dwset(0xFF, 0, 10, half, 14, 3, 0), b'\x05\x20', lines(16, half - 2))
        c.getstat(FBRGS)
        c.open(2)
        # Off the screen, then over another window, then where there is room.
        c.w(dwset(0, half, 10, half + 1, 14, 0, 2))
        c.w(dwset(0, half, 12, half, 13, 0, 2))
        c.w(dwset(0, half - 1, 10, half, 14, 0, 2))
        c.w(dwset(0xFF, half, 9, half, 14, 0, 2))
        c.w(dwset(0, half, 10, half, 14, 0, 2), b'\x05\x20right', xy(2, 3), b'of it')
        c.w(cwarea(1, 2, half - 2, 9), CLS, lines(11, 8))
        c.dump()
        # A colour of the border is the screen's, and the rest is the window's.
        c.w(esc(0x34, 2))
        c.use(1)
        c.getstat(FBRGS)
        c.w(esc(0x22, 1, 2, 2, 9, 4, 0, 2), b'over')
        c.use(0)
        c.w(xy(0, 9), b'\r\n\n', fg(0), b'more')
        c.dump()
        c.use(2)
        c.w(esc(0x24))                          # DWEnd
        c.dump(0)
        c.use(1)
        c.w(esc(0x24))
        c.dump(0)
        # There is room again where it was, and over an unprotected window.
        c.use(1)
        c.w(dwset(0, 0, 10, cols, 14, 1, 2), b'\x05\x20again')
        c.w(esc(0x36, 0))
        c.use(2)
        c.w(dwset(0, 5, 8, 9, 5, 1, 3))
        c.w(dwset(0xFF, 5, 11, 9, 5, 1, 3), b'\x05\x20free to')
        c.dump(0)
        c.shut(1, 2)
    # The first window may go before the others.
    for name, sty in (('split-first', 6), ('split-first80', 2)):
        c = new(name, sty, fore=2, back=0, rows=8)
        c.w(b'first')
        c.open(1)
        c.w(dwset(0, 0, 8, 30, 8, 1, 3), b'\x05\x20second')
        c.use(0)
        c.w(esc(0x24))
        c.use(1)
        c.w(esc(0x21), b' stays')
        c.dump()
        c.use(0)
        c.w(dwset(0xFF, 4, 0, 20, 7, 3, 2), b'\x05\x20back')
        c.dump()
        c.shut(1)

    # The graphics pointer: buffers of group 202 ($CA), which SYS/stdptrs loads.
    for name, sty in (('pointer5', 5), ('pointer6', 6), ('pointer7', 7), ('pointer8', 8)):
        c = new(name, sty, fore=1, back=0)
        wide = STRIDE[sty] * 8 // (1, 2, 2, 4)[sty - 5]
        c.w(fg(1), at(80, 30), bar(300, 90), fg(3 if sty > 5 else 1), at(200, 60), bar(400, 120))
        c.w(putgc(60, 25))                      # with no picture there is nothing to see
        c.dump()
        c.w(gcset(0xCA, 1))
        c.dump()
        c.w(putgc(99, 37))
        c.w(b'text on it', at(150, 20), line(260, 60))
        c.dump()
        c.w(gcset(0xCA, 99), gcset(1, 1))       # no such buffers: it stays
        c.w(gcset(0xCA, 5))
        c.dump()
        c.w(putgc(wide - 7, 170))               # half off the right side
        c.dump()
        # Drawn and scrolled under, and got: the pointer is not on the screen then.
        c.w(putgc(43, 21), xy(0, 2), DEL, b'under the pointer', xy(0, 23), b'\r\n\n')
        c.w(esc(0x2C, 0x55, 1, w16(80, 16, 40, 30)), esc(0x2D, 0x55, 1, w16(300, 150)))
        c.dump()
        # A picture of the screen's own type; with every colour in it.
        c.w(fg(1), at(0, 0), bar(30, 10), fg(2), at(8, 2), bar(22, 8))
        c.w(esc(0x2C, 0x55, 2, w16(1, 1, 21, 9)), gcset(0x55, 2), putgc(121, 64))
        c.dump()
        # Not the working area's, nor scaled, nor changed by LSet or PSet.
        c.w(cwarea(5, 5, 20, 10), b'\x1b\x35\x01', esc(0x2F, 2), esc(0x2E, 0xCD, 2), putgc(202, 100))
        c.dump()
        c.w(gcset(0, 0))
        c.dump()
        c.w(esc(0x2A, 0x55, 0))
    # The window that is selected has the pointer, over any of its screen.
    c = new('pointer-win', 6, fore=2, back=0, rows=12)
    c.open(1)
    c.w(dwset(0xFF, 0, 12, 40, 12, 1, 3), b'\x05\x20other')
    c.use(0)
    c.w(gcset(0xCA, 1), putgc(40, 30))
    c.use(1)
    c.w(gcset(0xCA, 2), putgc(90, 70))          # not selected: no pointer, and no move
    c.dump()
    c.use(0)
    c.w(putgc(130, 110))                        # over the other window
    c.dump()
    c.use(1)
    c.w(b'\r\nin it')
    c.w(esc(0x21))
    c.dump()
    c.w(putgc(200, 40))
    c.w(gcset(0, 0))
    c.dump()
    c.use(0)
    c.w(esc(0x21))
    c.dump()
    # An overlay starts with the pointer of the window under it.
    c.w(esc(0x22, 1, 4, 2, 20, 6, 1, 3), b'overlay')
    c.dump()
    c.w(gcset(0xCA, 4))
    c.dump()
    c.w(esc(0x23))
    c.dump()
    # A new window has none, then one where the last was.
    c.w(gcset(0, 0))
    c.use(1)
    c.w(esc(0x24), dwset(0xFF, 0, 12, 40, 12, 1, 3), b'\x05\x20new', esc(0x21))
    c.dump()
    c.w(gcset(0xCA, 3))
    c.dump()
    c.w(gcset(0, 0))
    c.use(0)
    c.w(esc(0x21))
    c.shut(1)

    # Auto-follow: the pointer is where the mouse is, and an arrow off the working area.
    for name, sty in (('follow5', 5), ('follow6', 6)):
        c = new(name, sty, fore=1, back=0, rows=20)
        c.w(gcset(0xCA, 2), cwarea(4, 3, 20, 10))
        c.follow(1)
        for x, y in ((100, 50), (62, 50), (30, 50), (100, 24), (100, 23), (320, 100),
                     (382, 103), (384, 103), (100, 104), (600, 180)):
            c.mouse(x ^ 2, y)                   # twice: coming back in, the arrow stays a move
            c.mouse(x, y)
            c.dump()
        c.w(gcset(0xCA, 4))                     # asked for out there, then back in
        c.dump()
        c.mouse(90, 60)
        c.dump()
        c.follow(0)
        c.mouse(200, 90)
        c.dump()
        c.w(gcset(0, 0))

    # A button down in another window of the screen does not select it, though CoWin
    # means it to (L1B8D): it looks again for the mouse in the window it is leaving, as
    # L1C19 takes that in Y and what was found is in X. Each has its own pointer.
    for name, sty in (('click5', 5), ('click6', 6)):
        half = COLS[sty] // 2
        c = new(name, sty, fore=1, back=0, rows=10)
        c.w(gcset(0xCA, 2), b'top')
        c.follow(1)
        c.open(1)
        c.w(dwset(0xFF, 0, 10, half, 10, 0, 1), b'\x05\x20left', gcset(0xCA, 3))
        c.follow(1)
        c.open(2)
        c.w(dwset(0xFF, half, 10, half, 10, 1, 0), b'\x05\x20right', gcset(0xCA, 4))
        for x, y in ((100, 120), (400, 120), (100, 170)):
            c.mouse(x, y)
            c.mouse(x, y, 1)                    # button A
            c.mouse(x, y)
            c.dump()
        c.mouse(102, 121, 0, 1)                 # button B, then a drag out of the window
        c.mouse(200, 60)
        c.mouse(200, 60, 1)
        c.mouse(400, 90, 1)
        c.mouse(400, 90)
        c.dump()
        c.use(1)                                # and the other way, from one selected
        c.w(esc(0x21))
        c.mouse(200, 60)
        c.mouse(200, 60, 1)
        c.mouse(200, 60)
        c.dump()
        c.w(gcset(0, 0))
        c.follow(0)
        c.use(2)
        c.w(gcset(0, 0))
        c.use(0)
        c.w(esc(0x21), gcset(0, 0))
        c.follow(0)
        c.shut(1, 2)

    # Blink, like underline, is a bit of each character's attribute: what moves the
    # character moves it, what clears one drops it, and an overlay starts with it.
    c = new('tblink', 2, fore=2, back=0)
    c.w(b'\x1f\x24Blink\x1f\x25 steady')
    c.dump()
    for name, sty in (('tblink40', 1), ('tblink80', 2)):
        c = new(name, sty, fore=2, back=0)
        for i in range(6):
            c.w(b'%d' % i, b' \x1f\x24blink\x1f\x25 \x1f\x24\x1f\x22both\x1f\x23 one\x1f\x25 none\r\n')
        c.w(b'\x1f\x24a\x1f\x20inverse\x1f\x21', fg(4), b'fore', bg(1), b'back', b' wraps at the edge' * 5)
        c.dump()
        c.w(xy(3, 1), INS, b'INS', xy(0, 4), DEL, xy(9, 3), b'\x04', xy(0, 5), b'\x03', xy(0, 12), lines(13))
        c.dump()
        c.w(b'\x1f\x22', esc(0x22, 1, 4, 2, 14, 5, 3, 0), b'overlay \x1f\x23blinks \x1f\x25and not')
        c.dump()
        c.w(b'\x1b\x23still both \x1f\x23blink', esc(0x22, 0, 4, 2, 14, 5, 3, 0), b'\x1f\x25no save')
        c.w(b'\x1b\x23blink', xy(0, 20), b'\x0bend')
        c.dump()
        c.w(cwarea(2, 2, 20, 8), CLS, b'in the area \x1f\x25' * 2)
        c.dump()
        c.w(b'\x1f\x24', esc(0x24), dwset(sty, 0, 0, COLS[sty], 24, 2, 0, 0), b'\x1b\x21\x05\x20anew')
        c.dump()

    # The text cursor: a font's cell turned over, in the window selected and no other.
    for sty in (5, 7, 8):
        c = new('gcursor%d' % sty, sty, fore=1, back=0)
        c.w(CURSON, b'the first line\r\nand')
        c.dump()
        c.w(xy(4, 0), fg(0))
        c.dump()
    c = new('gcursor6', 6, fore=2, back=0)
    c.w(CURSON, b'under, \x1f\x22line')
    c.dump()
    c.w(b'\x1f\x23', xy(0, 2), b'm' * 40)        # on the next line already
    c.dump()
    c.w(xy(39, 23), b'Z')
    c.dump()
    c.w(CURSOFF)
    c.dump()
    c.w(xy(3, 22), b'\x1f\x20inverse\x1f\x21', xy(5, 22), CURSON)
    c.dump()
    c = new('gcursor-font', 6, fore=2, back=0)  # its width is the font's, even for PropSw
    c.w(CURSON, esc(0x3A, 0xC8, 2), b'six wide')
    c.dump()
    c.w(b'\r\n', esc(0x3F, 1), b'proportional')
    c.dump()
    c.w(xy(0, 4), esc(0x3F, 0), b'i' * 53)
    c.dump()
    c.w(esc(0x3A, 0xC8, 1), esc(0x3F, 1), b'fill it')
    c.dump()
    c = new('gcursor-move', 6, fore=2, back=0)
    c.w(CURSON, cwarea(4, 4, 12, 6), b'\x08')      # left of the first column
    c.dump()
    c.w(b'H', xy(0, 2), b'\x08')
    c.dump()
    c.w(b'L', xy(1, 3), b'\x08')
    c.dump()
    c.w(b'M', xy(11, 4), b'\x06')                 # right of the last
    c.dump()
    c.w(b'R', xy(5, 0), b'\x09U', xy(11, 5), b'\x06')
    c.dump()
    c.w(xy(3, 2), b'\x0d')
    c.dump()
    c = new('gcursor-tmove', 1, fore=2, back=0)  # the same moves in a text window
    c.w(cwarea(4, 4, 12, 6), b'\x08H', xy(0, 2), b'\x08L', xy(1, 3), b'\x08M')
    c.w(xy(11, 4), b'\x06R', xy(5, 0), b'\x09U')
    c.dump()
    c = new('gcursor-ov', 6, fore=2, back=0)    # an overlay starts with its window's
    c.w(CURSON, b'window', esc(0x22, 1, 5, 5, 20, 10, 1, 3), b'in')
    c.dump()
    c.w(CURSOFF)
    c.dump()
    c.w(b'\x1b\x23')                             # and leaves the window's alone
    c.dump()
    c.w(CURSOFF, esc(0x22, 0, 5, 5, 20, 10, 1, 3), b'no save', CURSON)
    c.dump()
    c.w(b'\x1b\x23')
    c.dump()
    c = new('gcursor-win', 6, fore=2, back=0, rows=10)
    c.w(CURSON, b'one')
    c.open(1)
    c.w(dwset(0xFF, 0, 12, 20, 10, 1, 3), b'two')  # a new window's is on
    c.dump()
    c.w(b'\x1b\x21')
    c.dump()
    c.use(0)
    c.w(b' more')                               # not while the other is selected
    c.dump()
    c.use(1)
    c.w(gcset(0xCA, 1), putgc(50, 100))         # the pointer over the cursor
    c.dump()
    c.w(gcset(0, 0))
    c.use(0)
    c.w(b'\x1b\x21')
    c.dump()
    c.shut(1)
    # On a text screen the cursor changes over the colours of the cell's attribute.
    for name, sty in (('tcursor40', 1), ('tcursor80', 2)):
        c = new(name, sty, fore=2, back=0, rows=10)
        c.w(CURSON, b'under, \x1f\x22line\x1f\x23 \x1f\x24blink\x1f\x25')
        c.dump()
        c.w(xy(8, 0))
        c.dump()
        c.w(xy(15, 0))
        c.dump()
        c.w(xy(0, 2), b'm' * COLS[sty])
        c.dump()
        c.w(esc(0x22, 1, 5, 4, 20, 5, 1, 3), b'in')
        c.dump()
        c.w(CURSOFF)
        c.dump()
        c.w(b'\x1b\x23')
        c.dump()
        c.open(1)
        c.w(dwset(0xFF, 0, 12, 20, 10, 1, 3), b'two')
        c.dump()
        c.w(b'\x1b\x21')
        c.dump()
        c.use(0)
        c.w(b'\x1b\x21')
        c.dump()
        c.shut(1)
    # Every character from $20 to $FF: in text, in each size of 128-character font, where
    # none is loaded, in a font of 224, and one to a write as well as many.
    every = bytes(range(0x20, 0x100))
    for name, sty in (('chars40', 1), ('chars80', 2)):
        c = new(name, sty, fore=2, back=0)
        c.w(every)
        c.dump()
        c.w(xy(0, 12), b'\x1f\x22')
        for ch in every:
            c.w(bytes([ch]))
        c.dump()
    # Characters up to all 8 wide, starting in any column, and with a gap in them.
    big = b''.join(bytes(b & (0xFF, 0x7E, 0x3F, 0x1B, 0x66, 0x01, 0)[i % 7] for b in
                         [i, 255 - i] + [0x81 ^ (i >> j) for j in range(6)]) for i in range(224))
    c = new('gchars', 6, fore=2, back=0)
    c.w(every, b'\r\n', esc(0x3A, 0xC8, 2), every, b'\r\n', esc(0x3A, 0xC8, 3))
    # That font has 13 in a buffer rounded up to 16: the last 3 are whatever was there.
    c.w(bytes(ch for ch in every if ch & 0xDF not in (0xCE, 0xCF, 0xD0)))
    c.dump()
    c.w(CLS, esc(0x3A, 0xC8, 1))
    for ch in every:
        c.w(bytes([ch]))
    c.w(b'\r\n', esc(0x3D, 1), esc(0x3F, 1), every, esc(0x3D, 0), b'\r\n', every, esc(0x3F, 0))
    c.dump()
    # Short lines, as GrfDrv runs a wide character over the edge of the screen on to the
    # next line of pixels, when the one before was narrow enough to stay on this one.
    def short(chars):
        return [chars[i:i + 30] + b'\r\n' for i in range(0, len(chars), 30)]
    c = new('gchars-224', 6, fore=2, back=0)
    c.w(esc(0x2B, 9, 1, 5, w16(8, 8, len(big))))
    for i in range(0, len(big), 128):
        c.w(big[i:i + 128])
    c.w(esc(0x3A, 9, 1), every)
    for ch in every:
        c.w(bytes([ch]))
    c.w(b'\r\n', esc(0x3F, 1), *short(every), esc(0x3F, 0))
    c.dump()
    c.w(CLS, esc(0x3F, 1), esc(0x3D, 1), b'\x1f\x22', *short(every), b'\x1f\x23', *short(every[::-1]))
    c.w(esc(0x3F, 0), esc(0x3D, 0), esc(0x3A, 0xC8, 1), esc(0x2A, 9, 1))
    c.dump()
    # Which Get/Put buffers a program may name: the errors, and what is left after them.
    c = new('gpbufs', 6, fore=2, back=0)
    c.w(NOSCALE, at(0, 0), bar(15, 7), esc(0x29, 7, 1, w16(64)), esc(0x29, 7, 2, w16(64)))
    for grp, buf in ((0, 1), (0, 0), (0xFF, 1), (0xFF, 0), (7, 0), (9, 1)):
        if grp != 9:
            c.w(esc(0x29, grp, buf, w16(16)))
            c.w(esc(0x2C, grp, buf, w16(0, 0, 8, 2)))
            c.w(esc(0x2B, grp, buf, 6, w16(8, 1, 2)), b'\x00\x00')
        c.w(esc(0x2D, grp, buf, w16(40, 40)))
        if grp != 0 or buf != 0:
            c.w(esc(0x2E, grp, buf))
            c.w(esc(0x2E, 0, 0))
        if grp != 7:
            c.w(esc(0x2A, grp, buf))
    for buf in (1, 1, 0, 0):
        c.w(esc(0x2A, 7, buf))
    c.dump()

    # Codes there are none of: an error after $1B, which ends the write; nothing after
    # $1F; and the control codes left over. ($1B $60 to $63 are pico-os9's own.)
    none = (0x00, 0x1B, 0x1F, 0x26, 0x27, 0x28, 0x37, 0x38, 0x3B, 0x3E, 0x4C, 0x4D, 0x55, 0x56,
            0x5B, 0x5F, 0x64, 0x7F, 0x80, 0xA0, 0xA1, 0xFF)
    for name, sty in (('badesc80', 2), ('badesc6', 6)):
        c = new(name, sty, fore=2, back=0)
        for i, code in enumerate(none):
            c.w(xy(i % 4 * 9, i // 4), b'%02X' % code, esc(code), b'no')
            c.w(b'yes')
        c.w(xy(0, 7), b'split', b'\x1b')          # the code in a write of its own
        c.w(b'\x26no')
        c.w(b'yes')
        c.w(xy(0, 8), *(b'\x1f%cf' % v for v in (0x00, 0x1B, 0x26, 0x2F, 0x32, 0x40, 0xFF)))
        c.w(xy(0, 9), *(b'%cc' % v for v in (*range(0x0E, 0x1B), 0x1C, 0x1D, 0x1E)), b'end')
        c.dump()

    # 25 rows on a graphics screen of 24 that is there already.
    c = new('tall25', 6, fore=2, back=1, rows=12)
    c.open(1)
    c.w(dwset(0xFF, 0, 0, 40, 25, 3, 0))
    c.w(dwset(0xFF, 0, 12, 40, 13, 3, 0))
    c.w(dwset(0xFF, 0, 12, 40, 12, 3, 0), b'below')
    c.use(0)
    c.dump()
    c.shut(1)

    # DefGPB, GPLoad and GetBlk on a buffer there already, and DefGPB's bytes as a pattern.
    c = new('gpdef', 6, fore=3, back=0)
    c.w(esc(0x29, 7, 1, w16(64)))
    c.w(esc(0x29, 7, 1, w16(64)))                 # there already
    c.w(esc(0x29, 7, 1, w16(16)))
    c.w(esc(0x2B, 7, 1, 6, w16(8, 2, 4)), b'\x1b\x1b\x1b\x1b')
    c.w(esc(0x2B, 7, 1, 6, w16(160, 4, 160)), bytes(160))  # too big for it
    c.w(NOSCALE, esc(0x2C, 7, 1, w16(0, 0, 64, 8)))     # and so is this
    c.w(esc(0x2C, 7, 1, w16(0, 0, 32, 8)))
    c.w(esc(0x29, 7, 2, w16(64)))
    c.fill(7, 2, bytes((0x1B * (r + 1) + i * 0x35) & 0xFF for r in range(8) for i in range(8)))
    c.w(esc(0x2E, 7, 2), at(4, 4), bar(75, 30), esc(0x2E, 0, 0))
    c.w(esc(0x2E, 7, 1), at(4, 40), bar(75, 50), esc(0x2E, 0, 0))
    c.w(esc(0x2D, 7, 1, w16(100, 4)))
    c.dump()

    # SS.Joy with nothing in either port (design.md §8 row 30): JoyDrv's search
    # finds XRoar's 32767 at 32, and GSJoy gives 63 less Y. GSJoy takes the
    # buttons of the left stick for any low byte of X but 0, and JoyDrv its
    # position for 1 and 2. A window not displayed has 0, 0 and 0.
    c = new('joy', 1)
    for sel in (0, 1, 2, 3, 0xFF, 0x100):
        c.getstat(JOY, sel)
    c.open(1)
    c.w(dwset(1, 0, 0, 40, 24, 2, 0, 0))
    c.getstat(JOY, 0)
    c.getstat(JOY, 1)
    c.shut(1)
    c.getstat(JOY, 1)

    # SS.ScInf: the blocks, where the working area starts in them, and its edges.
    for name, sty in (('scinf40', 1), ('scinf80', 2), ('scinf5', 5), ('scinf6', 6),
                      ('scinf7', 7), ('scinf8', 8)):
        c = new(name, sty)
        c.info()
        c.w(cwarea(3, 2, 30, 12))
        c.info()
        c.w(esc(0x22, 1, 4, 5, 20, 6, 2, 3))       # an overlay, and its own area
        c.info()
        c.w(cwarea(1, 1, 10, 3))
        c.info()
        c.w(esc(0x23))
        c.info()
        if sty < 5:                             # X would be its place in a block
            continue                            # that text screens share
        c.w(cwarea(0, 0, COLS[sty], 24))
        c.open(1)
        c.w(dwset(sty, 0, 0, COLS[sty], 12, 2, 0, 0))
        c.info()
        c.shut(1)
        c.info()

    # Windows that share a screen share its memory.
    c = Case('scinf-split', 2, rows=10)
    out.append(c)
    c.info()
    c.open(1)
    c.w(dwset(0xFF, 10, 12, 40, 8, 2, 0, 0))
    c.info()
    c.w(cwarea(3, 2, 30, 5))
    c.info()
    c.w(esc(0x22, 1, 4, 1, 20, 4, 2, 3))
    c.info()
    c.w(cwarea(2, 1, 9, 2))
    c.info()
    c.w(esc(0x22, 0, 1, 2, 12, 3, 2, 3))
    c.info()
    c.w(esc(0x23))
    c.info()
    c.w(esc(0x23))
    c.info()
    c.w(cwarea(0, 0, 40, 8))
    c.info()
    c.shut(1)

    # Text written straight to the screen, and what the driver then does with it.
    for name, sty in (('tpoke40', 1), ('tpoke80', 2)):
        c = new(name, sty)
        n = STRIDE[sty]
        c.w(lines(23))
        c.poke(2 * n + 8, b''.join(bytes([ch, at_]) for ch, at_ in
                                   zip(b'Direct to the screen', range(0, 0x100, 13))))
        c.dump()
        c.w(xy(0, 23), b'\r\nScrolled\r\n')       # with it
        c.dump()
        c.w(esc(0x22, 1, 2, 0, 20, 5, 2, 3), b'Over')
        c.poke(6 * n, b'A\x0aB\x53C\xbf')
        c.poke(n + 10, b'o\x11v\x22')             # on the overlay
        c.dump()
        c.w(esc(0x23))                           # and what was under it is back
        c.dump()
        c.w(xy(0, 6), INS, xy(0, 3), DEL, xy(1, 5), b'new', xy(2, 0), b'\x04')
        c.poke(23 * n, bytes([0x41, 0x3A]) * (n // 2))
        c.w(xy(0, 23), b'\x0a')
        c.dump()

    for c in out:
        c.use(0)
        c.w(b'\x1b\x24')                        # DWEnd
    return out


# ---- Disks -----------------------------------------------------------------


def be(b):
    return int.from_bytes(b, 'big')


def read_file(img, name):
    """The contents of a file in the root directory of an RBF image."""
    def body(fd):
        s, data = img[fd * 256:fd * 256 + 256], b''
        for i in range(16, 256, 5):
            lsn, n = be(s[i:i + 3]), be(s[i + 3:i + 5])
            if n == 0:
                break
            data += img[lsn * 256:(lsn + n) * 256]
        return data[:be(s[9:13])]
    d = body(be(img[8:11]))
    for i in range(0, len(d), 32):
        e = d[i:i + 29]
        n = next((j for j, ch in enumerate(e) if ch & 0x80), 28) + 1
        if e[0] and bytes(ch & 0x7F for ch in e[:n]).decode().lower() == name:
            return body(be(d[i + 29:i + 32]))
    return None


def make_disk(files):
    """A 40-track double-sided RBF disk: files in its root, the rest free."""
    total, used = 40 * 18 * 2, 4
    img = bytearray(total * 256)

    def put(lsn, data):
        img[lsn * 256:lsn * 256 + len(data)] = data

    def fd(lsn, attr, size, start, count):
        s = bytes([attr, 0, 0, 126, 1, 1, 0, 0, 1]) + struct.pack('>I', size) + bytes([126, 1, 1])
        put(lsn, s + (start.to_bytes(3, 'big') + struct.pack('>H', count) if count else b''))

    def entry(name, lsn):
        b = name.encode()
        return (b[:-1] + bytes([b[-1] | 0x80])).ljust(29, b'\0') + lsn.to_bytes(3, 'big')

    root = entry('..', 2) + entry('.', 2)
    for name, attr, data in files:
        n = (len(data) + 255) // 256
        fd(used, attr, len(data), used + 1, n)
        put((used + 1), data)
        root += entry(name, used)
        used += 1 + n
    fd(2, 0xBF, len(root), 3, 1)
    put(3, root)
    z = bytearray(256)
    z[0:3] = total.to_bytes(3, 'big')
    z[3:11] = bytes([18]) + struct.pack('>HH', total // 8, 1) + (2).to_bytes(3, 'big')
    z[13:19] = b'\xff\x12\x34\x03\x00\x12'
    z[31:35] = b'REC\xc4'
    z[63:77] = bytes([1, 1, 0x20, 1, 0, 40, 2, 1, 0, 18, 0, 18, 3, 8])
    put(0, z)
    for s in range(2048):
        if s < used or s >= total:
            img[256 + s // 8] |= 0x80 >> (s % 8)
    return bytes(img)


def second_disk(cpu, want, least=0):
    """A module that is on the release's second disk, not the one that boots."""
    with zipfile.ZipFile(os.path.join(ROOT, 'out', 'os9-dl', 'nos9%dl2v030300coco3.zip' % cpu)) as z:
        img = z.read('nos9%dl2v030300coco3_40d_2.dsk' % cpu)
    for at in range(0, len(img), 256):
        if img[at:at + 2] == b'\x87\xcd':
            name = at + be(img[at + 4:at + 6])
            if img[name:name + len(want)] == want and be(img[at + 2:at + 4]) >= least:
                return img[at:at + be(img[at + 2:at + 4])]
    sys.exit('record-gfx.py: no %r on the second disk' % want)


def swap_cogrf(img, cowin):
    """Boot CoWin for CoGrf. The boot file grows, so it moves: over commands from dcheck
    to disasm, which the recorder does not run."""
    at, size = be(img[0x15:0x18]) * 256, be(img[0x18:0x1A])
    boot = bytes(img[at:at + size])
    i = next(i for i in range(size) if boot[i:i + 2] == b'\x87\xcd' and
             boot[i + be(boot[i + 4:i + 6]):][:5] == b'CoGr\xe6')
    boot = boot[:i] + cowin + boot[i + be(boot[i + 2:i + 4]):]

    def sectors(name):
        e = img.find((name[:-1] + chr(ord(name[-1]) | 0x80)).encode('latin-1').ljust(29, b'\0'))
        fd = be(img[e + 29:e + 32])
        return fd, be(img[fd * 256 + 16:fd * 256 + 19]) + be(img[fd * 256 + 19:fd * 256 + 21])
    to, end = sectors('dcheck')[0], sectors('disasm')[1]
    if (end - to) * 256 < len(boot):
        sys.exit('record-gfx.py: no room on the boot disk for CoWin')
    img[to * 256:to * 256 + len(boot)] = boot
    img[0x15:0x1A] = to.to_bytes(3, 'big') + struct.pack('>H', len(boot))


def boot_disk(cpu):
    """The released disk, its startup replaced in place by ours, and CoWin for its
    CoGrf: only CoWin moves the pointer with the mouse."""
    name = 'nos9%dl2v030300coco3_40d_1.dsk' % cpu
    img = bytearray(open(os.path.join(ROOT, 'roms', name), 'rb').read())
    old = read_file(img, 'startup')
    new = (b'merge sys/stdfonts sys/stdptrs sys/stdpats_2 sys/stdpats_4 sys/stdpats_16>/w7\r'
           b'load /d1/covdg\rxmode /w6 par=1 pag=10\rxmode /w5 par=0 pag=10\r/d1/gfx_replay\r')
    i = img.find(old[:200])
    if i < 0 or len(old) < len(new) + 1:
        sys.exit('record-gfx.py: no startup to replace on ' + name)
    img[i:i + len(old)] = new + b'*' * (len(old) - len(new) - 1) + b'\r'
    swap_cogrf(img, second_disk(cpu, b'CoWi\xee'))
    return bytes(img)


# ---- Recording -------------------------------------------------------------


def packbits(d):
    """Runs and literals: n < 128 is n + 1 bytes as they are, else a byte n - 126 times."""
    out, i, lit = bytearray(), 0, bytearray()

    def flush():
        for j in range(0, len(lit), 128):
            part = lit[j:j + 128]
            out.extend(bytes([len(part) - 1]) + part)
        lit.clear()
    while i < len(d):
        n = 1
        while i + n < len(d) and n < 129 and d[i + n] == d[i]:
            n += 1
        if n >= 3:
            flush()
            out.extend([n + 126, d[i]])
        else:
            lit.extend(d[i:i + n])
        i += n
    flush()
    return bytes(out)


def run(cpu, todo, work):
    os.makedirs(work, exist_ok=True)
    lwasm = shutil.which('lwasm') or os.path.join(ROOT, 'out/lwtools/bin/lwasm')
    prog = os.path.join(work, 'gfx_replay')
    subprocess.run([lwasm, '--6809', '--format=os9', '-o', prog,
                    os.path.join(ROOT, 'tools', 'gfx_replay.asm')], check=True)
    script = struct.pack('>BH', 5, 4) + b'\x00/w\r' + struct.pack('>BHB', 7, 1, 0)
    for c in todo:
        for op, pl in c.ops:
            script += struct.pack('>BH', op, len(pl)) + pl
    d0, d1 = os.path.join(work, 'boot.dsk'), os.path.join(work, 'data.dsk')
    open(d0, 'wb').write(boot_disk(cpu))
    open(d1, 'wb').write(make_disk([('gfx_replay', 0x3F, open(prog, 'rb').read()),
                                     # the larger of two, with the CoCo 2's graphics
                                     ('covdg', 0x3F, second_disk(cpu, b'CoVD\xc7', 3000)), ('in', 0x1B, script)]))
    roms = os.environ.get('XROAR_ROMS', os.path.expanduser('~/.xroar/roms'))
    subprocess.run(['xroar', '-c', os.devnull, '-machine', 'coco3' if cpu == 6809 else 'coco3h',
                    '-ram', '512', '-ui', 'null', '-ao', 'null', '-no-ratelimit',
                    '-machine-cart', 'rsdos', '-rompath', roms, '-load-fd0', d0, '-load-fd1', d1,
                    '-type', 'DOS\\r', '-timeout', '3000',
                    # gfx_replay writes there when it is done; nothing else does
                    '-trap', 'write=0xff5f', '-trap-timeout', '2'],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
    return read_file(open(d1, 'rb').read(), 'out') or b''


def main():
    args, cpu, dest = sys.argv[1:], 6309, os.path.join(ROOT, 'test', 'host', 'gfx')
    if '-h' in args or '--help' in args:
        print(__doc__)
        return
    if '--cpu' in args:
        i = args.index('--cpu')
        cpu = int(args[i + 1])
        del args[i:i + 2]
        if cpu != 6309:
            dest = os.path.join(ROOT, 'out', 'gfx-%d' % cpu)
    todo = cases()
    bad = set(args) - {c.name for c in todo}
    if bad:
        sys.exit('record-gfx.py: no such case: ' + ' '.join(sorted(bad)))
    todo = [c for c in todo if not args or c.name in args]
    os.makedirs(dest, exist_ok=True)
    # The log shares a 360 KB disk with the script: a boot for each 250 KB.
    batches, batch, size = [], [], 0
    for c in todo + [None]:
        n = sum(be(pl) if op == 4 else 6144 for op, pl in c.ops if op in (4, 14)) if c else 0
        if batch and (c is None or size + n > 250000 or c.alone or batch[-1].alone):
            batches.append(batch)
            batch, size = [], 0
        batch.append(c)
        size += n
    with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
        logs = [pool.submit(run, cpu, b, os.path.join(WORK, str(i))) for i, b in enumerate(batches)]
        for b, log in zip(batches, logs):
            save(log.result(), b, dest)


def save(log, batch, dest):
    """Cut one boot's log into the cases' recordings."""
    pos = 8                                     # the first open
    for c in batch:
        out, last = b'PGFX' + bytes([c.sty]), bytes(6144)
        for op, pl in c.ops:
            if op in (3, 7, 8):
                if op != 8:
                    out += struct.pack('>BH', op, len(pl)) + pl
                continue
            res = log[pos:pos + 8]
            kind = {1: b'W', 2: b'S', 4: b'D', 5: b'O', 6: b'O', 9: b'S', 10: b'F',
                    11: b'S', 12: b'P', 13: b'V', 14: b'G', 15: b'A'}[op]
            if len(res) < 8 or res[:1] != kind:
                sys.exit('record-gfx.py: the log stops in %s: %r' % (c.name, res))
            pos += 8
            out += struct.pack('>BH', op, len(pl)) + pl + res[1:2]
            if op == 2:
                out += res[2:8]
            if op == 11:                        # A, X, Y, and U from the entry after
                out += res[2:3] + res[4:8] + log[pos + 2:pos + 4]
                pos += 8
            if op == 15:                        # the buffer's number
                out += res[3:4]
            if op in (13, 14):                        # A, the cursor's offset, the screen
                out += res[2:3] + res[4:6]
            if op == 4 or (op in (13, 14) and res[1] == 0):
                size = be(pl) if op == 4 else 512 if op == 13 else 6144
                screen = log[pos:pos + size]
                pos += size
                if op == 14:                    # what is not as it was the last time
                    screen, last = bytes(a ^ b for a, b in zip(screen, last)), screen
                packed = packbits(screen)
                out += struct.pack('>H', len(packed)) + packed
        open(os.path.join(dest, c.name + '.gfx'), 'wb').write(out)
        print('%-12s %5d bytes' % (c.name, len(out)))


if __name__ == '__main__':
    main()
