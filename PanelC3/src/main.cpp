/* Диагностика HUB75E: Q4-ECO P4 320x160 мм, 80x40 px, 1/20 scan.
 * ESP32-C3 Super Mini (USB CDC Serial 115200).
 *
 * Пины (совпадают с распиновкой панели):
 *   R1=0 G1=1 B1=2 R2=3 G2=4 B2=5
 *   A=6 B=7 C=8 D=10 E=20
 *   CLK=21 LAT=9 (BOOT, через 1к) OE=GND
 *
 * Режимы (в мониторе порта 115200):
 *   0 — текст PANEL / TEST, полная яркость, штатная развёртка
 *   1 — сплошное белое поле (яркость 32)
 *   2 — СТАТИЧЕСКИЙ тест: 4 белых столбца, без развёртки, 100% яркость,
 *       адрес строки меняется раз в 0.5 с (0..19). Самый надёжный тест железа.
 *   3 — красный / зелёный / синий по очереди (по 2 с)
 * Режимы сами меняются каждые 8 с; '0'..'3' — выбрать вручную, 'h' — справка.
 * При старте встроенный светодиод (GPIO8) мигает 3 раза — плата жива.
 */
#include <Arduino.h>
#include "soc/gpio_reg.h"
#include "soc/soc.h"

#define W 80
#define H 40

static const int P_R1=0,P_G1=1,P_B1=2,P_R2=3,P_G2=4,P_B2=5;
static const int P_A=6,P_B=7,P_C=8,P_D=10,P_E=20;
static const int P_CLK=21,P_LAT=9;

static uint32_t m_data[6], m_addr[5], m_clk, m_lat;

static uint8_t fb[H][W][3];            /* 0..63 на канал */
static uint8_t planes[6][20][W];       /* 6 бит BCM, 20 сканов, 80 пикселей */

static const uint8_t f_P[5]={0x7F,0x09,0x09,0x09,0x06};
static const uint8_t f_A[5]={0x7C,0x12,0x11,0x12,0x7C};
static const uint8_t f_N[5]={0x7F,0x02,0x04,0x08,0x7F};
static const uint8_t f_E[5]={0x7F,0x49,0x49,0x49,0x41};
static const uint8_t f_L[5]={0x7F,0x40,0x40,0x40,0x40};
static const uint8_t f_T[5]={0x01,0x01,0x7F,0x01,0x01};
static const uint8_t f_S[5]={0x46,0x49,0x49,0x49,0x31};

static const uint8_t *font_for(char c)
{
    switch (c) {
        case 'P': return f_P; case 'A': return f_A; case 'N': return f_N;
        case 'E': return f_E; case 'L': return f_L; case 'T': return f_T;
        case 'S': return f_S; default: return NULL;
    }
}

static void fill_rect(int x0, int y0, int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    for (int y = y0; y < y0 + h && y < H; y++) {
        if (y < 0) continue;
        for (int x = x0; x < x0 + w && x < W; x++) {
            if (x < 0) continue;
            fb[y][x][0] = r; fb[y][x][1] = g; fb[y][x][2] = b;
        }
    }
}

static void draw_text(int x, int y, int scale, const char *s,
                      uint8_t r, uint8_t g, uint8_t b)
{
    for (; *s; s++, x += 6 * scale) {
        const uint8_t *f = font_for(*s);
        if (!f) continue;
        for (int c = 0; c < 5; c++) {
            uint8_t col = f[c];
            for (int row = 0; row < 7; row++) {
                if (col & (1u << row)) {
                    fill_rect(x + c * scale, y + row * scale, scale, scale, r, g, b);
                }
            }
        }
    }
}

static void build_planes(void)
{
    for (int b = 0; b < 6; b++) {
        for (int s = 0; s < 20; s++) {
            for (int x = 0; x < W; x++) {
                uint8_t v = 0;
                int y1 = s, y2 = s + 20;
                if ((fb[y1][x][0] >> b) & 1) v |= 1u << 0;
                if ((fb[y1][x][1] >> b) & 1) v |= 1u << 1;
                if ((fb[y1][x][2] >> b) & 1) v |= 1u << 2;
                if ((fb[y2][x][0] >> b) & 1) v |= 1u << 3;
                if ((fb[y2][x][1] >> b) & 1) v |= 1u << 4;
                if ((fb[y2][x][2] >> b) & 1) v |= 1u << 5;
                planes[b][s][x] = v;
            }
        }
    }
}

/* ~1.5-2 МГц CLK: 16 NOP на полупериод (100 нс) + накладные расходы.
 * Импульс LAT ~200 нс. */
