/* Q4-ECO 80x40: часы + погода + веб-настройка + BLE-датчики + батарея.
 *
 * Панель: 1 шт. 80x40, 1/10 scan, 4-scan:
 *   FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>, clkphase=false, TYPE138.
 *
 * Возможности:
 *  - Точка доступа Wi-Fi "PanelClock" (пароль 12345678), веб-страница http://192.168.4.1
 *    для настройки: Wi-Fi STA, координаты/пояс, яркость, дизайн, BLE-датчик.
 *  - 4 дизайна экрана 80x40 (переключаются на странице; сохраняются в NVS).
 *  - Время NTP; погода Open-Meteo (обновление 10 мин).
 *  - BLE-датчики температуры/влажности: BTHome v2 (UUID 0xFCD2),
 *    Xiaomi ATC1441 / PVVX custom (UUID 0x181A). Если датчик выбран и свежий —
 *    температура/влажность берутся с него, иначе из Open-Meteo.
 *  - Батарея Li-ion через делителем 100к/100к на GPIO34 (Vbat = ADC * 2.0).
 *
 * Настройки по умолчанию — в src/config.h (см. config.example.h).
 */
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <time.h>
#include <math.h>
#include <ESP32-HUB75-VirtualMatrixPanel_T.hpp>
#include "config.h"

#define PANEL_RES_X 80
#define PANEL_RES_Y 40
#define AP_SSID "PanelClock"
#define AP_PASS "12345678"

#ifndef BATT_ADC_PIN
#define BATT_ADC_PIN 34
#endif
#ifndef BATT_DIVIDER
#define BATT_DIVIDER 2.0f
#endif

using PanelScan      = FourScanMapping<4, FOUR_SCAN_SWAP_BLOCKS, 40>;
using VirtualDisplay = VirtualMatrixPanel_T<CHAIN_NONE, PanelScan>;

static MatrixPanel_I2S_DMA *dma_display = nullptr;
static VirtualDisplay *panel = nullptr;
static WebServer server(80);
static DNSServer dnsServer;

/* ---------------- Конфигурация в NVS ---------------- */
struct ClockConfig {
    char ssid[33];
    char pass[65];
    float lat = WEATHER_LAT;
    float lon = WEATHER_LON;
    int tz = TIMEZONE_OFFSET_HOURS;
    int brightness = PANEL_BRIGHTNESS;
    int design = 0;
    bool useBle = true;
    char sensorMac[18] = "";
};
static ClockConfig gCfg;
static Preferences gPrefs;

static void setDefaults()
{
    strlcpy(gCfg.ssid, WIFI_SSID, sizeof(gCfg.ssid));
    strlcpy(gCfg.pass, WIFI_PASS, sizeof(gCfg.pass));
    gCfg.lat = WEATHER_LAT;
    gCfg.lon = WEATHER_LON;
    gCfg.tz = TIMEZONE_OFFSET_HOURS;
    gCfg.brightness = PANEL_BRIGHTNESS;
    gCfg.design = 0;
    gCfg.useBle = true;
    gCfg.sensorMac[0] = 0;
}

static bool loadConfig()
{
    setDefaults();
    gPrefs.begin("clk", false);
    if (!gPrefs.isKey("ssid")) { gPrefs.end(); return false; }
    String s;
    s = gPrefs.getString("ssid", WIFI_SSID); strlcpy(gCfg.ssid, s.c_str(), sizeof(gCfg.ssid));
    s = gPrefs.getString("pass", WIFI_PASS); strlcpy(gCfg.pass, s.c_str(), sizeof(gCfg.pass));
    gCfg.lat = gPrefs.getFloat("lat", WEATHER_LAT);
    gCfg.lon = gPrefs.getFloat("lon", WEATHER_LON);
    gCfg.tz = gPrefs.getInt("tz", TIMEZONE_OFFSET_HOURS);
    gCfg.brightness = gPrefs.getInt("bright", PANEL_BRIGHTNESS);
    gCfg.design = gPrefs.getInt("design", 0);
    gCfg.useBle = gPrefs.getBool("useble", true);
    s = gPrefs.getString("smac", ""); strlcpy(gCfg.sensorMac, s.c_str(), sizeof(gCfg.sensorMac));
    gPrefs.end();
    return true;
}

static void saveConfig()
{
    gPrefs.begin("clk", false);
    gPrefs.putString("ssid", gCfg.ssid);
    gPrefs.putString("pass", gCfg.pass);
    gPrefs.putFloat("lat", gCfg.lat);
    gPrefs.putFloat("lon", gCfg.lon);
    gPrefs.putInt("tz", gCfg.tz);
    gPrefs.putInt("bright", gCfg.brightness);
    gPrefs.putInt("design", gCfg.design);
    gPrefs.putBool("useble", gCfg.useBle);
    gPrefs.putString("smac", gCfg.sensorMac);
    gPrefs.end();
}

/* ---------------- Погода ---------------- */
enum IconKind : uint8_t { ICON_NONE, ICON_SUN, ICON_PARTLY, ICON_CLOUD, ICON_RAIN, ICON_SNOW, ICON_THUNDER, ICON_FOG };

struct WeatherData {
    bool  valid = false;
    float temp = 0.0f;
    int   humidity = 0;
    float windKmh = 0.0f;
    int   code = 0;
};
static WeatherData gWeather;
static uint32_t gWeatherTryMs = 0;
static bool gNeedWeather = true;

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

