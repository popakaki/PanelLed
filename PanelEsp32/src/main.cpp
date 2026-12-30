/* Проверка ДВУХ панелей Q4-ECO 80x40 по цепочке = 160x40 (1/10 scan, 4-scan).
 *
 * Проверенная раскладка одной панели:
 *   FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>, clkphase = false, line_decoder TYPE138.
 * Две панели по горизонтали: VirtualDisplay::makeDMAConfig(80, 40, 1, 2, _pins)
 * (DMA 320x20, chain=2), виртуальный экран 160x40.
 *
 * Пины ESP-32D (DOIT DevKit V1, 30 pin):
 *   R1=25 G1=26 B1=27  R2=14 G2=12 B2=13
 *   A=23 B=19 C=5 D=17 E=32
 *   LAT=4 OE=15 CLK=16
 *
 * Serial 115200:
 *   0 — текст PANEL/TEST + рамка по краю всего 160x40
 *   1 — всё белое
 *   2 — R/G/B по очереди (2 с)
 *   3 — рамка + диагонали + линия стыка x=80
 *   4 — 4 квадранта на 160x40 (R|G / B|W)
 *   a — автосмена, h — справка
 */
#include <Arduino.h>
#include <ESP32-HUB75-VirtualMatrixPanel_T.hpp>

#define PANEL_RES_X 80
#define PANEL_RES_Y 40
#define CHAIN_COLS  2
#define W (PANEL_RES_X * CHAIN_COLS)
#define H PANEL_RES_Y

using PanelScan = FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>;
using VirtualDisplay = VirtualMatrixPanel_T<CHAIN_NONE, PanelScan>;

static MatrixPanel_I2S_DMA *dma_display = nullptr;
static VirtualDisplay *panel = nullptr;

static uint8_t g_mode = 0;
static bool g_auto = true;
static uint32_t g_modeT = 0, g_subT = 0;
static uint8_t g_sub = 0;

static uint8_t g_brightness = 40;

static void help_serial()
{
    Serial.println(F("--- Q4-ECO 2x(80x40)=160x40 test ---"));
    Serial.println(F("0 текст+рамка, 1 белое, 2 R/G/B, 3 диагонали+стык, 4 квадранты"));
    Serial.println(F("b <0..255> яркость, + / - шаг +/-8, a автосмена, h справка"));
}

static void draw_border(uint16_t col)
{
    panel->drawRect(0, 0, W, H, col);
}

static void set_mode(uint8_t m)
{
    g_mode = m; g_modeT = millis(); g_subT = millis(); g_sub = 0;
    panel->fillScreen(0);
    switch (m) {
        case 0: {
            Serial.println(F("mode 0: TEXT PANEL/TEST + border (160x40)"));
            panel->setTextSize(2);
            panel->setTextColor(panel->color565(255, 255, 255));
            panel->setCursor((W - 60) / 2, 6);   /* PANEL width 60 */
            panel->print(F("PANEL"));
            panel->setTextColor(panel->color565(0, 200, 255));
            panel->setCursor((W - 48) / 2, 24);  /* TEST width 48 */
            panel->print(F("TEST"));
            draw_border(panel->color565(0, 90, 140));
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
            Serial.println(F("mode 3: BORDER + DIAGONALS + SEAM x=80"));
            draw_border(panel->color565(255, 255, 255));
            panel->drawLine(0, 0, W - 1, H - 1, panel->color565(255, 160, 0));
            panel->drawLine(0, H - 1, W - 1, 0, panel->color565(0, 200, 255));
            panel->fillRect(79, 0, 2, H, panel->color565(255, 0, 0)); /* стык панелей */
            break;
        case 4: {
            Serial.println(F("mode 4: QUADRANTS 160x40 R|G / B|W"));
            int hw = W / 2, hh = H / 2;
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
    Serial.println(F("=== Q4-ECO 2x 80x40 = 160x40 test (base=4, SWAP, chain=2) ==="));

    HUB75_I2S_CFG::i2s_pins _pins = {25, 26, 27, 14, 12, 13, 23, 19, 5, 17, 32, 4, 15, 16};
    auto mxconfig = VirtualDisplay::makeDMAConfig(PANEL_RES_X, PANEL_RES_Y, 1, CHAIN_COLS, _pins);
    mxconfig.clkphase = false;

    Serial.printf("DMA config: width=%u height=%u chain=%u\n",
                  (unsigned)mxconfig.mx_width, (unsigned)mxconfig.mx_height, (unsigned)mxconfig.chain_length);

    dma_display = new MatrixPanel_I2S_DMA(mxconfig);
    if (!dma_display->begin()) {
        Serial.println(F("ERROR: display->begin() failed"));
        while (true) delay(1000);
    }
    dma_display->setBrightness8(g_brightness);
    dma_display->clearScreen();
    panel = new VirtualDisplay(*dma_display, mxconfig);

    help_serial();
    set_mode(0);
}

void loop()
{
    static char cmd[48];
    static uint8_t len = 0;
    while (Serial.available()) {
        int c = Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            cmd[len] = 0; len = 0;
            if (!cmd[0]) continue;
            if (cmd[0] == 'b' || cmd[0] == 'B') {
                int v = atoi(cmd + 1);
                if (v < 0) v = 0; if (v > 255) v = 255;
                g_brightness = (uint8_t)v;
                dma_display->setBrightness8(g_brightness);
                Serial.printf("brightness=%u\n", (unsigned)g_brightness);
            } else if (cmd[0] == '+' || cmd[0] == '-') {
                int v = (int)g_brightness + (cmd[0] == '+' ? 8 : -8);
                if (v < 0) v = 0; if (v > 255) v = 255;
                g_brightness = (uint8_t)v;
                dma_display->setBrightness8(g_brightness);
                Serial.printf("brightness=%u\n", (unsigned)g_brightness);
            } else if (cmd[0] >= '0' && cmd[0] <= '4') {
                g_auto = false; set_mode((uint8_t)(cmd[0] - '0'));
            } else if (cmd[0] == 'a' || cmd[0] == 'A') {
                g_auto = !g_auto; Serial.printf("auto=%d\n", g_auto ? 1 : 0); g_modeT = millis();
            } else if (cmd[0] == 'h' || cmd[0] == 'H') help_serial();
            continue;
        }
        if (len < sizeof(cmd) - 1) cmd[len++] = (char)c;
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