static inline void hold(void)
{
    __asm__ volatile("nop;nop;nop;nop;nop;nop;nop;nop;"
                     "nop;nop;nop;nop;nop;nop;nop;nop;");
}

static inline void shift_line(const uint8_t *line)
{
    for (int x = 0; x < W; x++) {
        uint8_t v = line[x];
        uint32_t set = 0, clr = 0;
        for (int k = 0; k < 6; k++) {
            if (v & (1u << k)) set |= m_data[k]; else clr |= m_data[k];
        }
        REG_WRITE(GPIO_OUT_W1TS_REG, set);
        REG_WRITE(GPIO_OUT_W1TC_REG, clr);
        hold();
        REG_WRITE(GPIO_OUT_W1TS_REG, m_clk);
        hold();
        REG_WRITE(GPIO_OUT_W1TC_REG, m_clk);
    }
    hold();
    REG_WRITE(GPIO_OUT_W1TS_REG, m_lat);
    hold();
    hold();
    REG_WRITE(GPIO_OUT_W1TC_REG, m_lat);
}

static void set_row_addr(uint8_t s);

static void refresh(void)
{
    for (int b = 0; b < 6; b++) {
        /* BCM: 5,10,20,40,80,160 мкс. Сумма 315 мкс на пиксель за кадр,
         * кадр ~8-10 мс -> ~3% скважность при максимуме 5% для 1/20 scan. */
        uint32_t dwell = 5u << b;
        for (int s = 0; s < 20; s++) {
            /* ВАЖНО: сначала сдвигаем и защёлкиваем данные строки, и только
             * потом переключаем адрес. OE притянут к GND, поэтому во время
             * сдвига на панели остаётся предыдущая строка — так нет «шлейфа»
             * от новой строки на старом адресе. */
            shift_line(planes[b][s]);
            set_row_addr((uint8_t)s);
            delayMicroseconds(dwell);
        }
    }
}

/* -------- режимы -------- */
static uint8_t  g_mode = 0;
static uint32_t g_modeT = 0;
static uint32_t g_subT = 0;
static uint8_t  g_sub = 0;
static uint8_t  g_row = 0;
static bool     g_auto = true;

static void set_row_addr(uint8_t s)
{
    uint32_t aset = 0, aclr = 0;
    for (int k = 0; k < 5; k++) {
        if (s & (1 << k)) aset |= m_addr[k]; else aclr |= m_addr[k];
    }
    REG_WRITE(GPIO_OUT_W1TS_REG, aset);
    REG_WRITE(GPIO_OUT_W1TC_REG, aclr);
}

/* Статический тест: 4 белых столбца (без развёртки, 100% скважность).
 * 4 столбца x 2 строки = 8 пикселей — безопасно по току, но очень ярко. */
static void static_prepare(void)
{
    /* Сначала погасим все данные и защёлкнем нули */
    REG_WRITE(GPIO_OUT_W1TC_REG, m_data[0]|m_data[1]|m_data[2]|
                                m_data[3]|m_data[4]|m_data[5]);
    for (int x = 0; x < W; x++) {
        REG_WRITE(GPIO_OUT_W1TS_REG, m_clk);
        delayMicroseconds(2);
        REG_WRITE(GPIO_OUT_W1TC_REG, m_clk);
        delayMicroseconds(2);
    }
    /* Теперь 4 единицы (все 6 линий RGB = 1) и 76 нулей */
    uint32_t all = m_data[0]|m_data[1]|m_data[2]|m_data[3]|m_data[4]|m_data[5];
    for (int x = 0; x < W; x++) {
        if (x < 4) REG_WRITE(GPIO_OUT_W1TS_REG, all);
        else       REG_WRITE(GPIO_OUT_W1TC_REG, all);
        REG_WRITE(GPIO_OUT_W1TS_REG, m_clk);
        delayMicroseconds(2);
        REG_WRITE(GPIO_OUT_W1TC_REG, m_clk);
        delayMicroseconds(2);
    }
    REG_WRITE(GPIO_OUT_W1TS_REG, m_lat);
    delayMicroseconds(5);
    REG_WRITE(GPIO_OUT_W1TC_REG, m_lat);
    set_row_addr(0);
}

static void set_mode(uint8_t m)
{
    g_mode = m;
    g_modeT = millis();
    g_subT = millis();
    g_sub = 0;
    g_row = 0;
    memset(fb, 0, sizeof(fb));
    switch (m) {
        case 0:
            Serial.println(F("mode 0: TEXT PANEL/TEST"));
            draw_text(10, 6, 2, "PANEL", 63, 63, 63);
            draw_text(10, 24, 2, "TEST", 0, 56, 63);
            build_planes();
            break;
        case 1:
            Serial.println(F("mode 1: ALL WHITE (32)"));
            fill_rect(0, 0, W, H, 32, 32, 32);
            build_planes();
            break;
        case 2:
            Serial.println(F("mode 2: STATIC 4-col bar, address 0..19"));
            static_prepare();
            break;
        case 3:
            Serial.println(F("mode 3: R/G/B"));
            fill_rect(0, 0, W, H, 63, 0, 0);
            build_planes();
            break;
        default:
            return;
    }
}