static bool fetchWeather()
{
    if (WiFi.status() != WL_CONNECTED) return false;
    char url[256];
    snprintf(url, sizeof(url),
             "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m",
             (double)gCfg.lat, (double)gCfg.lon);

    /* HTTP без TLS: при одновременной работе BLE+WiFi+WebServer на heap
     * не хватает памяти под SSL-рукопожатие. Open-Meteo отдаёт JSON и по http. */
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(6000);
    if (!http.begin(client, url)) return false;
    bool ok = false;
    int status = http.GET();
    if (status == HTTP_CODE_OK) {
        String payload = http.getString();
        JsonDocument doc;
        if (!deserializeJson(doc, payload)) {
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

/* ---------------- BLE датчики ---------------- */
#define MAX_BLE 8
struct BleSensor {
    char mac[18] = "";
    char name[24] = "";
    int rssi = 0;
    bool hasTemp = false, hasHum = false, hasBatt = false;
    float temp = 0.0f;
    int hum = 0, batt = -1;
    uint32_t lastSeenMs = 0;
};
static BleSensor gBle[MAX_BLE];
static BLEScan *gBleScan = nullptr;
static uint32_t gLastBleScanMs = 0;

static int16_t le16s(const uint8_t *p) { return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static uint16_t le16u(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static int16_t be16s(const uint8_t *p) { return (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]); }
static uint16_t be16u(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]); }

static int bthomeLen(uint8_t id)
{
    switch (id) {
        case 0x02: case 0x03: case 0x06: case 0x07: case 0x08:
        case 0x0c: case 0x0d: case 0x0e: case 0x12: case 0x13:
        case 0x14: case 0x52: case 0x53: return 2;
        case 0x04: case 0x05: case 0x0a: case 0x0b: return 3;
        case 0x54: return 4;
        default: return 1;
    }
}

static void parseServiceData(const uint8_t *d, size_t len, BleSensor &out)
{
    if (len >= 13) {
        if (len == 15) { /* PVVX custom: MAC(6), temp i16le/100, hum u16le/100, batt mV(2), level, cnt, flags */
            out.temp = le16s(d + 6) / 100.0f; out.hasTemp = true;
            out.hum = (int)lroundf(le16u(d + 8) / 100.0f); out.hasHum = true;
            out.batt = d[12]; out.hasBatt = true;
            return;
        }
        if (len == 13) { /* ATC1441: MAC(6), temp i16be/10, hum u8, level u8, batt mV(2be), cnt */
            out.temp = be16s(d + 6) / 10.0f; out.hasTemp = true;
            out.hum = d[8]; out.hasHum = true;
            out.batt = d[9]; out.hasBatt = true;
            return;
        }
    }
}

static void parseBTHome(const uint8_t *d, size_t len, BleSensor &out)
{
    if (len < 2) return;
    uint8_t info = d[0];
    if (info & 0x01) return; /* encrypted */
    if (((info >> 5) & 0x07) != 2) return; /* не BTHome v2 */
    size_t i = 1;
    while (i < len) {
        uint8_t id = d[i++];
        int l = bthomeLen(id);
        if (i + (size_t)l > len) break;
        if (id == 0x02) { out.temp = le16s(d + i) / 100.0f; out.hasTemp = true; }
        else if (id == 0x03) { out.hum = (int)lroundf(le16u(d + i) / 100.0f); out.hasHum = true; }
        else if (id == 0x2E) { out.hum = d[i]; out.hasHum = true; }
        else if (id == 0x01) { out.batt = d[i]; out.hasBatt = true; }
        i += (size_t)l;
    }
}

static void updateBleSensor(const String &mac, const String &name, int rssi,
                            bool hasTemp, float temp, bool hasHum, int hum, bool hasBatt, int batt)
{
    int idx = -1, freeIdx = -1, oldestIdx = 0;
    for (int i = 0; i < MAX_BLE; i++) {
        if (strcmp(gBle[i].mac, mac.c_str()) == 0) { idx = i; break; }
        if (gBle[i].mac[0] == 0 && freeIdx < 0) freeIdx = i;
        if (gBle[i].lastSeenMs < gBle[oldestIdx].lastSeenMs) oldestIdx = i;
    }
    if (idx < 0) idx = (freeIdx >= 0) ? freeIdx : oldestIdx;
    BleSensor &s = gBle[idx];
    strlcpy(s.mac, mac.c_str(), sizeof(s.mac));
    if (name.length()) strlcpy(s.name, name.c_str(), sizeof(s.name));
    s.rssi = rssi;
    if (hasTemp) { s.temp = temp; s.hasTemp = true; }
    if (hasHum)  { s.hum = hum;   s.hasHum = true; }
    if (hasBatt) { s.batt = batt; s.hasBatt = true; }
    s.lastSeenMs = millis();
    if (hasTemp || hasHum) {
        Serial.printf("BLE %s %s: temp=%.1f hum=%d rssi=%d\n", s.mac, s.name,
                      s.hasTemp ? s.temp : NAN, s.hum, s.rssi);
    }
}

static void scanBle()
{
    if (!gBleScan) return;
    BLEScanResults res = gBleScan->start(1, false);
    int n = res.getCount();
    for (int i = 0; i < n; i++) {
        BLEAdvertisedDevice dev = res.getDevice(i);
        String mac = dev.getAddress().toString().c_str();
        mac.toUpperCase();
        String name = dev.haveName() ? String(dev.getName().c_str()) : String("");
        BleSensor tmp;
        bool got = false;
        if (dev.haveServiceData()) {
            int cnt = dev.getServiceDataCount();
            for (int k = 0; k < cnt; k++) {
                BLEUUID uuid = dev.getServiceDataUUID(k);
                std::string sd = dev.getServiceData(k);
                const uint8_t *dp = (const uint8_t *)sd.data();
                size_t dl = sd.size();
                if (uuid.equals(BLEUUID((uint16_t)0x181A))) {
                    parseServiceData(dp, dl, tmp);
                    if (tmp.hasTemp) got = true;
                } else if (uuid.equals(BLEUUID((uint16_t)0xFCD2))) {
                    parseBTHome(dp, dl, tmp);
                    if (tmp.hasTemp || tmp.hasHum) got = true;
                }
            }
        }
        if (got) {
            updateBleSensor(mac, name, dev.getRSSI(), tmp.hasTemp, tmp.temp, tmp.hasHum, tmp.hum, tmp.hasBatt, tmp.batt);
        }
    }
    gBleScan->clearResults();
}

static const BleSensor *selectedBleSensor()
{
    const int maxAge = 5 * 60 * 1000;
    const BleSensor *best = nullptr;
    if (gCfg.sensorMac[0]) {
        for (int i = 0; i < MAX_BLE; i++) {
            if (strcmp(gBle[i].mac, gCfg.sensorMac) == 0 && gBle[i].hasTemp &&
                (uint32_t)(millis() - gBle[i].lastSeenMs) < (uint32_t)maxAge) {
                best = &gBle[i];
            }
        }
    } else {
        uint32_t newest = 0;
        for (int i = 0; i < MAX_BLE; i++) {
            if (gBle[i].hasTemp && (uint32_t)(millis() - gBle[i].lastSeenMs) < (uint32_t)maxAge &&
                gBle[i].lastSeenMs >= newest) {
                newest = gBle[i].lastSeenMs; best = &gBle[i];
            }
        }
    }
    return best;
}

/* ---------------- Батарея ---------------- */
static float gBattVolt = 0.0f;
static int gBattPct = 0;

static void readBattery()
{
    uint32_t sum = 0;
    for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(BATT_ADC_PIN);
    gBattVolt = (sum / 8.0f) / 1000.0f * BATT_DIVIDER;
    /* линейно-кусочная оценка заряда Li-ion */
    static const float v[] = {3.00f, 3.40f, 3.60f, 3.70f, 3.80f, 4.00f, 4.20f};
    static const float p[] = {0.0f, 6.0f, 18.0f, 35.0f, 55.0f, 80.0f, 100.0f};
    float pct = 0.0f;
    if (gBattVolt >= v[6]) pct = 100.0f;
    else if (gBattVolt <= v[0]) pct = 0.0f;
    else {
        for (int i = 0; i < 6; i++) {
            if (gBattVolt >= v[i] && gBattVolt < v[i + 1]) {
                pct = p[i] + (gBattVolt - v[i]) / (v[i + 1] - v[i]) * (p[i + 1] - p[i]);
                break;
            }
        }
    }
    gBattPct = (int)lroundf(pct);
}

/* ---------------- Цвета и отрисовка ---------------- */
static uint16_t COL_WHITE, COL_COLON, COL_TEMP_POS, COL_TEMP_NEG, COL_DATE, COL_HUM, COL_WIND, COL_BATT, COL_CYAN;
static uint16_t COL_SUN, COL_CLOUD, COL_RAIN, COL_SNOW, COL_BOLT, COL_FOG;

static void initColors()
{
    COL_WHITE    = panel->color565(255, 255, 255);
    COL_CYAN     = panel->color565(0, 200, 255);
    COL_COLON    = panel->color565(255, 170, 0);
    COL_TEMP_POS = panel->color565(255, 170, 0);
    COL_TEMP_NEG = panel->color565(90, 190, 255);
    COL_DATE     = panel->color565(150, 180, 210);
    COL_HUM      = panel->color565(0, 200, 255);
    COL_WIND     = panel->color565(120, 255, 120);
    COL_BATT     = panel->color565(180, 255, 80);
    COL_SUN      = panel->color565(255, 200, 0);
    COL_CLOUD    = panel->color565(180, 200, 220);
    COL_RAIN     = panel->color565(60, 150, 255);
    COL_SNOW     = panel->color565(255, 255, 255);
    COL_BOLT     = panel->color565(255, 220, 0);
    COL_FOG      = panel->color565(150, 165, 180);
}

/* 7-сегментные цифры 12x22 (толщина 3) */
static const uint8_t SEG7[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};

static void drawDigit7(int x, int y, int digit, uint16_t col)
{
    if (digit < 0 || digit > 9) return;
    uint8_t s = SEG7[digit];
    if (s & 0x01) panel->fillRect(x + 2, y + 0,  8, 3, col);
    if (s & 0x02) panel->fillRect(x + 9, y + 2,  3, 8, col);
    if (s & 0x04) panel->fillRect(x + 9, y + 12, 3, 8, col);
    if (s & 0x08) panel->fillRect(x + 2, y + 19, 8, 3, col);
    if (s & 0x10) panel->fillRect(x + 0, y + 12, 3, 8, col);
    if (s & 0x20) panel->fillRect(x + 0, y + 2,  3, 8, col);
    if (s & 0x40) panel->fillRect(x + 2, y + 9,  8, 3, col);
}

static void drawTimeBig(int hour, int minute, uint16_t digitCol)
{
    /* очищаем только области четырёх цифр (двоеточие не трогаем) */
    static const int xs[4] = {10, 24, 44, 58};
    for (int i = 0; i < 4; i++) panel->fillRect(xs[i], 1, 12, 22, 0);
    drawDigit7(10, 1, hour / 10, digitCol);
    drawDigit7(24, 1, hour % 10, digitCol);
    drawDigit7(44, 1, minute / 10, digitCol);
    drawDigit7(58, 1, minute % 10, digitCol);
}

static void drawColonBig(bool on)
{
    uint16_t col = on ? COL_COLON : 0;
    panel->fillRect(39, 7, 3, 3, col);
    panel->fillRect(39, 15, 3, 3, col);
}

/* Пиктограммы 14x14 */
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
    panel->drawPixel(x0 + 7, y0 + 1, COL_SUN);  panel->drawPixel(x0 + 7, y0 + 12, COL_SUN);
    panel->drawPixel(x0 + 1, y0 + 7, COL_SUN);  panel->drawPixel(x0 + 12, y0 + 7, COL_SUN);
    panel->drawPixel(x0 + 3, y0 + 3, COL_SUN);  panel->drawPixel(x0 + 10, y0 + 3, COL_SUN);
    panel->drawPixel(x0 + 3, y0 + 10, COL_SUN); panel->drawPixel(x0 + 10, y0 + 10, COL_SUN);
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

static int textWidth1(const char *s) { int n = (int)strlen(s); return n > 0 ? n * 6 - 1 : 0; }
static void drawText1(const char *s, int x, int y, uint16_t col)
{
    panel->setTextSize(1); panel->setTextColor(col); panel->setCursor(x, y); panel->print(s);
}
static void drawText2(const char *s, int x, int y, uint16_t col)
{
    panel->setTextSize(2); panel->setTextColor(col); panel->setCursor(x, y); panel->print(s);
}
static void drawTextCentered(const char *s, int x0, int x1, int y, uint16_t col)
{
    int w = textWidth1(s);
    int x = x0 + ((x1 - x0) - w) / 2;
    if (x < x0) x = x0;
    drawText1(s, x, y, col);
}

/* Общие данные для отрисовки */
struct DisplayInfo {
    bool timeValid = false;
    struct tm t{};
    bool hasTemp = false;
    float temp = 0.0f;
    bool hasHum = false;
    int hum = 0;
    bool hasWind = false;
    float windMs = 0.0f;
    bool hasWeather = false;
    IconKind icon = ICON_NONE;
    bool tempFromBle = false;
};

static DisplayInfo collectInfo()
{
    DisplayInfo d;
    if (getLocalTime(&d.t, 5) && d.t.tm_year >= 124) d.timeValid = true;

    const BleSensor *s = selectedBleSensor();
    if (gCfg.useBle && s && s->hasTemp) {
        d.hasTemp = true; d.temp = s->temp; d.tempFromBle = true;
    }
    if (gCfg.useBle && s && s->hasHum) {
        d.hasHum = true; d.hum = s->hum;
    }
    if (gWeather.valid) {
        d.hasWeather = true;
        d.icon = iconFromCode(gWeather.code);
        if (!d.hasTemp) { d.hasTemp = true; d.temp = gWeather.temp; }
        if (!d.hasHum)  { d.hasHum = true; d.hum = gWeather.humidity; }
        d.hasWind = true;
        d.windMs = gWeather.windKmh / 3.6f;
    }
    if (!d.hasWeather) d.icon = ICON_NONE;
    return d;
}

static void drawTempAt(const DisplayInfo &d, int x, int y, bool size2)
{
    char buf[12];
    uint16_t col = COL_TEMP_NEG;
    if (d.hasTemp) {
        snprintf(buf, sizeof(buf), "%+d", (int)lroundf(d.temp));
        col = (d.temp >= 0.0f) ? COL_TEMP_POS : COL_TEMP_NEG;
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    if (size2) {
        drawText2(buf, x, y, col);
        int tw = (int)strlen(buf) * 12 - 2;
        panel->drawRect(x + tw + 3, y + 1, 4, 4, col);
        drawText2("C", x + tw + 8, y, col);
    } else {
        drawText1(buf, x, y, col);
        int tw = textWidth1(buf);
        panel->drawRect(x + tw + 2, y, 3, 3, col);
        drawText1("C", x + tw + 6, y, col);
    }
}

/* --- Дизайны --- */
static void drawClassicTile(const DisplayInfo &d, int tile)
{
    panel->fillRect(46, 24, 34, 16, 0);
    char buf[16];
    uint16_t col = COL_DATE;
    switch (tile % 4) {
        case 0: snprintf(buf, sizeof(buf), "%02d.%02d", d.t.tm_mday, d.t.tm_mon + 1); col = COL_DATE; break;
        case 1: if (d.hasHum) snprintf(buf, sizeof(buf), "%d%%", d.hum); else snprintf(buf, sizeof(buf), "--"); col = COL_HUM; break;
        case 2: if (d.hasWind) snprintf(buf, sizeof(buf), "%dM/S", (int)lroundf(d.windMs)); else snprintf(buf, sizeof(buf), "--"); col = COL_WIND; break;
        default: snprintf(buf, sizeof(buf), "%d%%", gBattPct); col = COL_BATT; break;
    }
    drawTextCentered(buf, 46, 79, 28, col);
}

/* 0 Classic: big time + icon/temp + rotating tile (date/hum/wind/batt) */
static void drawDesignClassic(const DisplayInfo &d, int tile)
{
    panel->fillRect(0, 24, 80, 16, 0);
    drawWeatherIcon(2, 25, d.icon);
    drawTempAt(d, 18, 28, false);
    drawClassicTile(d, tile);
}

/* 1 Minimal: big time + one bottom line: icon + temp + date */
static void drawDesignMinimal(const DisplayInfo &d)
{
    panel->fillRect(0, 24, 80, 16, 0);
    drawWeatherIcon(1, 25, d.icon);
    drawTempAt(d, 17, 28, false);
    char dbuf[12];
    snprintf(dbuf, sizeof(dbuf), "%02d.%02d", d.t.tm_mday, d.t.tm_mon + 1);
    int w = textWidth1(dbuf);
    drawText1(dbuf, 79 - w, 28, COL_DATE);
}

/* 2 Weather focus: small time+date top, big icon+temp center, hum+wind bottom */
static void drawWeatherTop(const DisplayInfo &d)
{
    panel->fillRect(0, 0, 80, 9, 0);
    char tbuf[8], dbuf[8];
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d", d.t.tm_hour, d.t.tm_min);
    snprintf(dbuf, sizeof(dbuf), "%02d.%02d", d.t.tm_mday, d.t.tm_mon + 1);
    drawText1(tbuf, 2, 1, COL_WHITE);
    int dw = textWidth1(dbuf);
    drawText1(dbuf, 79 - dw, 1, COL_DATE);
}
static void drawWeatherCenter(const DisplayInfo &d)
{
    panel->fillRect(0, 9, 80, 21, 0);
    drawWeatherIcon(4, 11, d.icon);
    drawTempAt(d, 24, 12, true);
}
static void drawWeatherBottom(const DisplayInfo &d)
{
    panel->fillRect(0, 30, 80, 10, 0);
    char hbuf[8], wbuf[8];
    if (d.hasHum) snprintf(hbuf, sizeof(hbuf), "%d%%", d.hum); else snprintf(hbuf, sizeof(hbuf), "--");
    if (d.hasWind) snprintf(wbuf, sizeof(wbuf), "%dM/S", (int)lroundf(d.windMs)); else snprintf(wbuf, sizeof(wbuf), "--");
    int hw = textWidth1(hbuf), ww = textWidth1(wbuf);
    int total = hw + 3 + ww;
    int x = (80 - total) / 2;
    drawText1(hbuf, x, 32, COL_HUM);
    drawText1(wbuf, x + hw + 3, 32, COL_WIND);
}
static void drawDesignWeather(const DisplayInfo &d)
{
    drawWeatherTop(d);
    drawWeatherCenter(d);
    drawWeatherBottom(d);
}

/* 3 Cyber: cyan big time + bottom icon/temp/date + seconds progress bar */
static void drawDesignCyber(const DisplayInfo &d)
{
    panel->fillRect(0, 24, 80, 16, 0);
    panel->fillRect(0, 39, 80, 1, 0);
    drawWeatherIcon(1, 25, d.icon);
    drawTempAt(d, 17, 28, false);
    char dbuf[12];
    snprintf(dbuf, sizeof(dbuf), "%02d.%02d", d.t.tm_mday, d.t.tm_mon + 1);
    int w = textWidth1(dbuf);
    drawText1(dbuf, 79 - w, 28, COL_DATE);
}
static void drawSecondsBar(int sec)
{
    panel->fillRect(0, 39, 80, 1, 0);
    int w = (80 * sec) / 60;
    if (w > 0) panel->fillRect(0, 39, w, 1, COL_COLON);
}

static void drawStatus(const char *msg)
{
    panel->fillScreen(0);
    drawTextCentered(msg, 0, 80, 16, COL_WHITE);
}

/* Перерисовка всего экрана (только при смене дизайна/настроек/старте) */
static void redrawAll(bool full)
{
    DisplayInfo d = collectInfo();
    if (!d.timeValid) return;
    if (full) panel->fillScreen(0);
    if (gCfg.design == 2) {
        drawDesignWeather(d);
    } else {
        drawTimeBig(d.t.tm_hour, d.t.tm_min, gCfg.design == 3 ? COL_CYAN : COL_WHITE);
        if (gCfg.design == 0) {
            int tile = (int)((millis() / 5000UL) % 4UL);
            drawDesignClassic(d, tile);
        } else if (gCfg.design == 1) {
            drawDesignMinimal(d);
        } else {
            drawDesignCyber(d);
            drawSecondsBar(d.t.tm_sec);
        }
        drawColonBig(true); /* двоеточие горит постоянно, без мигания */
    }
}

static bool sameValues(const DisplayInfo &a, const DisplayInfo &b)
{
    if (a.hasTemp != b.hasTemp || a.hasHum != b.hasHum || a.hasWind != b.hasWind) return false;
    if (a.hasTemp && lroundf(a.temp * 10) != lroundf(b.temp * 10)) return false;
    if (a.hasHum && a.hum != b.hum) return false;
    if (a.hasWind && lroundf(a.windMs * 10) != lroundf(b.windMs * 10)) return false;
    if (a.icon != b.icon) return false;
    if (a.t.tm_mday != b.t.tm_mday || a.t.tm_mon != b.t.tm_mon) return false;
    return true;
}

static void redrawBottomOnly(const DisplayInfo &d)
{
    if (gCfg.design == 2) {
        drawWeatherCenter(d);
        drawWeatherBottom(d);
    } else if (gCfg.design == 0) {
        int tile = (int)((millis() / 5000UL) % 4UL);
        drawDesignClassic(d, tile);
    } else if (gCfg.design == 1) {
        drawDesignMinimal(d);
    } else {
        drawDesignCyber(d);
        drawSecondsBar(d.t.tm_sec);
    }
}

/* ---------------- Веб-страница ---------------- */
static const char PAGE_HTML[] PROGMEM = R"HTML(<!doctype html><html lang='ru'><head><meta charset='utf-8'>
<meta name='viewport' content='width=device-width,initial-scale=1'><title>PanelClock</title><style>
body{font:15px system-ui,Arial,sans-serif;background:#101217;color:#e8ecf3;margin:0;padding:14px}
h1{font-size:20px;margin:0 0 12px}h2{font-size:15px;color:#8fb6e8;margin:18px 0 8px}
.card{background:#181c24;border:1px solid #2b3240;border-radius:12px;padding:12px;margin-bottom:12px}
label{display:block;font-size:12px;color:#9aa7b8;margin:8px 0 3px}
input,select{width:100%;box-sizing:border-box;padding:9px;border-radius:8px;border:1px solid #384255;background:#0d1016;color:#fff;font-size:15px}
.row{display:flex;gap:10px}.row>div{flex:1}
button{padding:10px 14px;border-radius:9px;border:1px solid #3a70c4;background:#1d4f9a;color:#fff;font-size:14px;cursor:pointer}
button.sec{background:#242a36;border-color:#465064}button.sm{padding:5px 9px;font-size:12px}
#msg{color:#7fe08a;min-height:18px;margin-top:8px}table{width:100%;border-collapse:collapse;font-size:13px;margin-top:8px}
td,th{padding:5px;border-bottom:1px solid #2a3242;text-align:left}th{color:#9aa7b8;font-weight:500}
.status{font-size:13px;color:#a8b4c5;line-height:1.5}.ok{color:#7fe08a}.bad{color:#ff8b8b}
</style></head><body>
<h1>PanelClock 80×40</h1>
<div class='card'><div class='status' id='st'>загрузка...</div></div>
<div class='card'><h2>Wi-Fi (домашняя сеть)</h2>
<label>SSID</label><input id='ssid' maxlength='32'>
<label>Пароль</label><input id='pass' type='password' maxlength='64'>
<label>Точка доступа: <b>PanelClock</b> / пароль <b>12345678</b> · адрес <b>http://192.168.4.1</b></label></div>
<div class='card'><h2>Погода и часовой пояс</h2>
<div class='row'><div><label>Широта</label><input id='lat' type='number' step='0.0001'></div>
<div><label>Долгота</label><input id='lon' type='number' step='0.0001'></div></div>
<div class='row'><div><label>Часовой пояс (UTC±ч)</label><input id='tz' type='number' step='1' min='-12' max='14'></div>
<div><label>Яркость: <b id='bval'>96</b></label>
<input id='brightR' type='range' min='0' max='255' oninput="setBright(this.value)" style='width:100%'>
<input id='bright' type='number' min='0' max='255' oninput="setBright(this.value)" style='margin-top:6px'>
<div class='status'>меняется сразу</div></div></div></div>
<div class='card'><h2>Дизайн экрана</h2>
<select id='design' onchange="applyDesign(this.value)"><option value='0'>0 — Classic: часы + погода + плитка (дата/влажн./ветер/АКБ)</option>
<option value='1'>1 — Minimal: часы + иконка/темп. + дата</option>
<option value='2'>2 — Weather focus: время мелко, крупная погода</option>
<option value='3'>3 — Cyber: голубые часы + полоса секунд</option></select></div>
<div class='card'><h2>Bluetooth датчик температуры</h2>
<label><input type='checkbox' id='useble' style='width:auto'> Использовать BLE-датчик (если найден и свежий)</label>
<label>Привязанный MAC (пусто = любой ближайший)</label>
<div class='row'><div><input id='smac' placeholder='AA:BB:CC:DD:EE:FF'></div><div style='flex:0'><button class='sec' onclick="document.getElementById('smac').value=''">Очистить</button></div></div>
<div style='margin-top:8px' class='status'>Найденные BLE-датчики (BTHome v2 / ATC1441 / PVVX):</div>
<table id='ble'><tr><th>MAC / имя</th><th>°C</th><th>%</th><th>RSSI</th><th></th></tr></table></div>
<div class='card'><button onclick='save()'>Сохранить и применить</button> <span id='msg'></span></div>
<script>
let filled=false;
async function status(){
 try{
  const j=await (await fetch('/api/status')).json();
  let s='';
  s+='Wi-Fi: <span class="'+(j.sta?'ok':'bad')+'">'+(j.sta?'подключено '+j.ip:'не подключено')+'</span> · AP: http://192.168.4.1<br>';
  s+='Время: '+(j.time||'--:--')+' · Дизайн: '+j.design+' · Яркость: '+j.bright+'<br>';
  s+='Батарея: '+j.battV.toFixed(2)+' В ('+j.batt+'%)<br>';
  s+='Температура: '+(j.temp!==null?j.temp.toFixed(1)+'°C ('+(j.ble?'BLE':'Open-Meteo')+')':'нет данных');
  if(j.bleMac) s+=' · датчик '+j.bleMac;
  document.getElementById('st').innerHTML=s;
  if(!filled){filled=true;
   document.getElementById('ssid').value=j.cfg.ssid;
   document.getElementById('pass').value=j.cfg.pass;
   document.getElementById('lat').value=j.cfg.lat;
   document.getElementById('lon').value=j.cfg.lon;
   document.getElementById('tz').value=j.cfg.tz;
   document.getElementById('bright').value=j.cfg.bright;
   document.getElementById('brightR').value=j.cfg.bright;
   document.getElementById('bval').textContent=j.cfg.bright;
   document.getElementById('design').value=j.cfg.design;
   document.getElementById('useble').checked=j.cfg.useble;
   document.getElementById('smac').value=j.cfg.smac;
  }
 }catch(e){}
}
async function blelist(){
 try{
  const a=await (await fetch('/api/ble')).json();
  const t=document.getElementById('ble');
  let h='<tr><th>MAC / имя</th><th>°C</th><th>%</th><th>RSSI</th><th></th></tr>';
  a.forEach(d=>{
   h+='<tr><td><b>'+d.mac+'</b><br>'+(d.name||'')+'</td><td>'+(d.temp!==null?d.temp.toFixed(1):'-')+'</td><td>'+(d.hum!==null?d.hum:'-')+'</td><td>'+d.rssi+'</td><td><button class="sm" onclick="pick(\''+d.mac+'\')">Выбрать</button></td></tr>';
  });
  t.innerHTML=h;
 }catch(e){}
}
function pick(mac){document.getElementById('smac').value=mac;document.getElementById('useble').checked=true;msg('MAC выбран: '+mac+' (нажми Сохранить)');}
function msg(s){document.getElementById('msg').textContent=s;}
let brightTimer=null;
function setBright(v){
 v=Math.max(0,Math.min(255,parseInt(v)||0));
 document.getElementById('bright').value=v;
 document.getElementById('brightR').value=v;
 document.getElementById('bval').textContent=v;
 clearTimeout(brightTimer);
 brightTimer=setTimeout(()=>{fetch('/api/apply?bright='+v).catch(()=>{});},120);
}
function applyDesign(v){fetch('/api/apply?design='+v).catch(()=>{});}
async function save(){
 const p=new URLSearchParams({
  ssid:document.getElementById('ssid').value,
  pass:document.getElementById('pass').value,
  lat:document.getElementById('lat').value,
  lon:document.getElementById('lon').value,
  tz:document.getElementById('tz').value,
  bright:document.getElementById('bright').value,
  design:document.getElementById('design').value,
  useble:document.getElementById('useble').checked?'1':'0',
  smac:document.getElementById('smac').value.trim().toUpperCase()
 });
 try{const r=await fetch('/save',{method:'POST',body:p});msg(r.ok?'Сохранено':'Ошибка');}
 catch(e){msg('Ошибка сети');}
}
status();blelist();setInterval(status,3000);setInterval(blelist,3000);
</script></body></html>)HTML";

static void handleRoot()
{
    server.send_P(200, "text/html; charset=utf-8", PAGE_HTML);
}

static void handleStatus()
{
    String j;
    j.reserve(600);
    j += F("{\"sta\":");
    j += (WiFi.status() == WL_CONNECTED) ? F("true") : F("false");
    j += F(",\"ip\":\""); j += WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String("");
    j += F("\",\"time\":\"");
    char tb[8] = "--:--";
    struct tm t;
    if (getLocalTime(&t, 5) && t.tm_year >= 124) snprintf(tb, sizeof(tb), "%02d:%02d", t.tm_hour, t.tm_min);
    j += tb;
    j += F("\",\"design\":"); j += String(gCfg.design);
    j += F(",\"bright\":"); j += String(gCfg.brightness);
    j += F(",\"battV\":"); j += String(gBattVolt, 2);
    j += F(",\"batt\":"); j += String(gBattPct);
    DisplayInfo d = collectInfo();
    j += F(",\"temp\":");
    j += d.hasTemp ? String(d.temp, 1) : String("null");
    j += F(",\"ble\":"); j += d.tempFromBle ? F("true") : F("false");
    j += F(",\"bleMac\":\"");
    const BleSensor *s = selectedBleSensor();
    j += (gCfg.useBle && s) ? String(s->mac) : String("");
    j += F("\",\"cfg\":{\"ssid\":\""); j += String(gCfg.ssid);
    j += F("\",\"pass\":\""); j += String(gCfg.pass);
    j += F("\",\"lat\":"); j += String(gCfg.lat, 4);
    j += F(",\"lon\":"); j += String(gCfg.lon, 4);
    j += F(",\"tz\":"); j += String(gCfg.tz);
    j += F(",\"bright\":"); j += String(gCfg.brightness);
    j += F(",\"design\":"); j += String(gCfg.design);
    j += F(",\"useble\":"); j += gCfg.useBle ? F("true") : F("false");
    j += F(",\"smac\":\""); j += String(gCfg.sensorMac);
    j += F("\"}}");
    server.send(200, "application/json; charset=utf-8", j);
}

static void handleBle()
{
    String j;
    j.reserve(512);
    j += "[";
    bool first = true;
    uint32_t now = millis();
    for (int i = 0; i < MAX_BLE; i++) {
        if (!gBle[i].mac[0]) continue;
        if ((uint32_t)(now - gBle[i].lastSeenMs) > 10UL * 60UL * 1000UL) continue;
        if (!first) j += ",";
        first = false;
        j += F("{\"mac\":\""); j += String(gBle[i].mac);
        j += F("\",\"name\":\""); j += String(gBle[i].name);
        j += F("\",\"rssi\":"); j += String(gBle[i].rssi);
        j += F(",\"temp\":");
        j += gBle[i].hasTemp ? String(gBle[i].temp, 2) : String("null");
        j += F(",\"hum\":");
        j += gBle[i].hasHum ? String(gBle[i].hum) : String("null");
        j += F(",\"batt\":");
        j += gBle[i].hasBatt ? String(gBle[i].batt) : String("null");
        j += "}";
    }
    j += "]";
    server.send(200, "application/json; charset=utf-8", j);
}

static bool gNeedWifiReconnect = false;
static bool gNeedFullRedraw = true;

static void handleApply()
{
    if (server.hasArg("bright")) {
        gCfg.brightness = constrain(server.arg("bright").toInt(), 0, 255);
        dma_display->setBrightness8((uint8_t)gCfg.brightness);
    }
    if (server.hasArg("design")) {
        int nd = constrain(server.arg("design").toInt(), 0, 3);
        if (nd != gCfg.design) {
            gCfg.design = nd;
            gNeedFullRedraw = true;
        }
    }
    server.send(200, "application/json", F("{\"ok\":true}"));
}

static void handleSave()
{
    bool wifiChanged = false;
    if (server.hasArg("ssid")) {
        String s = server.arg("ssid");
        if (s != String(gCfg.ssid)) wifiChanged = true;
        strlcpy(gCfg.ssid, s.c_str(), sizeof(gCfg.ssid));
    }
    if (server.hasArg("pass")) {
        String s = server.arg("pass");
        if (s != String(gCfg.pass)) wifiChanged = true;
        strlcpy(gCfg.pass, s.c_str(), sizeof(gCfg.pass));
    }
    if (server.hasArg("lat")) gCfg.lat = server.arg("lat").toFloat();
    if (server.hasArg("lon")) gCfg.lon = server.arg("lon").toFloat();
    if (server.hasArg("tz")) gCfg.tz = server.arg("tz").toInt();
    if (server.hasArg("bright")) gCfg.brightness = constrain(server.arg("bright").toInt(), 0, 255);
    if (server.hasArg("design")) gCfg.design = constrain(server.arg("design").toInt(), 0, 3);
    if (server.hasArg("useble")) gCfg.useBle = (server.arg("useble") == "1");
    if (server.hasArg("smac")) {
        String s = server.arg("smac"); s.trim(); s.toUpperCase();
        strlcpy(gCfg.sensorMac, s.c_str(), sizeof(gCfg.sensorMac));
    }
    saveConfig();
    dma_display->setBrightness8((uint8_t)gCfg.brightness);
    gNeedFullRedraw = true;
    if (wifiChanged) gNeedWifiReconnect = true;
    configTime((long)gCfg.tz * 3600L, 0, "pool.ntp.org", "time.google.com");
    gNeedWeather = true;
    server.send(200, "application/json", F("{\"ok\":true}"));
}

/* ---------------- Сеть / BLE init ---------------- */
static uint32_t gLastWifiTry = 0;
static bool gWifiWasConnected = false;
static bool gTimeSynced = false;

static void startSta()
{
    if (!gCfg.ssid[0]) return;
    WiFi.begin(gCfg.ssid, gCfg.pass);
    gLastWifiTry = millis();
    Serial.printf("WiFi STA: connecting to %s...\n", gCfg.ssid);
}

void setup()
{
    Serial.begin(115200);
    delay(200);
    Serial.println();
    Serial.println(F("=== PanelClock 80x40 (AP config + designs + BLE + battery) ==="));

    loadConfig();

    /* панель */
    HUB75_I2S_CFG::i2s_pins _pins = {25, 26, 27, 14, 12, 13, 23, 19, 5, 17, 32, 4, 15, 16};
    auto mxconfig = VirtualDisplay::makeDMAConfig(PANEL_RES_X, PANEL_RES_Y, 1, 1, _pins);
    mxconfig.clkphase = false;
    dma_display = new MatrixPanel_I2S_DMA(mxconfig);
    if (!dma_display->begin()) {
        Serial.println(F("ERROR: display->begin() failed"));
        while (true) delay(1000);
    }
    dma_display->setBrightness8((uint8_t)gCfg.brightness);
    dma_display->clearScreen();
    panel = new VirtualDisplay(*dma_display, mxconfig);
    initColors();

    /* АЦП батареи */
    pinMode(BATT_ADC_PIN, INPUT);
    analogSetPinAttenuation(BATT_ADC_PIN, ADC_11db);
    readBattery();

    drawStatus("START...");

    /* BLE-стек инициализируем ДО Wi-Fi (иначе coex_core_enable abort в core 2.0.17) */
    Serial.println(F("BLE init..."));
    BLEDevice::init("PanelClock");
    gBleScan = BLEDevice::getScan();
    gBleScan->setActiveScan(true);
    gBleScan->setInterval(100);
    gBleScan->setWindow(80);
    Serial.println(F("BLE scan ready"));

    /* Wi-Fi AP + STA */
    WiFi.persistent(false);
    WiFi.mode(WIFI_AP_STA);
    WiFi.setSleep(true); /* обязательно true при совместной работе с BLE */
    bool apOk = WiFi.softAP(AP_SSID, AP_PASS);
    Serial.printf("AP %s: %s, IP %s\n", AP_SSID, apOk ? "OK" : "FAIL", WiFi.softAPIP().toString().c_str());
    startSta();

    /* captive portal: любой домен в AP резолвим на 192.168.4.1 */
    dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
    dnsServer.start(53, "*", WiFi.softAPIP());

    /* mDNS: http://led.local (в домашней сети и по AP) */
    if (MDNS.begin("led")) {
        MDNS.addService("http", "tcp", 80);
        Serial.println(F("mDNS: http://led.local"));
    } else {
        Serial.println(F("mDNS start failed"));
    }

    /* веб-сервер */
    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/ble", HTTP_GET, handleBle);
    server.on("/api/apply", HTTP_GET, handleApply);
    server.on("/save", HTTP_POST, handleSave);
    server.onNotFound([]() {
        if (server.uri().startsWith("/api/")) {
            server.send(404, "application/json", F("{\"ok\":false}"));
        } else {
            /* captive portal probe (/generate_204, /hotspot-detect.html, /connecttest.txt и т.п.) */
            server.sendHeader("Location", "http://192.168.4.1/", true);
            server.send(302, "text/plain", "");
        }
    });
    server.begin();

    drawStatus("WIFI...");
}

void loop()
{
    server.handleClient();
    dnsServer.processNextRequest();

    /* Wi-Fi reconnect */
    if (gNeedWifiReconnect) {
        gNeedWifiReconnect = false;
        WiFi.disconnect();
        delay(100);
        startSta();
        gTimeSynced = false;
        gWifiWasConnected = false;
    }
    bool wifiOk = (WiFi.status() == WL_CONNECTED);
    if (wifiOk && !gWifiWasConnected) {
        gWifiWasConnected = true;
        Serial.print("WiFi connected, IP: "); Serial.println(WiFi.localIP());
        configTime((long)gCfg.tz * 3600L, 0, "pool.ntp.org", "time.google.com");
        gTimeSynced = false;
        gNeedWeather = true;
        gWeatherTryMs = 0;
        gNeedFullRedraw = true;
    } else if (!wifiOk && gWifiWasConnected) {
        gWifiWasConnected = false;
        Serial.println("WiFi lost");
    }
    if (!wifiOk && gCfg.ssid[0] && millis() - gLastWifiTry > 15000UL) {
        startSta();
    }

    /* BLE-скан раз в 8 с (экран не трогаем, пока данные не изменились) */
    if (millis() - gLastBleScanMs > 8000UL) {
        gLastBleScanMs = millis();
        scanBle();
    }

    /* Погода */
    uint32_t nowMs = millis();
    if ((wifiOk && gNeedWeather) ||
        (wifiOk && gWeather.valid && nowMs - gWeatherTryMs > 10UL * 60UL * 1000UL) ||
        (wifiOk && !gWeather.valid && nowMs - gWeatherTryMs > 60UL * 1000UL)) {
        gWeatherTryMs = nowMs;
        gNeedWeather = false;
        fetchWeather();
    }

    /* Батарея раз в 5 с */
    static uint32_t lastBattMs = 0;
    if (nowMs - lastBattMs > 5000UL) {
        lastBattMs = nowMs;
        readBattery();
    }

    /* Время */
    if (wifiOk && !gTimeSynced) {
        struct tm t;
        if (getLocalTime(&t, 5) && t.tm_year >= 124) {
            gTimeSynced = true;
            gNeedFullRedraw = true;
            Serial.println("NTP synced");
        }
    }

    struct tm now;
    bool timeOk = getLocalTime(&now, 5) && now.tm_year >= 124;
    if (!timeOk) {
        static uint32_t lastWaitDraw = 0;
        if (nowMs - lastWaitDraw > 2000) {
            lastWaitDraw = nowMs;
            drawStatus(wifiOk ? "SYNC..." : "WIFI...");
        }
        delay(15);
        return;
    }

    /* Отрисовка: только изменившиеся области, без полного fillScreen */
    static int lastHour = -1, lastMin = -1, lastSec = -1, lastDesign = -1;
    static int lastColon = -1, lastTile = -1, lastDay = -1, lastBattShown = -1;
    static DisplayInfo prevInfo;
    static bool havePrev = false;

    DisplayInfo d = collectInfo();
    bool minuteChanged = (now.tm_hour != lastHour || now.tm_min != lastMin);
    bool dayChanged = (d.t.tm_mday != lastDay);
    bool designChanged = (gCfg.design != lastDesign);
    bool dataChanged = !havePrev || !sameValues(prevInfo, d) || (gBattPct != lastBattShown);

    if (gNeedFullRedraw || designChanged) {
        /* полная перерисовка только при смене дизайна/настроек/после SYNC */
        gNeedFullRedraw = false;
        lastDesign = gCfg.design;
        lastHour = now.tm_hour; lastMin = now.tm_min; lastDay = d.t.tm_mday;
        redrawAll(true);
        prevInfo = d; havePrev = true; lastBattShown = gBattPct;
        lastColon = -1; lastTile = -1;
        if (gCfg.design == 3 && d.timeValid) { lastSec = now.tm_sec; drawSecondsBar(now.tm_sec); }
    } else if (minuteChanged || dayChanged) {
        lastHour = now.tm_hour; lastMin = now.tm_min; lastDay = d.t.tm_mday;
        if (gCfg.design == 2) {
            drawWeatherTop(d);
        } else {
            drawTimeBig(now.tm_hour, now.tm_min, gCfg.design == 3 ? COL_CYAN : COL_WHITE);
            drawColonBig(true);
            if (dayChanged) redrawBottomOnly(d);
        }
        prevInfo = d; havePrev = true;
    } else if (dataChanged) {
        /* изменились погода/датчик/батарея — перерисовать только данные */
        if (gCfg.design == 2) {
            drawWeatherCenter(d);
            drawWeatherBottom(d);
        } else {
            redrawBottomOnly(d);
        }
        prevInfo = d; havePrev = true; lastBattShown = gBattPct;
    }

    if (gCfg.design == 0 || gCfg.design == 1 || gCfg.design == 3) {
        /* двоеточие не мигает; плитка Classic раз в 5 с — только правая часть */
        if (gCfg.design == 0) {
            int tile = (int)((millis() / 5000UL) % 4UL);
            if (tile != lastTile) {
                lastTile = tile;
                if (d.timeValid) drawClassicTile(d, tile);
            }
        }
        if (gCfg.design == 3 && now.tm_sec != lastSec) {
            lastSec = now.tm_sec;
            drawSecondsBar(now.tm_sec);
        }
    }

    delay(15);
}
