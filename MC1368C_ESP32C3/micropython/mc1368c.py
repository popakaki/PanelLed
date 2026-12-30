"""Драйвер HT1621 для ЖК MC1368C (16 разрядов x 7 сегментов + 10 значков).

MicroPython, ESP32-C3 Super Mini.

Разъём модуля (6 контактов, 1 — квадратная площадка):
    1 VDD -> 3V3        2 VLCD -> 3V3 (контраст)
    3 VSS -> GND        4 DATA -> GPIO7
    5 WR  -> GPIO6      6 CS   -> GPIO5

Карта (из библиотеки MC1368c-multi, github.com/Ali-Shakir/avr):
    байт разряда: бит7 = значок, 6=E, 5=F, 4=A, 3=D, 2=C, 1=G, 0=B
    разряд i занимает SEG 2i и SEG 2i+1
    значки сидят в разрядах 0,2,3,5,6,7,10,11,13,15

Логика проверена на ПК эмулятором: tools/sim_ht1621.py
"""

from machine import Pin
import time

# --- команды: 3 бита "100" + 9 бит (в константах младшие 8) ---
SYS_DIS = 0x00
SYS_EN = 0x02
LCD_OFF = 0x04
LCD_ON = 0x06
WDT_DIS = 0x0A
RC256 = 0x30
BIAS_4COM = 0x52

ICON_POS = (0, 2, 3, 5, 6, 7, 10, 11, 13, 15)

# 0-9, A-Z, '-', пробел
FONT = bytes([
    0x7D, 0x05, 0x5B, 0x1F, 0x27, 0x3E, 0x7E, 0x15, 0x7F, 0x3F,
    0x77, 0x6E, 0x78, 0x4F, 0x7A, 0x72, 0x7C, 0x67, 0x05, 0x4D,
    0x63, 0x68, 0x54, 0x46, 0x7D, 0x73, 0x37, 0x42, 0x3E, 0x6A,
    0x6D, 0x4C, 0x5C, 0x65, 0x2F, 0x59,
    0x02, 0x00,
])


def rev4(v):
    v = ((v & 0x5) << 1) | ((v & 0xA) >> 1)
    v = ((v & 0x3) << 2) | ((v & 0xC) >> 2)
    return v & 0x0F


def glyph(ch):
    if "0" <= ch <= "9":
        return ord(ch) - ord("0")
    if "A" <= ch <= "Z":
        return 10 + ord(ch) - ord("A")
    if "a" <= ch <= "z":
        return 10 + ord(ch) - ord("a")
    if ch == "-":
        return 36
    return 37


class HT1621:
    def __init__(self, cs, wr, data, delay_us=2,
                 nibble_reversed=False, pos_reversed=False):
        self.pin_cs = Pin(cs, Pin.OUT, value=1)
        self.pin_wr = Pin(wr, Pin.OUT, value=1)
        self.pin_data = Pin(data, Pin.OUT, value=0)
        self.delay_us = delay_us
        self.nibble_reversed = nibble_reversed
        self.pos_reversed = pos_reversed
        self.icon_bit = 0 if nibble_reversed else 3
        self.ram = bytearray(32)   # ram[SEG], бит = COM
        self._init()

    # ---------- низкий уровень ----------
    def _pause(self):
        if self.delay_us:
            time.sleep_us(self.delay_us)

    def _bits(self, data, count):
        for _ in range(count):
            self.pin_wr.value(0)
            self._pause()
            self.pin_data.value(1 if (data & 0x80) else 0)
            self.pin_wr.value(1)
            self._pause()
            data = (data << 1) & 0xFF

    def _cmd(self, cmd):
        self.pin_cs.value(0)
        self._bits(0x80, 4)
        self._bits(cmd, 8)
        self.pin_cs.value(1)
        self._pause()

    def _init(self):
        self._cmd(SYS_EN)
        self._cmd(BIAS_4COM)
        self._cmd(LCD_ON)
        time.sleep_ms(10)

    # ---------- кадровый буфер ----------
    def flush(self):
        self.pin_cs.value(0)
        self._bits(0xA0, 3)      # "101" = WRITE
        self._bits(0x00, 6)      # адрес 0 (addr << 2)
        # ОЗУ: 32 адреса по 4 бита, адрес ++ каждые 4 бита
        for v in self.ram:
            self._bits((v << 4) & 0xF0, 4)
        self.pin_cs.value(1)
        self._pause()

    def clear(self):
        for i in range(32):
            self.ram[i] = 0
        self.flush()

    def all_on(self):
        for i in range(32):
            self.ram[i] = 0x0F
        self.flush()

    def set_bit(self, seg, com, on):
        if 0 <= seg < 32 and 0 <= com < 4:
            if on:
                self.ram[seg] |= 1 << com
            else:
                self.ram[seg] &= (0xFF ^ (1 << com))

    # ---------- разряды и значки ----------
    def _pos(self, i):
        return (15 - i) if self.pos_reversed else i

    def _nib(self, v):
        return rev4(v) if self.nibble_reversed else v

    def digit_byte(self, pos, b):
        if not (0 <= pos < 16):
            return
        p = self._pos(pos)
        self.ram[2 * p] = self._nib((b >> 4) & 0x0F)
        self.ram[2 * p + 1] = self._nib(b & 0x0F)

    def text(self, s):
        for i in range(32):
            self.ram[i] = 0
        for i, ch in enumerate(s[:16]):
            self.digit_byte(i, FONT[glyph(ch)])
        self.flush()

    def icon(self, pos, on):
        if not (0 <= pos < 16):
            return
        p = self._pos(pos)
        if on:
            self.ram[2 * p] |= 1 << self.icon_bit
        else:
            self.ram[2 * p] &= (0xFF ^ (1 << self.icon_bit))

    def icons(self, on=True):
        for p in ICON_POS:
            self.icon(p, on)
        self.flush()

    def scan(self):
        """По одному сегменту; печатает SEG/COM — так снимается карта стекла."""
        for seg in range(32):
            for com in range(4):
                for i in range(32):
                    self.ram[i] = 0
                self.set_bit(seg, com, True)
                self.flush()
                print("SEG=%2d COM=%d" % (seg, com))
                time.sleep_ms(300)
