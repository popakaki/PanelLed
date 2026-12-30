"""Проверка протокола HT1621 без железа.

Подменяет machine/time, гоняет micropython/mc1368c.py и декодирует поток
по правилам HT1621:
    команда : "100" + 9 бит (младшие 8 — код)
    запись  : "101" + 6 бит адреса (addr << 2) + 4-битные слова, автоинкремент
Проверяет: инициализацию, заливку, очистку, разряды, значки, скан и оба
варианта нумерации COM внутри полубайта.

Запуск: python tools/sim_ht1621.py
"""

import os
import sys
import types
import io
import contextlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "micropython"))

CS_NUM, WR_NUM, DATA_NUM = 5, 6, 7


class Bus:
    """Слушает линии по номерам GPIO (независимо от объекта Pin)."""

    def __init__(self):
        self.frames = []
        self.bits = []
        self.state = {CS_NUM: 1, WR_NUM: 1, DATA_NUM: 0}

    def attach(self, pin):
        pass

    def sample(self, pin):
        self.state[pin.num] = pin.value()
        if pin.num == CS_NUM:
            if pin.value() == 0:
                self.bits = []
            else:
                if self.bits:
                    self.frames.append(self.bits)
                self.bits = []
        elif pin.num == WR_NUM and pin.value() == 1 and self.state[CS_NUM] == 0:
            self.bits.append(self.state[DATA_NUM])


bus = Bus()


class FakePin:
    def __init__(self, num, mode=None, value=0):
        self.num = num
        self._v = 1 if value else 0
        bus.attach(self)

    def value(self, v=None):
        if v is None:
            return self._v
        self._v = 1 if v else 0
        bus.sample(self)


machine = types.ModuleType("machine")
machine.Pin = FakePin
machine.Pin.OUT = 1
machine.Pin.IN = 0
sys.modules["machine"] = machine

ut = types.ModuleType("time")
ut.sleep_ms = lambda ms: None
ut.sleep_us = lambda us: None
ut.sleep = lambda s: None
sys.modules["time"] = ut

import mc1368c  # noqa: E402


def decode(frames):
    cmds = []
    ram = bytearray(32)
    for bits in frames:
        if not bits:
            continue
        head = "".join(map(str, bits[:3]))
        rest = bits[3:]
        if head == "100":
            assert len(rest) == 9, "команда: ожидалось 9 бит, пришло %d" % len(rest)
            cmds.append(int("".join(map(str, rest)), 2) & 0xFF)
        elif head == "101":
            # ОЗУ HT1621: 32 x 4 бита, адрес инкрементируется каждые 4 бита
            assert len(rest) >= 6 and (len(rest) - 6) % 4 == 0, \
                "запись: битая длина %d" % len(rest)
            addr = int("".join(map(str, rest[:6])), 2) >> 2
            body = rest[6:]
            for i in range(0, len(body), 4):
                assert addr < 32, "адрес за пределами ОЗУ: %d" % addr
                ram[addr] = int("".join(map(str, body[i:i + 4])), 2)
                addr += 1
        else:
            raise AssertionError("неизвестный префикс: %s" % head)
    return cmds, ram


def take():
    cmds, ram = decode(bus.frames)
    bus.frames.clear()
    return cmds, ram


# ---------- 1. инициализация ----------
d = mc1368c.HT1621(cs=CS_NUM, wr=WR_NUM, data=DATA_NUM)
cmds, _ = take()
assert cmds == [mc1368c.SYS_EN, mc1368c.BIAS_4COM, mc1368c.LCD_ON], \
    "init: %s" % [hex(c) for c in cmds]
print("init ....... OK  команды 0x%02X 0x%02X 0x%02X" % tuple(cmds))

# ---------- 2. alles / очистка ----------
d.all_on()
_, ram = take()
assert list(ram) == [0x0F] * 32
print("all_on ..... OK  32 x 0x0F (4 бита)")

d.clear()
_, ram = take()
assert list(ram) == [0] * 32
print("clear ...... OK  32 x 0x00")

# ---------- 3. разряды ----------
d.text("0123456789ABCDEF")
_, ram = take()
for i, ch in enumerate("0123456789ABCDEF"):
    b = mc1368c.FONT[mc1368c.glyph(ch)]
    assert ram[2 * i] == (b >> 4), "разряд %d: старший полубайт" % i
    assert ram[2 * i + 1] == (b & 0x0F), "разряд %d: младший полубайт" % i
print("text ....... OK  16 разрядов 0123456789ABCDEF")

d.clear()
take()
d.text("AB")
_, ram = take()
assert ram[0] == 0x7 and ram[1] == 0x7, "A: %s" % [hex(x) for x in ram[:2]]
assert ram[2] == 0x6 and ram[3] == 0xE, "B: %s" % [hex(x) for x in ram[2:4]]
assert sum(ram) == 0x7 + 0x7 + 0x6 + 0xE, "лишние разряды"
print("шрифт ...... OK  'A'=0x77 'B'=0x6E (как в библиотеке MC1368c)")

# ---------- 4. значки ----------
d.clear()
take()
for pos in mc1368c.ICON_POS:
    d.icon(pos, True)
d.flush()
_, ram = take()
for pos in mc1368c.ICON_POS:
    assert ram[2 * pos] & 0x08, "значок %d не в бите 3" % pos
assert sum(1 for v in ram if v) == len(mc1368c.ICON_POS)
print("значки ..... OK  10 значков = бит 3 SEG 2*pos (0,2,3,5,6,7,10,11,13,15)")

# ---------- 5. обратный порядок COM внутри полубайта ----------
d2 = mc1368c.HT1621(cs=CS_NUM, wr=WR_NUM, data=DATA_NUM, nibble_reversed=True)
take()
d2.clear()
take()
d2.text("0")
_, ram = take()
b = mc1368c.FONT[0]
assert ram[0] == mc1368c.rev4(b >> 4) and ram[1] == mc1368c.rev4(b & 0x0F), \
    "nibble_reversed: 0x%02X 0x%02X" % (ram[0], ram[1])
d2.clear()
take()
d2.icon(1, True)
d2.flush()
_, ram = take()
assert ram[2] & 0x01, "nibble_reversed: значок должен быть в бите 0"
print("nibble_rev . OK  вариант «зеркального» полубайта работает")

# ---------- 6. обратный порядок разрядов ----------
d3 = mc1368c.HT1621(cs=CS_NUM, wr=WR_NUM, data=DATA_NUM, pos_reversed=True)
take()
d3.clear()
take()
d3.text("01")
_, ram = take()
assert ram[30] == (mc1368c.FONT[0] >> 4) and ram[31] == (mc1368c.FONT[0] & 0x0F)
assert ram[28] == (mc1368c.FONT[1] >> 4) and ram[29] == (mc1368c.FONT[1] & 0x0F)
print("pos_rev .... OK  разряды можно развернуть (0 -> SEG 30/31)")

# ---------- 7. скан ----------
for i in range(32):
    d.ram[i] = 0
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    d.scan()
frames = list(bus.frames)
bus.frames.clear()
expected = [(s, c) for s in range(32) for c in range(4)]
assert len(frames) == len(expected), "scan: %d кадров" % len(frames)
for (seg, com), f in zip(expected, frames):
    _, r = decode([f])
    nz = [(i, b) for i in range(32) for b in range(4) if (r[i] >> b) & 1]
    assert nz == [(seg, com)], "scan: кадр %d,%d -> %s" % (seg, com, nz)
print("scan ....... OK  128 кадров, ровно по одному сегменту SEG/COM")

print("\nВсе проверки пройдены.")