static void help_serial(void)
{
    Serial.println(F("--- PanelC3 diag ---"));
    Serial.println(F("0 текст, 1 белое, 2 статический столбец, 3 R/G/B"));
    Serial.println(F("a автосмена вкл/выкл, h справка"));
}

void setup(void)
{
    Serial.begin(115200);

    /* Мигание встроенным LED (GPIO8, активный низкий) — плата запустилась */
    pinMode(8, OUTPUT);
    for (int i = 0; i < 3; i++) {
        digitalWrite(8, LOW);  delay(120);
        digitalWrite(8, HIGH); delay(180);
    }
    digitalWrite(8, HIGH);

    const int pins[13] = {P_R1,P_G1,P_B1,P_R2,P_G2,P_B2,P_A,P_B,P_C,P_D,P_E,P_CLK,P_LAT};
    for (int i = 0; i < 13; i++) {
        pinMode(pins[i], OUTPUT);
        digitalWrite(pins[i], LOW);
    }
    m_data[0]=1UL<<P_R1; m_data[1]=1UL<<P_G1; m_data[2]=1UL<<P_B1;
    m_data[3]=1UL<<P_R2; m_data[4]=1UL<<P_G2; m_data[5]=1UL<<P_B2;
    m_addr[0]=1UL<<P_A; m_addr[1]=1UL<<P_B; m_addr[2]=1UL<<P_C;
    m_addr[3]=1UL<<P_D; m_addr[4]=1UL<<P_E;
    m_clk=1UL<<P_CLK; m_lat=1UL<<P_LAT;

    delay(1500);   /* USB CDC перечисляется */
    Serial.println();
    Serial.println(F("=== PanelC3 HUB75 diag 80x40 1/20, ESP32-C3 Super Mini ==="));
    Serial.printf("pins: R1=%d G1=%d B1=%d R2=%d G2=%d B2=%d A=%d B=%d C=%d D=%d E=%d CLK=%d LAT=%d OE=GND\n",
                  P_R1,P_G1,P_B1,P_R2,P_G2,P_B2,P_A,P_B,P_C,P_D,P_E,P_CLK,P_LAT);
    help_serial();
    set_mode(0);
}

void loop(void)
{
    /* ручные команды */
    while (Serial.available()) {
        int c = Serial.read();
        if (c >= '0' && c <= '3') { g_auto = false; set_mode((uint8_t)(c - '0')); }
        else if (c == 'a' || c == 'A') { g_auto = !g_auto; Serial.printf("auto=%d\n", g_auto ? 1 : 0); g_modeT = millis(); }
        else if (c == 'h' || c == 'H') help_serial();
    }

    if (g_mode == 2) {
        /* Статический столбец: раз в 500 мс переключаем строку 0..19 */
        if ((uint32_t)(millis() - g_subT) > 500) {
            g_subT = millis();
            set_row_addr(g_row);
            Serial.printf("static row %u\n", (unsigned)g_row);
            g_row = (uint8_t)((g_row + 1) % 20);
        }
        if (g_auto && (uint32_t)(millis() - g_modeT) > 12000) {
            set_mode(3);
        }
        /* в этом режиме refresh() не вызываем: линии статичны */
    } else if (g_mode == 3) {
        /* R -> G -> B каждые 2 с */
        if ((uint32_t)(millis() - g_subT) > 2000) {
            g_subT = millis();
            g_sub = (uint8_t)((g_sub + 1) % 3);
            memset(fb, 0, sizeof(fb));
            if (g_sub == 0) { fill_rect(0, 0, W, H, 63, 0, 0); Serial.println(F("RED")); }
            if (g_sub == 1) { fill_rect(0, 0, W, H, 0, 63, 0); Serial.println(F("GREEN")); }
            if (g_sub == 2) { fill_rect(0, 0, W, H, 0, 0, 63); Serial.println(F("BLUE")); }
            build_planes();
        }
        if (g_auto && (uint32_t)(millis() - g_modeT) > 8000) {
            set_mode(0);
        }
        refresh();
    } else {
        /* автосмена режимов каждые 8 с */
        if (g_auto && (uint32_t)(millis() - g_modeT) > 8000) {
            set_mode((uint8_t)((g_mode + 1) % 4));
        }
        refresh();
    }
}
