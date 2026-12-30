/* Q4-ECO 2x(80x40) = 160x40: часы + погода (NTP + Open-Meteo) на ESP32 DevKit (ESP-32D).
 *
 * Панель: 2 шт. 80x40 в цепочке (OUT первой -> IN второй), 160x40.
 * Раскладка: FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>, clkphase=false,
 *            line_decoder TYPE138, chain=2 (DMA 320x20).
 *
 * Интерфейс 160x40:
 *   Слева сверху:  ЧЧ:ММ крупными 7-сегментными цифрами 14x28, двоеточие мигает.
 *   Слева снизу:   день недели (ПН..ВС) + дата ДД.ММ.
 *   Справа сверху: пиктограмма погоды 14x14 + температура крупно (размер 2),
 *                  плюс — оранжевый, минус — голубой.
 *   Справа снизу:  влажность (голубой) и ветер M/S (зелёный) одновременно.
 *
 * Настройки Wi-Fi/координат/пояса/яркости — в src/config.h (см. config.example.h).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include <math.h>
#include <ESP32-HUB75-VirtualMatrixPanel_T.hpp>
#include "config.h"

#define PANEL_RES_X 80
#define PANEL_RES_Y 40
#define CHAIN_COLS  2
#define W (PANEL_RES_X * CHAIN_COLS)
#define H PANEL_RES_Y

using PanelScan      = FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>;
using VirtualDisplay = VirtualMatrixPanel_T<CHAIN_NONE, PanelScan>;

static MatrixPanel_I2S_DMA *dma_display = nullptr;
static VirtualDisplay *panel = nullptr;

/* ---------------- Погода ---------------- */
enum IconKind : uint8_t { ICON_NONE, ICON_SUN, ICON_PARTLY, ICON_CLOUD, ICON_RAIN, ICON_SNOW, ICON_THUNDER, ICON_FOG };

struct WeatherData {
    bool  valid    = false;
    float temp     = 0.0f;
    int   humidity = 0;
    float windKmh  = 0.0f;
    int   code     = 0;
};

static WeatherData gWeather;
static uint32_t gWeatherTryMs = 0;
static bool     gNeedWeather = true;
static double   gLat = WEATHER_LAT;
static double   gLon = WEATHER_LON;

