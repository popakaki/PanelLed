"""MC1368C + ESP32-C3 Super Mini: быстрый старт в MicroPython.

1) Прошить MicroPython для ESP32-C3.
2) Скопировать mc1368c.py и main.py на плату (Thonny / mpremote).
3) Питание дисплея — только 3.3 В.

Порядок: все сегменты -> очистка -> надпись -> значки -> мигание -> скан.
"""

import time
from mc1368c import HT1621

disp = HT1621(cs=5, wr=6, data=7)

print("1) все сегменты (экран должен потемнеть целиком)")
disp.all_on()
time.sleep(2)

print("2) очистка")
disp.clear()
time.sleep(1)

print("3) надпись 0123456789ABCDEF")
disp.text("0123456789ABCDEF")
time.sleep(2)

print("4) все значки")
disp.icons(True)
time.sleep(2)

print("5) мигание")
for _ in range(3):
    disp.all_on()
    time.sleep(0.3)
    disp.clear()
    time.sleep(0.3)

print("6) скан 128 сегментов — записывай SEG/COM")
disp.scan()
print("Готово")
