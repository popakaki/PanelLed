# -*- coding: utf-8 -*-
r"""Генератор схемы подключения MC1368C (HT1621) -> ESP32-C3 Super Mini.

Рисует PNG (2x суперсэмплинг). Запуск: python tools\make_wiring.py
"""
import os
from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "hardware", "wiring_MC1368C_ESP32C3.png")
S = 2                      # суперсэмплинг
W, H = 1800, 1250

F = "C:/Windows/Fonts/"
def font(name, size):
    return ImageFont.truetype(F + name, int(size * S))

f_title  = font("arialbd.ttf", 40)
f_sub    = font("arial.ttf", 21)
f_h      = font("arialbd.ttf", 30)
f_hs     = font("arial.ttf", 18)
f_pin    = font("consola.ttf", 22)
f_pinb   = font("consolab.ttf", 22) if os.path.exists(F + "consolab.ttf") else font("consola.ttf", 22)
f_note   = font("arial.ttf", 19)
f_noteh  = font("arialbd.ttf", 21)
f_wire   = font("arial.ttf", 17)
f_small  = font("arial.ttf", 16)

img = Image.new("RGB", (W * S, H * S), "white")
d = ImageDraw.Draw(img)

def sc(*v):
    return [x * S for x in v]

def text(xy, s, f, fill="black", anchor="la"):
    d.text((xy[0] * S, xy[1] * S), s, font=f, fill=fill, anchor=anchor)

def line(pts, fill="black", width=2, joint="curve"):
    d.line([(x * S, y * S) for x, y in pts], fill=fill, width=width * S, joint=joint)

def rect(box, fill=None, outline="black", width=2, r=0):
    x1, y1, x2, y2 = sc(*box)
    if r:
        d.rounded_rectangle([x1, y1, x2, y2], radius=r * S, fill=fill, outline=outline, width=width * S)
    else:
        d.rectangle([x1, y1, x2, y2], fill=fill, outline=outline, width=width * S)