static IconKind iconFromCode(int code)
{
    if (code == 0) return ICON_SUN;
    if (code == 1 || code == 2) return ICON_PARTLY;
    if (code == 3) return ICON_CLOUD;
    if (code == 45 || code == 48) return ICON_FOG;
    if ((code >= 51 && code <= 57) || (code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return ICON_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return ICON_SNOW;
    if (code >= 95) return ICON_THUNDER;
    return ICON_CLOUD;
}

/* Автоопределение города по IP (без ключа). При ошибке остаются координаты из config.h. */
static void resolveLocation()
{
    if (WiFi.status() != WL_CONNECTED) return;
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(4000);
    if (!http.begin(client, "http://ip-api.com/json/?fields=lat,lon,city")) return;
    int code = http.GET();
    if (code == HTTP_CODE_OK) {
        JsonDocument doc;
        if (!deserializeJson(doc, http.getString())) {
            double la = doc["lat"] | 0.0;
            double lo = doc["lon"] | 0.0;
            if (fabs(la) > 0.01 && fabs(lo) > 0.01) {
                gLat = la; gLon = lo;
                Serial.printf("geo: %s, lat=%.4f lon=%.4f\n", (const char*)(doc["city"] | "?"), la, lo);
            }
        }
    } else {
        Serial.printf("geo HTTP error %d\n", code);
    }
    http.end();
}

static bool fetchWeather()
{
    if (WiFi.status() != WL_CONNECTED) return false;

    char url[256];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m",
             gLat, gLon);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(6000);
    if (!http.begin(client, url)) return false;

    bool ok = false;
    int status = http.GET();
    if (status == HTTP_CODE_OK) {
        String payload = http.getString();
        JsonDocument doc;
        DeserializationError err = deserializeJson(doc, payload);
        if (!err) {
            JsonObject cur = doc["current"];
            if (!cur.isNull()) {
                gWeather.temp     = cur["temperature_2m"] | 0.0f;
                gWeather.humidity = cur["relative_humidity_2m"] | 0;
                gWeather.windKmh  = cur["wind_speed_10m"] | 0.0f;
                gWeather.code     = cur["weather_code"] | 0;
                gWeather.valid    = true;
                ok = true;
            }
        }
        Serial.printf("weather HTTP %d: temp=%.1f hum=%d code=%d wind=%.1f\n",
                      status, (double)gWeather.temp, gWeather.humidity, gWeather.code, (double)gWeather.windKmh);
    } else {
        Serial.printf("weather HTTP error %d\n", status);
    }
    http.end();
    return ok;
}

/* ---------------- Цвета ---------------- */
static uint16_t COL_WHITE, COL_COLON, COL_TEMP_POS, COL_TEMP_NEG, COL_DATE, COL_HUM, COL_WIND;
static uint16_t COL_SUN, COL_CLOUD, COL_RAIN, COL_SNOW, COL_BOLT, COL_FOG;

static void initColors()
{
    COL_WHITE    = panel->color565(255, 255, 255);
    COL_COLON    = panel->color565(255, 170, 0);
    COL_TEMP_POS = panel->color565(255, 170, 0);
    COL_TEMP_NEG = panel->color565(90, 190, 255);
    COL_DATE     = panel->color565(150, 180, 210);
    COL_HUM      = panel->color565(0, 200, 255);
    COL_WIND     = panel->color565(120, 255, 120);
    COL_SUN      = panel->color565(255, 200, 0);
    COL_CLOUD    = panel->color565(180, 200, 220);
    COL_RAIN     = panel->color565(60, 150, 255);
    COL_SNOW     = panel->color565(255, 255, 255);
    COL_BOLT     = panel->color565(255, 220, 0);
    COL_FOG      = panel->color565(150, 165, 180);
}

/* ---------------- 7-сегментные цифры 14x28 ---------------- */
/* биты: a=0x01, b=0x02, c=0x04, d=0x08, e=0x10, f=0x20, g=0x40 */
static const uint8_t SEG7[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

static void drawDigit7(int x, int y, int digit, uint16_t col)
{
    if (digit < 0 || digit > 9) return;
    uint8_t s = SEG7[digit];
    if (s & 0x01) panel->fillRect(x + 3,  y + 0,  8, 4, col); /* a */
    if (s & 0x02) panel->fillRect(x + 10, y + 3,  4, 9, col); /* b */
    if (s & 0x04) panel->fillRect(x + 10, y + 15, 4, 10, col);/* c */
    if (s & 0x08) panel->fillRect(x + 3,  y + 24, 8, 4, col); /* d */
    if (s & 0x10) panel->fillRect(x + 0,  y + 15, 4, 10, col);/* e */
    if (s & 0x20) panel->fillRect(x + 0,  y + 3,  4, 9, col); /* f */
    if (s & 0x40) panel->fillRect(x + 3,  y + 12, 8, 4, col); /* g */
}

static void drawTime(int hour, int minute)
{
    panel->fillRect(0, 0, 104, 30, 0);
    drawDigit7(16, 1, hour / 10, COL_WHITE);
    drawDigit7(32, 1, hour % 10, COL_WHITE);
    drawDigit7(58, 1, minute / 10, COL_WHITE);
    drawDigit7(74, 1, minute % 10, COL_WHITE);
}

static void drawColon(bool on)
{
    uint16_t col = on ? COL_COLON : 0;
    panel->fillRect(50, 7, 4, 4, col);
    panel->fillRect(50, 18, 4, 4, col);
}

/* ---------------- Пиктограммы погоды 14x14 ---------------- */
static void drawCloud(int x0, int yoff, uint16_t col)
{
    int y = yoff;
    panel->fillRect(x0 + 2, y + 6, 10, 4, col);
    panel->fillRect(x0 + 4, y + 4, 7, 3, col);
    panel->fillRect(x0 + 1, y + 8, 12, 2, col);
}

static void drawSunSmall(int x0, int y0, int cx, int cy, int r)
{
    panel->fillCircle(cx, cy, r, COL_SUN);
    panel->drawPixel(x0 + 7, y0 + 1, COL_SUN);
    panel->drawPixel(x0 + 7, y0 + 12, COL_SUN);
    panel->drawPixel(x0 + 1, y0 + 7, COL_SUN);
    panel->drawPixel(x0 + 12, y0 + 7, COL_SUN);
    panel->drawPixel(x0 + 3, y0 + 3, COL_SUN);
    panel->drawPixel(x0 + 10, y0 + 3, COL_SUN);
    panel->drawPixel(x0 + 3, y0 + 10, COL_SUN);
    panel->drawPixel(x0 + 10, y0 + 10, COL_SUN);
}

static void drawWeatherIcon(int x0, int y0, IconKind kind)
{
    switch (kind) {
        case ICON_SUN:
            panel->fillCircle(x0 + 7, y0 + 7, 3, COL_SUN);
            panel->fillRect(x0 + 6, y0 + 1, 3, 2, COL_SUN);
            panel->fillRect(x0 + 6, y0 + 11, 3, 2, COL_SUN);
            panel->fillRect(x0 + 1, y0 + 6, 2, 3, COL_SUN);
            panel->fillRect(x0 + 11, y0 + 6, 2, 3, COL_SUN);
            panel->drawPixel(x0 + 3, y0 + 3, COL_SUN);
            panel->drawPixel(x0 + 10, y0 + 3, COL_SUN);
            panel->drawPixel(x0 + 3, y0 + 10, COL_SUN);
            panel->drawPixel(x0 + 10, y0 + 10, COL_SUN);
            break;
        case ICON_PARTLY:
            drawSunSmall(x0, y0, x0 + 4, y0 + 4, 2);
            drawCloud(x0 + 2, y0 + 3, COL_CLOUD);
            break;
        case ICON_CLOUD:
            drawCloud(x0, y0 + 1, COL_CLOUD);
            break;
        case ICON_RAIN:
            drawCloud(x0, y0 - 1, COL_CLOUD);
            panel->fillRect(x0 + 3, y0 + 10, 1, 3, COL_RAIN);
            panel->fillRect(x0 + 7, y0 + 10, 1, 3, COL_RAIN);
            panel->fillRect(x0 + 10, y0 + 10, 1, 3, COL_RAIN);
            break;
        case ICON_SNOW:
            drawCloud(x0, y0 - 1, COL_CLOUD);
            panel->fillRect(x0 + 3, y0 + 10, 2, 2, COL_SNOW);
            panel->fillRect(x0 + 7, y0 + 11, 2, 2, COL_SNOW);
            panel->fillRect(x0 + 10, y0 + 10, 2, 2, COL_SNOW);
            break;
        case ICON_THUNDER:
            drawCloud(x0, y0 - 1, COL_CLOUD);
            panel->drawPixel(x0 + 7, y0 + 9,  COL_BOLT);
            panel->drawPixel(x0 + 6, y0 + 10, COL_BOLT);
            panel->drawPixel(x0 + 7, y0 + 10, COL_BOLT);
            panel->drawPixel(x0 + 6, y0 + 11, COL_BOLT);
            panel->drawPixel(x0 + 5, y0 + 12, COL_BOLT);
            panel->drawPixel(x0 + 6, y0 + 12, COL_BOLT);
            panel->drawPixel(x0 + 5, y0 + 13, COL_BOLT);
            break;
        case ICON_FOG:
            panel->fillRect(x0 + 1, y0 + 3, 12, 2, COL_FOG);
            panel->fillRect(x0 + 3, y0 + 6, 9, 2, COL_FOG);
            panel->fillRect(x0 + 1, y0 + 9, 11, 2, COL_FOG);
            panel->fillRect(x0 + 4, y0 + 12, 7, 2, COL_FOG);
            break;
        default:
            drawCloud(x0, y0 + 1, COL_CLOUD);
            break;
    }
}

/* ---------------- Текст/шрифты ---------------- */
static int textWidth1(const char *s)
{
    int n = (int)strlen(s);
    return n > 0 ? n * 6 - 1 : 0;
}

static void drawText1(const char *s, int x, int y, uint16_t col)
{
    panel->setTextSize(1);
    panel->setTextColor(col);
    panel->setCursor(x, y);
    panel->print(s);
}

static void drawText2(const char *s, int x, int y, uint16_t col)
{
    panel->setTextSize(2);
    panel->setTextColor(col);
    panel->setCursor(x, y);
    panel->print(s);
}

/* Кириллические глифы 5x7 для дней недели (П,Н,В,Т,С,Р,Ч,Б) */
static const uint8_t GLYPH5x7[8][7] = {
    /* П */ {0x1F,0x11,0x11,0x11,0x11,0x11,0x11},
    /* Н */ {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    /* В */ {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    /* Т */ {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    /* С */ {0x0F,0x10,0x10,0x10,0x10,0x10,0x0F},
    /* Р */ {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    /* Ч */ {0x11,0x11,0x11,0x0F,0x01,0x01,0x01},
    /* Б */ {0x1F,0x10,0x10,0x1E,0x11,0x11,0x1E}
};

static int cyrIndex(uint8_t c)
{
    switch (c) {
        case 0xCF: return 0; /* П */
        case 0xCD: return 1; /* Н */
        case 0xC2: return 2; /* В */
        case 0xD2: return 3; /* Т */
        case 0xD1: return 4; /* С */
        case 0xD0: return 5; /* Р */
        case 0xD7: return 6; /* Ч */
        case 0xC1: return 7; /* Б */
        default: return -1;
    }
}

static void drawCyrText(const uint8_t *s, int len, int x, int y, uint16_t col)
{
    for (int i = 0; i < len; i++) {
        int gi = cyrIndex(s[i]);
        if (gi < 0) { x += 6; continue; }
        for (int row = 0; row < 7; row++) {
            uint8_t bits = GLYPH5x7[gi][row];
            for (int c = 0; c < 5; c++) {
                if (bits & (1 << (4 - c))) panel->fillRect(x + c, y + row, 1, 1, col);
            }
        }
        x += 6;
    }
}

/* Дни недели: tm_wday 0=ВС ... 6=СБ */
static const uint8_t WEEKDAY_RU[7][2] = {
    {0xC2, 0xD1}, /* ВС */
    {0xCF, 0xCD}, /* ПН */
    {0xC2, 0xD2}, /* ВТ */
    {0xD1, 0xD0}, /* СР */
    {0xD7, 0xD2}, /* ЧТ */
    {0xCF, 0xD2}, /* ПТ */
    {0xD1, 0xC1}  /* СБ */
};

/* Левая нижняя строка: ПН 30.12 */
static void drawDateLine(const struct tm &t)
{
    panel->fillRect(0, 30, 104, 10, 0);
    char dbuf[12];
    snprintf(dbuf, sizeof(dbuf), "%02d.%02d", t.tm_mday, t.tm_mon + 1);
    int dateW = textWidth1(dbuf);
    int totalW = 11 + 3 + dateW; /* 2 кириллических символа (5+1+5) + пробел 3 + дата */
    int x = (104 - totalW) / 2;
    if (x < 1) x = 1;
    int wd = t.tm_wday % 7;
    drawCyrText(WEEKDAY_RU[wd], 2, x, 31, COL_DATE);
    drawText1(dbuf, x + 14, 31, COL_DATE);
}

/* Правая часть: иконка + температура (сверху), влажность + ветер (снизу) */
static void drawWeatherPanel()
{
    /* область x=104..159 */
    panel->fillRect(104, 0, 56, 40, 0);

    IconKind icon = gWeather.valid ? iconFromCode(gWeather.code) : ICON_NONE;
    drawWeatherIcon(125, 1, icon);

    if (gWeather.valid) {
        char tbuf[12];
        snprintf(tbuf, sizeof(tbuf), "%+d", (int)lroundf(gWeather.temp));
        uint16_t tcol = (gWeather.temp >= 0.0f) ? COL_TEMP_POS : COL_TEMP_NEG;

        int tw = (int)strlen(tbuf) * 12 - 2; /* размер 2: ширина символа 12 */
        int total = tw + 3 + 4 + 1 + 10;      /* текст + зазор + градус + зазор + C */
        int x = 104 + (56 - total) / 2;
        if (x < 104) x = 104;
        drawText2(tbuf, x, 16, tcol);
        int degX = x + tw + 3;
        panel->drawRect(degX, 16, 4, 4, tcol); /* градус */
        drawText2("C", degX + 5, 16, tcol);
    } else {
        drawText2("--", 130, 16, COL_TEMP_NEG);
    }

    char hbuf[8], wbuf[8];
    if (gWeather.valid) {
        snprintf(hbuf, sizeof(hbuf), "%d%%", gWeather.humidity);
        snprintf(wbuf, sizeof(wbuf), "%dM/S", (int)lroundf(gWeather.windKmh / 3.6f));
    } else {
        snprintf(hbuf, sizeof(hbuf), "--");
        snprintf(wbuf, sizeof(wbuf), "--");
    }
    int hw = textWidth1(hbuf), ww = textWidth1(wbuf);
    int total = hw + 3 + ww;
    int x = 104 + (56 - total) / 2;
    if (x < 104) x = 104;
    drawText1(hbuf, x, 32, COL_HUM);
    drawText1(wbuf, x + hw + 3, 32, COL_WIND);
}

static void drawStatus(const char *msg)
{
    panel->fillScreen(0);
    int w = textWidth1(msg);
    drawText1(msg, (W - w) / 2, 16, COL_WHITE);
}

/* ---------------- Сеть и время ---------------- */
static bool gTimeSynced = false;
static bool gWifiWasConnected = false;
static uint32_t gLastWifiTry = 0;

static bool timeReady()
{
    struct tm t;
    if (!getLocalTime(&t, 5)) return false;
    return t.tm_year >= 124; /* год >= 2024 */
}

static void startWifi()
{
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    gLastWifiTry = millis();
    Serial.println("WiFi: connecting...");
}

/* ---------------- setup / loop ---------------- */
void setup()
{
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println(F("=== Q4-ECO 2x(80x40)=160x40 Clock + Weather ==="));

    HUB75_I2S_CFG::i2s_pins _pins = {25, 26, 27, 14, 12, 13, 23, 19, 5, 17, 32, 4, 15, 16};
    auto mxconfig = VirtualDisplay::makeDMAConfig(PANEL_RES_X, PANEL_RES_Y, 1, CHAIN_COLS, _pins);
    mxconfig.clkphase = false;

    dma_display = new MatrixPanel_I2S_DMA(mxconfig);
    if (!dma_display->begin()) {
        Serial.println(F("ERROR: display->begin() failed"));
        while (true) delay(1000);
    }
    dma_display->setBrightness8(PANEL_BRIGHTNESS);
    dma_display->clearScreen();
    panel = new VirtualDisplay(*dma_display, mxconfig);
    initColors();

    drawStatus("WIFI...");
    startWifi();
}

void loop()
{
    /* --- Wi-Fi --- */
    bool wifiOk = (WiFi.status() == WL_CONNECTED);
    if (wifiOk && !gWifiWasConnected) {
        gWifiWasConnected = true;
        Serial.print("WiFi connected, IP: ");
        Serial.println(WiFi.localIP());
        drawStatus("SYNC...");
        configTime((long)TIMEZONE_OFFSET_HOURS * 3600L, 0, "pool.ntp.org", "time.google.com");
        gTimeSynced = false;
        resolveLocation();
        gNeedWeather = true;
        gWeatherTryMs = 0;
    } else if (!wifiOk && gWifiWasConnected) {
        gWifiWasConnected = false;
        Serial.println("WiFi lost");
    }
    if (!wifiOk) {
        if (millis() - gLastWifiTry > 15000UL) {
            drawStatus("WIFI...");
            startWifi();
        }
        delay(50);
        return;
    }

    /* --- Время --- */
    static int lastMinute = -1;
    static int lastHour = -1;
    static int lastDay = -1;
    static int lastColon = -1;
    static bool lastWeatherValid = false;
    static int lastWeatherCode = -999;
    static int lastWeatherStamp = -1;

    if (!gTimeSynced) {
        if (timeReady()) {
            gTimeSynced = true;
            panel->fillScreen(0);
            lastMinute = -1;
            Serial.println("NTP synced");
        } else {
            delay(100);
            return;
        }
    }

    struct tm now;
    if (!getLocalTime(&now, 5)) {
        delay(50);
        return;
    }

    /* --- Погода (раз в 10 мин; при ошибке повтор через 60 с) --- */
    uint32_t nowMs = millis();
    if (gNeedWeather ||
        (gWeather.valid && (nowMs - gWeatherTryMs > 10UL * 60UL * 1000UL)) ||
        (!gWeather.valid && (nowMs - gWeatherTryMs > 60UL * 1000UL))) {
        gWeatherTryMs = nowMs;
        gNeedWeather = false;
        fetchWeather();
        drawWeatherPanel();
        lastWeatherValid = gWeather.valid;
        lastWeatherCode = gWeather.code;
        lastWeatherStamp = (int)(nowMs / 1000UL);
    }

    /* --- Отрисовка --- */
    if (now.tm_hour != lastHour || now.tm_min != lastMinute) {
        lastHour = now.tm_hour;
        lastMinute = now.tm_min;
        drawTime(now.tm_hour, now.tm_min);
        drawDateLine(now);
        lastDay = now.tm_mday;
        lastColon = -1;
    }

    int colon = ((millis() % 1000UL) < 500UL) ? 1 : 0;
    if (colon != lastColon) {
        lastColon = colon;
        drawColon(colon);
    }

    /* если дата перескочила без смены минуты (полночь) */
    if (now.tm_mday != lastDay) {
        lastDay = now.tm_mday;
        drawDateLine(now);
    }

    delay(20);
}
