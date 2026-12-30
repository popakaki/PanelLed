# PanelLed — Q4-ECO 80×40 HUB75 panel + ESP32 / MC1368C LCD

Рабочие материалы по LED-панели **Qiangli Q4-ECO 80×40 (P4, HUB75E, 1/10 scan)** на ESP32 DevKit (ESP-32D) и ЖК-индикатору MC1368C (HT1621) на ESP32-C3.

## Структура

| Папка / файл | Что это |
|---|---|
| `PanelEsp32/` | **Рабочая прошивка LED-панели** на ESP32 DevKit (ESP-32D): проверенная конфигурация 80×40 4-scan, текст PANEL/TEST, режимы по Serial |
| `PanelC3/` | Ранний bit-bang эксперимент для ESP32-C3 (неактуально, панель 80×40 работает через `PanelEsp32`) |
| `MC1368C_ESP32C3/` | Проект ЖК MC1368C (HT1621): Arduino-скетч, MicroPython, эмулятор шины, схема |
| `WifiTest/` | Проверка точки доступа ESP32-C3 |
| `Q4-ECO_wiring.png` | Фото разъёмов панели Q4-ECO (IN/OUT/питание/таблица) |
| `novastar.pdf` | Каталог NovaStar (справочный материал) |

## Панель Q4-ECO 80×40 — проверенная конфигурация

Панель на самом деле **80×40, 1/10 scan (4-scan)**, а не 1/20:
4 физические строки на адрес (`k, k+10, k+20, k+30`), адресные линии A–D (10 значений), E не используется; 160-битная цепочка на RGB-полосу, переплетение двух подстрок с шагом 4 столбца.

```cpp
using PanelScan = FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>;
using VirtualDisplay = VirtualMatrixPanel_T<CHAIN_NONE, PanelScan>;
auto mxconfig = VirtualDisplay::makeDMAConfig(80, 40, 1, 1, _pins);
mxconfig.clkphase = false;   // line_decoder по умолчанию (TYPE138)
```

Библиотека: `mrfaptastic/ESP32 HUB75 LED MATRIX PANEL DMA Display` (проверено на 3.1.3) + `Adafruit GFX Library`. Требуется `-std=gnu++17` в `platformio.ini`.

### Распиновка ESP-32D (DOIT DevKit V1, 30 pin) → HUB75E IN

| Пин панели | Сигнал | ESP-32D |
|---|---|---|
| 1 | R1 | D25 (GPIO25) |
| 2 | G1 | D26 (GPIO26) |
| 3 | B1 | D27 (GPIO27) |
| 4 | GND | GND |
| 5 | R2 | D14 (GPIO14) |
| 6 | G2 | D12 (GPIO12) |
| 7 | B2 | D13 (GPIO13) |
| 8 | E | D32 (GPIO32) — в 1/10 режиме не используется, держится LOW |
| 9 | A | D23 (GPIO23) |
| 10 | B | D19 (GPIO19) |
| 11 | C | D5 (GPIO5) |
| 12 | D | D17 (GPIO17) |
| 13 | CLK | D16 (GPIO16) |
| 14 | LAT | D4 (GPIO4) |
| 15 | OE | D15 (GPIO15) |
| 16 | GND | GND |

Питание панели — отдельные **+5 В** на 4-контактный разъём (VCC VCC / GND GND), общий GND с ESP32. ESP32 питается от USB.

### Команды в мониторе (115200)

`0` текст PANEL/TEST, `1` всё белое, `2` R/G/B по очереди, `3` цветные полосы, `4` квадранты, `a` автосмена, `h` справка.

### Сборка и прошивка

```bash
python -m platformio run -d PanelEsp32 -t upload --upload-port COMx
```

На некоторых платах ESP-32D автосброс не заходит в загрузчик — тогда зажать BOOT, коротко нажать EN, отпустить BOOT и прошить с `--before no_reset` (esptool).

## MC1368C (ESP32-C3)

См. [`MC1368C_ESP32C3/README.md`](MC1368C_ESP32C3/README.md): распиновка, драйвер HT1621, Wi-Fi AP + веб-страница, MicroPython-порт, эмулятор протокола.
