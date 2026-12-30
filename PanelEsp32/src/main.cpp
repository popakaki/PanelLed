/* Q4-ECO 80x40 (1/10 scan, 4-scan) на ESP32 DevKit / ESP-32D.
 *
 * Проверенная конфигурация панели (подобрана Pixel_Mapping_Test по документации
 * библиотеки ESP32-HUB75-MatrixPanel-I2S-DMA):
 *   - 80x40 пикселей, 1/10 scan (4 физические строки на адрес: k, k+10, k+20, k+30)
 *   - адресные линии A-D (10 адресов), E не используется
 *   - 160-битная цепочка на RGB-полосу, переплетение двух подстрок с шагом 4 столбца
 *   - маппинг: FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>
 *   - line_decoder = TYPE138 (по умолчанию), clkphase = false
 *
 * Пины ESP-32D (DOIT DevKit V1, 30 pin, USB слева):
 *   R1=25 G1=26 B1=27  R2=14 G2=12 B2=13
 *   A=23 B=19 C=5 D=17 E=32 (E не используется, держится низким)
 *   LAT=4 OE=15 CLK=16
 *
 * Питание панели: отдельные +5 В (VCC/GND), общий GND с ESP32.
 *
 * Serial 115200:
 *   0 — текст PANEL / TEST
 *   1 — всё белое
 *   2 — красный / зелёный / синий по очереди (2 с)
 *   3 — 4 полосы: R x0, G x20, B x40, W x60
 *   4 — квадранты: R|G / B|W
 *   a — автосмена режимов вкл/выкл, h — справка
 */
#include <Arduino.h>
#include <ESP32-HUB75-VirtualMatrixPanel_T.hpp>

#define PANEL_RES_X 80
#define PANEL_RES_Y 40

using PanelScan = FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>;
using VirtualDisplay = VirtualMatrixPanel_T<CHAIN_NONE, PanelScan>;

static MatrixPanel_I2S_DMA *dma_display = nullptr;
static VirtualDisplay *panel = nullptr;

static uint8_t g_mode = 0;
static bool g_auto = false;
static uint32_t g_modeT = 0, g_subT = 0;
static uint8_t g_sub = 0;

static void help_serial()
{
    Serial.println(F("--- Q4-ECO 80x40 diag ---"));
    Serial.println(F("0 текст, 1 белое, 2 R/G/B, 3 полосы, 4 квадранты"));
    Serial.println(F("a автосмена вкл/выкл, h справка"));
}

static void set_mode(uint8_t m)
{
    g_mode = m; g_modeT = millis(); g_subT = millis(); g_sub = 0;
    panel->fillScreen(0);
    switch (m) {
        case 0: {
            Serial.println(F("mode 0: TEXT PANEL/TEST"));
            panel->setTextSize(2);
            panel->setTextColor(panel->color565(255, 255, 255));
            panel->setCursor(10, 6);
            panel->print(F("PANEL"));
            panel->setTextColor(panel->color565(0, 200, 255));
            panel->setCursor(16, 24);
            panel->print(F("TEST"));
            break;
        }
        case 1:
            Serial.println(F("mode 1: ALL WHITE"));
            panel->fillScreen(panel->color565(255, 255, 255));
            break;
        case 2:
            Serial.println(F("mode 2: R/G/B"));
            panel->fillScreen(panel->color565(255, 0, 0));
            break;
        case 3:
            Serial.println(F("mode 3: VERTICAL BARS R x0,G x20,B x40,W x60"));
            panel->fillRect(0,  0, 4, PANEL_RES_Y, panel->color565(255, 0, 0));
            panel->fillRect(20, 0, 4, PANEL_RES_Y, panel->color565(0, 255, 0));
            panel->fillRect(40, 0, 4, PANEL_RES_Y, panel->color565(0, 0, 255));
            panel->fillRect(60, 0, 4, PANEL_RES_Y, panel->color565(255, 255, 255));
            break;
        case 4: {
            Serial.println(F("mode 4: QUADRANTS R|G / B|W"));
            int hw = PANEL_RES_X / 2, hh = PANEL_RES_Y / 2;
            panel->fillRect(0,  0,  hw, hh, panel->color565(255, 0, 0));
            panel->fillRect(hw, 0,  hw, hh, panel->color565(0, 255, 0));
            panel->fillRect(0,  hh, hw, hh, panel->color565(0, 0, 255));
            panel->fillRect(hw, hh, hw, hh, panel->color565(255, 255, 255));
            break;
        }
        default: return;
    }
}

void setup()
{
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println(F("=== Q4-ECO 80x40 4-scan (base=4, SWAP) ==="));

    HUB75_I2S_CFG::i2s_pins _pins = {25, 26, 27, 14, 12, 13, 23, 19, 5, 17, 32, 4, 15, 16};
    auto mxconfig = VirtualDisplay::makeDMAConfig(PANEL_RES_X, PANEL_RES_Y, 1, 1, _pins);
    mxconfig.clkphase = false;

    dma_display = new MatrixPanel_I2S_DMA(mxconfig);
    if (!dma_display->begin()) {
        Serial.println(F("ERROR: display->begin() failed"));
        while (true) delay(1000);
    }
    dma_display->setBrightness8(96);
    dma_display->clearScreen();
    panel = new VirtualDisplay(*dma_display, mxconfig);

    help_serial();
    set_mode(0);
}

void loop()
{
    while (Serial.available()) {
        int c = Serial.read();
        if (c >= '0' && c <= '4') { g_auto = false; set_mode((uint8_t)(c - '0')); }
        else if (c == 'a' || c == 'A') {
            g_auto = !g_auto; Serial.printf("auto=%d\n", g_auto ? 1 : 0); g_modeT = millis();
        } else if (c == 'h' || c == 'H') help_serial();
    }

    if (g_mode == 2) {
        if ((uint32_t)(millis() - g_subT) > 2000) {
            g_subT = millis(); g_sub = (uint8_t)((g_sub + 1) % 3);
            if (g_sub == 0)      { panel->fillScreen(panel->color565(255, 0, 0)); Serial.println(F("RED")); }
            else if (g_sub == 1) { panel->fillScreen(panel->color565(0, 255, 0)); Serial.println(F("GREEN")); }
            else                 { panel->fillScreen(panel->color565(0, 0, 255)); Serial.println(F("BLUE")); }
        }
    }

    if (g_auto && (uint32_t)(millis() - g_modeT) > 8000) {
        set_mode((uint8_t)((g_mode + 1) % 5));
    }
}