def dot(xy, r=5, fill="black"):
    x, y = xy
    d.ellipse([(x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S], fill=fill)

# ---------- фон-рамка ----------
rect((30, 30, W - 30, H - 30), outline="#c9d2dc", width=2, r=18)

# ---------- заголовок ----------
text((70, 55), "MC1368C (HT1621)  →  ESP32-C3 Super Mini", f_title, "#12263a")
text((70, 112), "Схема подключения и распиновка · переиспользуемый модуль индикации (16×7 сегментов)", f_sub, "#5b6b7b")

# ---------- модуль индикатора ----------
DX1, DY1, DX2, DY2 = 80, 200, 520, 690
rect((DX1, DY1, DX2, DY2), fill="#f7f9fc", outline="#2b4a6f", width=3, r=14)
text((DX1 + 24, DY1 + 20), "MC1368C", f_h, "#12263a")
text((DX1 + 24, DY1 + 62), "ЖК 16×7 сегментов", f_hs, "#5b6b7b")
text((DX1 + 24, DY1 + 86), "драйвер Holtek HT1621", f_hs, "#5b6b7b")
text((DX1 + 24, DY1 + 110), "3-проводной serial: CS / WR / DATA", f_hs, "#5b6b7b")
text((DX1 + 24, 640), "контакт 1 отмечен", f_small, "#5b6b7b")
text((DX1 + 24, 662), "квадратной площадкой", f_small, "#5b6b7b")

pins = [
    ("1", "VDD",  "#c0392b"),
    ("2", "VLCD", "#c0392b"),
    ("3", "VSS",  "#222222"),
    ("4", "DATA", "#1e824c"),
    ("5", "WR",   "#1e824c"),
    ("6", "CS",   "#1e824c"),
]
PIN_X = 470
ys = [350, 405, 460, 515, 570, 625]
for (num, name, col), y in zip(pins, ys):
    # контакт
    line([(PIN_X, y), (520, y)], fill=col, width=3)
    if num == "1":                     # квадратная площадка = маркер
        rect((PIN_X - 7, y - 7, PIN_X + 7, y + 7), fill=col, outline=col, width=1, r=2)
    else:
        dot((PIN_X, y), r=6, fill=col)
    text((PIN_X - 16, y - 13), num, f_pin, col, anchor="ra")
    text((PIN_X - 34, y - 13), name, f_pinb, col, anchor="ra")

# ---------- плата ----------
BX1, BY1, BX2, BY2 = 1180, 200, 1660, 690
rect((BX1, BY1, BX2, BY2), fill="#f7f9fc", outline="#2b4a6f", width=3, r=14)
text((BX1 + 24, BY1 + 20), "ESP32-C3 Super Mini", f_h, "#12263a")
text((BX1 + 24, BY1 + 62), "USB-C, 4 МБ flash, native USB", f_hs, "#5b6b7b")
text((BX1 + 24, BY1 + 86), "все GPIO выведены на гребёнки", f_hs, "#5b6b7b")

bpins = [
    ("3V3",   350, "#c0392b"),
    ("GND",   460, "#222222"),
    ("GPIO7", 515, "#1e824c"),
    ("GPIO6", 570, "#1e824c"),
    ("GPIO5", 625, "#1e824c"),
]
BX = 1180
for name, y, col in bpins:
    line([(1140, y), (BX, y)], fill=col, width=3)
    dot((BX, y), r=6, fill=col)
    text((BX + 16, y - 13), name, f_pinb, col, anchor="la")

# мини-таблица гребёнок платы
text((BX1 + 210, BY1 + 130), "гребёнки Super Mini:", f_small, "#5b6b7b")
text((BX1 + 210, BY1 + 156), "5V  G  3V3  4  3  2  1  0", f_small, "#12263a")
text((BX1 + 210, BY1 + 178), "5   6   7   8  9  10 20 21", f_small, "#12263a")
text((BX1 + 210, BY1 + 208), "USB-C — с торца у 5V/GND", f_small, "#5b6b7b")

# USB-C разъём
rect((1385, 650, 1455, 682), fill="#d6dde5", outline="#7b8a99", width=2, r=6)
text((1420, 666), "USB-C", f_small, "#42505e", anchor="mm")

# ---------- провода ----------
# питание
line([(520, 350), (1140, 350)], fill="#c0392b", width=4)
line([(520, 405), (800, 405), (800, 350)], fill="#c0392b", width=4)
dot((800, 350), r=7, fill="#c0392b")
text((640, 322), "3.3 В", f_wire, "#c0392b")
text((620, 372), "VLCD → 3V3", f_wire, "#c0392b")

# земля
line([(520, 460), (1140, 460)], fill="#222222", width=4)
text((640, 432), "общий GND", f_wire, "#222222")

# сигналы с резисторами 220 Ом
def sig(y, label):
    line([(520, y), (830, y)], fill="#1e824c", width=4)
    rect((830, y - 14, 900, y + 14), fill="white", outline="#1e824c", width=2, r=4)
    text((865, y - 13), "220Ω", f_small, "#1e824c", anchor="ma")
    line([(900, y), (1140, y)], fill="#1e824c", width=4)
    text((1000, y - 34), label, f_wire, "#1e824c")

sig(515, "DATA → GPIO7")
sig(570, "WR → GPIO6")
sig(625, "CS → GPIO5")

# ---------- легенда ----------
LX, LY = 80, 715
rect((LX, LY, LX + 780, LY + 46), fill="#ffffff", outline="#c9d2dc", width=2, r=8)
line([(LX + 20, LY + 23), (LX + 70, LY + 23)], fill="#c0392b", width=4)
text((LX + 82, LY + 12), "питание", f_small, "#37414c")
line([(LX + 190, LY + 23), (LX + 240, LY + 23)], fill="#222222", width=4)
text((LX + 252, LY + 12), "GND", f_small, "#37414c")
line([(LX + 330, LY + 23), (LX + 380, LY + 23)], fill="#1e824c", width=4)
text((LX + 392, LY + 12), "сигналы (через 220 Ω)", f_small, "#37414c")

# ---------- примечания ----------
def wrap(s, f, maxw):
    words, lines, cur = s.split(), [], ""
    for w in words:
        t = (cur + " " + w).strip()
        if d.textlength(t, font=f) / S <= maxw:
            cur = t
        else:
            if cur:
                lines.append(cur)
            cur = w
    if cur:
        lines.append(cur)
    return lines

def bullets(x, y, items, maxw, f=f_note, line_gap=25, item_gap=8):
    cy = y
    for s in items:
        text((x, cy), "•", f_noteh, "#2b4a6f")
        for ln in wrap(s, f, maxw):
            text((x + 22, cy), ln, f, "#37414c")
            cy += line_gap
        cy += item_gap

text((80, 800), "Подключение", f_noteh, "#12263a")
bullets(80, 832, [
    "Питание модуля — только 3.3 В: HT1621 допускает 2.4–5.2 В, но стекло рассчитано на 3 В.",
    "VLCD — контраст: при «тенях» на выключенных сегментах добавить резистор 10–47 кОм между 3V3 и VLCD.",
    "220 Ом в линиях DATA/WR/CS — защита при первых включениях, потом можно перемычками.",
    "GND платы и модуля обязательно общий.",
    "0.1 мкФ между 3V3 и GND рядом с модулем — по желанию.",
], maxw=760)

text((960, 800), "Ресурсы и режимы", f_noteh, "#12263a")
bullets(960, 832, [
    "Занятые здесь: GPIO5 (CS), GPIO6 (WR), GPIO7 (DATA) — меняются в #define.",
    "Свободные GPIO под кнопки и датчики: 0, 1, 3, 4, 10.",
    "Не занимать: 2, 8, 9 (strapping + LED), 18/19 (USB), 20/21 (UART0).",
    "Сон ЖК командой SYS DIS — 1–2 мкА, ОЗУ сохраняется.",
    "Полное отключение ключом P-MOSFET — 0 мкА, но нужен повторный init.",
], maxw=700)

# ---------- нижняя строка ----------
rect((80, 1090, 1720, 1195), fill="#eef3f9", outline="#c9d2dc", width=2, r=12)
text((100, 1106), "Порядок контактов разъёма модуля:  1 VDD (квадратная площадка) · 2 VLCD · 3 VSS · 4 DATA · 5 WR · 6 CS", f_note, "#12263a")
text((100, 1146), "Драйвер HT1621: запись 4-битными словами (32 адреса × 4 бита = 128 сегментов), адрес ++ каждые 4 бита", f_note, "#37414c")

# ---------- сохранение ----------
img = img.resize((W, H), Image.LANCZOS)
os.makedirs(os.path.dirname(OUT), exist_ok=True)
img.save(OUT, "PNG", optimize=True)
print("saved", OUT, img.size)
