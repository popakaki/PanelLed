/*
 * MC1368C — 16-разрядный 7-сегментный ЖК (Holtek HT1621) -> ESP32-C3 Super Mini
 *
 * РАЗЪЁМ МОДУЛЯ: 6 контактов, контакт 1 — квадратная площадка.
 *   1 VDD   2 VLCD   3 VSS   4 DATA   5 WR   6 CS
 *   Источник: README библиотеки MC1368c-multi (github.com/Ali-Shakir/avr,
 *   порт библиотеки iarduino для этого модуля).
 *
 * ПОДКЛЮЧЕНИЕ:
 *   1 VDD  -> 3V3          2 VLCD -> 3V3 (контраст; см. README)
 *   3 VSS  -> GND          4 DATA -> GPIO7
 *   5 WR   -> GPIO6        6 CS   -> GPIO5
 *
 * КОМАНДЫ В МОНИТОРЕ ПОРТА (115200, строка + Enter):
 *   a            - все сегменты (главный тест: экран темнеет целиком)
 *   c            - очистить
 *   s            - скан: 128 шагов по одному сегменту, в порт SEG/COM
 *   d            - демо: "0123456789ABCDEF"
 *   e            - все 10 значков
 *   t            - мигание
 *   p <seg> <com>- один сегмент (seg 0..31, com 0..3)
 *   m <seg> <hex>- 4 бита COM0..COM3 в SEG
 *   y <pos> <hex>- байт цифры в позицию (hex 0..FF)
 *   o <pos> <0|1>- значок в позиции
 *   i            - инициализация заново
 *   h            - справка
 */

#include <Arduino.h>
#include <string.h>
#include "esp_sleep.h"
#include <WiFi.h>
#include <WebServer.h>

// ======================= НАСТРОЙКИ =======================
#define PIN_CS      5
#define PIN_WR      6
#define PIN_DATA    7
#define PIN_LED     8   // встроенный светодиод платы (активный низкий, "-" = горит)
#define HT_DELAY_US 2
#define SLIDE_MS    5000   // задержка на смену экрана в режиме 'f'

// ======================= Wi-Fi ===========================
// Точка доступа, которую видно с телефона/ноутбука.
// После прошивки: в списке сетей появится AP_SSID, пароль AP_PASS,
// веб-страница — http://192.168.4.1 (у ESP32-C3 это адрес по умолчанию).
#define AP_SSID "MC1368C"      // имя сети
#define AP_PASS "12345678"     // пароль, минимум 8 символов

// Если нужно, чтобы модуль ещё и подключался к домашней сети (роутеру),
// впишите SSID/пароль ниже. Оставьте "" — будет только точка доступа.
#define STA_SSID ""
#define STA_PASS ""

// Если после 'a' картинка «зеркальная» внутри разрядов (сегменты перепутаны
// местами) — поменяй на 1. Если разряды идут справа налево — HT_POS_REVERSED 1.
#define HT_NIBBLE_REVERSED 0
#define HT_POS_REVERSED    0

// ======================= HT1621 ==========================
#define HT_SYSDIS 0x00
#define HT_SYSEN  0x02
#define HT_LCDOFF 0x04
#define HT_LCDON  0x06
#define HT_WDTDIS 0x0A
#define HT_RC256  0x30
#define HT_BIAS   0x52   // 1/3 bias, 1/4 duty (4 COM) — как в библиотеке MC1368c

static uint8_t ram[32];  // ram[SEG] бит b = COM b
static char gText[17];   // что сейчас выведено как текст (для веб-страницы)

static inline void htPause() { delayMicroseconds(HT_DELAY_US); }

static void htBits(uint8_t data, uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    digitalWrite(PIN_WR, LOW);
    htPause();
    digitalWrite(PIN_DATA, (data & 0x80) ? HIGH : LOW);
    digitalWrite(PIN_WR, HIGH);
    htPause();
    data <<= 1;
  }
}

static void htCmd(uint8_t cmd) {
  digitalWrite(PIN_CS, LOW);
  htBits(0x80, 4);      // "100" + 0
  htBits(cmd, 8);
  digitalWrite(PIN_CS, HIGH);
  htPause();
}

// ОЗУ HT1621: 32 адреса по 4 бита. Адрес инкрементируется КАЖДЫЕ 4 БИТА,
// поэтому каждый элемент ram[] передаётся ровно 4 битами (старший вперёд).
static void htFlush() {
  digitalWrite(PIN_CS, LOW);
  htBits(0xA0, 3);      // "101" = WRITE
  htBits(0x00, 6);      // адрес 0 (addr << 2)
  for (uint8_t i = 0; i < 32; i++) htBits((uint8_t)(ram[i] << 4), 4);
  digitalWrite(PIN_CS, HIGH);
  htPause();
}

static void htInit() {
  pinMode(PIN_CS, OUTPUT);
  pinMode(PIN_WR, OUTPUT);
  pinMode(PIN_DATA, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  digitalWrite(PIN_WR, HIGH);
  digitalWrite(PIN_DATA, LOW);

  htCmd(HT_SYSEN);
  htCmd(HT_RC256);   // внутренний RC-генератор 256 кГц
  htCmd(HT_BIAS);
  htCmd(HT_LCDON);
  delay(10);
}

// ---------- энергосбережение ----------
// ЖК-сон: гасим смещение и генератор. ОЗУ HT1621 статическое — картинка
// восстанавливается после пробуждения без перерисовки.
static void htSleep() {
  htCmd(HT_LCDOFF);
  htCmd(HT_SYSDIS);
}

static void htWake() {
  htCmd(HT_RC256);
  htCmd(HT_SYSEN);
  htCmd(HT_LCDON);
  htFlush();
}

// ---------- карта разрядов и значков ----------
// Байт разряда (как в библиотеке MC1368c): бит7 = значок/точка, 6=E, 5=F, 4=A,
// 3=D, 2=C, 1=G, 0=B. Первые 4 бита идут в SEG 2i, вторые 4 — в SEG 2i+1.
static inline uint8_t htRev4(uint8_t v) {
  v = (uint8_t)(((v & 0x5) << 1) | ((v & 0xA) >> 1));
  v = (uint8_t)(((v & 0x3) << 2) | ((v & 0xC) >> 2));
  return v;
}
// флаги раскладки (по умолчанию — из #define выше, но можно менять на ходу)
static bool gNibRev = (HT_NIBBLE_REVERSED != 0);
static bool gPosRev = (HT_POS_REVERSED != 0);

static inline uint8_t htNib(uint8_t v) { return gNibRev ? htRev4(v) : v; }
static inline uint8_t htIconBit() { return gNibRev ? 0 : 3; }
static inline uint8_t htPos(uint8_t i) { return gPosRev ? (uint8_t)(15 - i) : i; }

static const uint8_t FONT[38] = {
  0x7D, 0x05, 0x5B, 0x1F, 0x27, 0x3E, 0x7E, 0x15, 0x7F, 0x3F, // 0..9
  0x77, 0x6E, 0x78, 0x4F, 0x7A, 0x72, 0x7C, 0x67, 0x05, 0x4D, // A..J
  0x63, 0x68, 0x54, 0x46, 0x7D, 0x73, 0x37, 0x42, 0x3E, 0x6A, // K..T
  0x6D, 0x4C, 0x5C, 0x65, 0x2F, 0x59,                         // U..Z
  0x02, 0x00                                                  // '-', ' '
};

static uint8_t htGlyph(char c) {
  if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
  if (c >= 'A' && c <= 'Z') return (uint8_t)(10 + (c - 'A'));
  if (c >= 'a' && c <= 'z') return (uint8_t)(10 + (c - 'a'));
  if (c == '-') return 36;
  return 37;
}

static void htDigitByte(uint8_t pos, uint8_t b) {
  if (pos > 15) return;
  pos = htPos(pos);
  ram[2 * pos]     = htNib((b >> 4) & 0x0F);
  ram[2 * pos + 1] = htNib(b & 0x0F);
}

static void htIcon(uint8_t pos, bool on) {
  if (pos > 15) return;
  pos = htPos(pos);
  if (on) ram[2 * pos] |= (uint8_t)(1u << htIconBit());
  else    ram[2 * pos] &= (uint8_t)~(1u << htIconBit());
}

static void htText(const char *s) {
  memset(ram, 0x00, sizeof(ram));
  for (uint8_t i = 0; i < 16 && s[i]; i++) htDigitByte(i, FONT[htGlyph(s[i])]);
  htFlush();
}

// ---------- автоперебор вариантов раскладки (nibble x позиции) ----------
static bool     gVarMode = false;
static uint8_t  gVarIdx  = 0;
static uint32_t gVarT    = 0;

static void htShowVariant(uint8_t idx, bool printIt) {
  gNibRev = (idx & 1) != 0;
  gPosRev = (idx & 2) != 0;
  htText("0123456789ABCDEF");
  if (printIt) {
    Serial.printf("variant %u/4: COM-биты=%s, разряды=%s\n", (unsigned)(idx + 1),
                  gNibRev ? "reverse" : "normal", gPosRev ? "reverse" : "normal");
  }
}

// значки физически сидят в позициях 0,2,3,5,6,7,10,11,13,15
static const uint8_t ICON_POS[10] = {0, 2, 3, 5, 6, 7, 10, 11, 13, 15};

static void htAllIcons(bool on) {
  for (uint8_t i = 0; i < 10; i++) htIcon(ICON_POS[i], on);
  htFlush();
}

static void htAll(bool on) {
  memset(ram, on ? 0x0F : 0x00, sizeof(ram));
  htFlush();
}

// ---------- показ всего набора символов страницами ----------
static const uint8_t PAGE_START[3] = {0, 16, 32};   // индексы в FONT
static const uint8_t PAGE_LEN[3]   = {16, 16, 6};

static char htGlyphChar(uint8_t idx) {
  if (idx < 10) return (char)('0' + idx);
  if (idx < 36) return (char)('A' + (idx - 10));
  return (idx == 36) ? '-' : ' ';
}

static void htShowGlyphs(uint8_t start, uint8_t count) {
  memset(ram, 0x00, sizeof(ram));
  for (uint8_t i = 0; i < count && i < 16; i++) {
    uint8_t b = FONT[start + i];
    uint8_t p = htPos(i);
    ram[2 * p]     = htNib((b >> 4) & 0x0F);
    ram[2 * p + 1] = htNib(b & 0x0F);
  }
  htFlush();
}

static void htShowPage(uint8_t page, bool printIt) {
  uint8_t s = PAGE_START[page], n = PAGE_LEN[page];
  htShowGlyphs(s, n);
  if (printIt) {
    Serial.printf("page %u: ", page);
    for (uint8_t i = 0; i < n; i++) Serial.print(htGlyphChar(s + i));
    Serial.println();
  }
}

// слайд-шоу: страницы 0-9A-F, G-V, W-Z- и пробел
static bool     gSlide  = false;
static uint8_t  gPage   = 0;
static uint32_t gSlideT = 0;

// Показать текст на ЖК (и запомнить его для веб-страницы).
// Допустимые знаки: 0-9, A-Z (a-z приводятся к верхнему), '-', пробел.
static void showText(const char *s) {
  char buf[17];
  uint8_t n = 0;
  for (uint8_t i = 0; s[i] && n < 16; i++) {
    char c = s[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-' || c == ' ';
    buf[n++] = ok ? c : ' ';
  }
  buf[n] = 0;
  gSlide   = false;
  gVarMode = false;
  htText(buf);
  memcpy(gText, buf, (size_t)n + 1);
  Serial.printf("text: %s\n", gText);
}

static void htScan() {
  Serial.println(F("Скан: записывай, что загорается -> SEG/COM"));
  for (uint8_t s = 0; s < 32; s++) {
    for (uint8_t c = 0; c < 4; c++) {
      memset(ram, 0x00, sizeof(ram));
      ram[s] = (uint8_t)(1u << c);
      htFlush();
      Serial.printf("SEG=%2u COM=%u\n", s, c);
      delay(400);
    }
  }
  Serial.println(F("Скан закончен."));
}

static void help() {
  Serial.println(F("--- MC1368C / HT1621 ---"));
  Serial.println(F("a все   c очистить   t мигание   s скан 128 шагов"));
  Serial.println(F("d демо 0123456789ABCDEF      e все значки"));
  Serial.println(F("f все символы шрифта страницами (0-9A-F / G-V / W-Z- )"));
  Serial.println(F("v автоперебор 4 раскладок: COM-биты x порядок разрядов"));
  Serial.println(F("p <seg> <com>   m <seg> <hex4>   y <pos> <hex8>   o <pos> <0|1>"));
  Serial.println(F("z сон ЖК   w пробуждение ЖК   Z сон ЖК + deep sleep 20 с"));
  Serial.println(F("n Wi-Fi   x скан Wi-Fi   l мигнуть светодиодом"));
  Serial.println(F("i init   h справка"));
}

// ======================= Wi-Fi / HTTP ===================
static WebServer server(80);

static void handleRoot() {
  String h;
  h.reserve(1800);
  h += F("<!doctype html><meta charset='utf-8'>"
         "<meta name='viewport' content='width=device-width,initial-scale=1'>"
         "<title>MC1368C</title><style>"
         "body{font:16px system-ui,Arial,sans-serif;background:#111;color:#eee;margin:0;padding:16px}"
         "h1{font-size:20px;margin:0 0 10px}"
         "#t{font:700 28px ui-monospace,Consolas,monospace;letter-spacing:3px;color:#7cf;word-break:break-all}"
         "#s{color:#98a;font-size:13px;margin-top:6px}"
         "input{width:100%;box-sizing:border-box;padding:10px;font:700 20px ui-monospace,Consolas,monospace;"
         "text-transform:uppercase;background:#0c0c0e;color:#eee;border:1px solid #3a3a40;border-radius:8px}"
         "button{margin:8px 6px 0 0;padding:10px 12px;border-radius:10px;border:1px solid #3a3a40;"
         "background:#26262b;color:#eee;font-size:15px}</style>"
         "<h1>MC1368C — индикатор</h1>"
         "<div>На экране: <b id='t'>—</b></div><div id='s'></div>"
         "<p><input id='i' maxlength='16' placeholder='ТЕКСТ 0-16 ЗНАКОВ' autocomplete='off'>"
         "<button onclick='tx()'>Показать</button></p>"
         "<p><button onclick=\"c('a')\">Все сегменты</button>"
         "<button onclick=\"c('c')\">Очистить</button>"
         "<button onclick=\"c('d')\">Демо 0-F</button>"
         "<button onclick=\"c('e')\">Значки</button>"
         "<button onclick=\"c('f')\">Слайд-шоу</button>"
         "<button onclick=\"c('i')\">Init</button></p>"
         "<div style='color:#98a;font-size:13px'>Сеть: ");
  h += AP_SSID;
  h += F(" · http://");
  h += WiFi.softAPIP().toString();
  h += F("</div><script>"
        "const T=document.getElementById('t'),I=document.getElementById('i'),S=document.getElementById('s');"
        "async function up(){try{const j=await (await fetch('/api/status')).json();"
        "T.textContent=j.text||'—';S.textContent=(j.slide?'слайд-шоу':'текст')+' · '+j.ip;"
        "if(document.activeElement!==I)I.value=j.text||''}catch(e){}}"
        "async function tx(){await fetch('/api/text?t='+encodeURIComponent(I.value));up()}"
        "async function c(x){await fetch('/api/cmd?c='+x);up()}"
        "up();setInterval(up,3000);"
        "</script>");
  Serial.printf("HTTP %s from %s\n", server.uri().c_str(),
                server.client().remoteIP().toString().c_str());
  server.send(200, "text/html; charset=utf-8", h);
}

static void handleStatus() {
  String j;
  j.reserve(160);
  j += F("{\"text\":\"");
  j += gText;
  j += F("\",\"slide\":");
  j += gSlide ? F("true") : F("false");
  j += F(",\"ip\":\"");
  j += WiFi.softAPIP().toString();
  j += F("\",\"sta\":\"");
  if (WiFi.status() == WL_CONNECTED) j += WiFi.localIP().toString();
  j += F("\"}");
  server.send(200, "application/json; charset=utf-8", j);
}

static void handleText() {
  String t = server.hasArg("t") ? server.arg("t") : String();
  showText(t.c_str());
  server.send(200, "application/json", String(F("{\"ok\":true}")));
}

static void handleCmd() {
  String c = server.hasArg("c") ? server.arg("c") : String();
  char ch = c.length() ? c.charAt(0) : 0;
  switch (ch) {
    case 'a': htAll(true); break;
    case 'c': htAll(false); break;
    case 'd': showText("0123456789ABCDEF"); break;
    case 'e': htAllIcons(true); break;
    case 'f': gSlide = true; gPage = 0; gSlideT = millis(); htShowPage(0, true); break;
    case 'v': gVarMode = true; gVarIdx = 0; gVarT = millis(); htShowVariant(0, true); break;
    case 'i': htInit(); break;
    default: server.send(400, "application/json", String(F("{\"ok\":false}"))); return;
  }
  server.send(200, "application/json", String(F("{\"ok\":true}")));
}

static void wifiStart() {
  WiFi.persistent(false);
  bool useSta = (strlen(STA_SSID) > 0);
  WiFi.mode(useSta ? WIFI_AP_STA : WIFI_AP);

  bool apOk = WiFi.softAP(AP_SSID, AP_PASS);
  Serial.println();
  Serial.println(F("=== Wi-Fi ==="));
  if (apOk) {
    Serial.printf("AP: %s   пароль: %s\n", AP_SSID, AP_PASS);
    Serial.printf("Открыть в браузере: http://%s\n", WiFi.softAPIP().toString().c_str());
  } else {
    Serial.println(F("AP НЕ поднялся! Проверьте AP_SSID/AP_PASS (пароль 8+ символов)."));
  }
  if (useSta) {
    Serial.printf("STA: подключаюсь к \"%s\"...\n", STA_SSID);
    WiFi.begin(STA_SSID, STA_PASS);
  } else {
    Serial.println(F("STA: не настроено (работает только точка доступа)."));
  }

  server.on("/", handleRoot);
  server.on("/index.html", handleRoot);
  server.on("/api/status", handleStatus);
  server.on("/api/text", handleText);
  server.on("/api/cmd", handleCmd);
  server.onNotFound([]() {
    // Всё, кроме /api/..., отдаём страницей: браузеры часто просят /favicon.ico и т.п.
    if (server.uri().startsWith("/api/")) {
      server.send(404, "application/json", String(F("{\"ok\":false}")));
    } else {
      handleRoot();
    }
  });
  server.begin();
  Serial.println(F("HTTP-сервер запущен, порт 80. Команда 'n' — состояние Wi-Fi."));
}

void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);   // светодиод выключен (активный низкий)
  htInit();
  Serial.println();
  Serial.println(F("MC1368C / HT1621 on ESP32-C3 Super Mini"));
  Serial.println(F("Питание 3.3 В. Тест: 'a' - все сегменты."));
  help();
  htAll(true);
  delay(1500);   // достаточно долго, чтобы увидеть «всё тёмное» после RESET
  htAll(false);

  // при включении сразу показываем всю таблицу символов, экран меняется каждые SLIDE_MS
  gSlide = true;
  gPage  = 0;
  gSlideT = millis();
  htShowPage(0, true);

  wifiStart();   // точка доступа AP_SSID + веб-страница на 192.168.4.1
}

void loop() {
  static char line[48];
  static uint8_t len = 0;

  server.handleClient();

  // сообщаем в монитор, когда телефон подключился/отключился от точки доступа
  static uint8_t lastClients = 0;
  uint8_t clients = (uint8_t)WiFi.softAPgetStationNum();
  if (clients != lastClients) {
    lastClients = clients;
    Serial.printf("Wi-Fi клиентов: %u\n", clients);
  }

  // «сердцебиение»: короткая вспышка встроенного светодиода раз в 2 с
  digitalWrite(PIN_LED, (millis() % 2000) < 80 ? LOW : HIGH);

  if (gVarMode && (uint32_t)(millis() - gVarT) > 3000) {
    gVarT = millis();
    gVarIdx = (uint8_t)((gVarIdx + 1) % 4);
    htShowVariant(gVarIdx, true);
  }

  if (gSlide && (uint32_t)(millis() - gSlideT) > SLIDE_MS) {
    gSlideT = millis();
    gPage = (uint8_t)((gPage + 1) % 3);
    htShowPage(gPage, true);
  }

  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch == '\n') {
      line[len] = 0;
      char cmd = line[0];
      int a = 0, b = 0;
      int n = sscanf(line + 1, "%d %d", &a, &b);
      switch (cmd) {
        case 'a': htAll(true);  Serial.println(F("all on")); break;
        case 'c': htAll(false); Serial.println(F("clear"));  break;
        case 's': htScan(); break;
        case 'd': showText("0123456789ABCDEF"); Serial.println(F("demo")); break;
        case 'f': gSlide = true; gPage = 0; gSlideT = millis(); htShowPage(0, true); break;
        case 'v': gVarMode = true; gVarIdx = 0; gVarT = millis(); htShowVariant(0, true); break;
        case 'e': htAllIcons(true);  Serial.println(F("icons on")); break;
        case 't': for (int k = 0; k < 6; k++) { htAll(true); delay(400); htAll(false); delay(250); } break;
        case 'b':
          Serial.println(F("Медленное мигание всех сегментов: 12 раз"));
          for (int k = 0; k < 12; k++) {
            htAll(true);  delay(700);
            htAll(false); delay(700);
          }
          Serial.println(F("готово"));
          break;
        case 'p': if (n >= 2) { memset(ram, 0, sizeof(ram)); if (a >= 0 && a < 32 && b >= 0 && b < 4) ram[a] = (uint8_t)(1u << b); htFlush();
                                Serial.printf("SEG=%d COM=%d\n", a, b); } break;
        case 'm': if (n >= 2) { if (a >= 0 && a < 32) ram[a] = (uint8_t)(b & 0x0F); htFlush();
                                Serial.printf("SEG=%d = 0x%X\n", a & 31, b & 0x0F); } break;
        case 'y': if (n >= 2) { htDigitByte((uint8_t)a, (uint8_t)b); htFlush();
                                Serial.printf("pos=%d = 0x%02X\n", a, b & 0xFF); } break;
        case 'o': if (n >= 2) { htIcon((uint8_t)a, b != 0); htFlush();
                                Serial.printf("icon %d = %d\n", a, b ? 1 : 0); } break;
        case 'i': htInit(); Serial.println(F("init")); break;
        case 'l':
          for (int k = 0; k < 5; k++) {
            digitalWrite(PIN_LED, LOW);  delay(120);
            digitalWrite(PIN_LED, HIGH); delay(180);
          }
          Serial.println(F("LED blink x5"));
          break;
        case 'n':
          Serial.printf("AP: %s   IP: %s   клиентов: %u\n", AP_SSID,
                        WiFi.softAPIP().toString().c_str(),
                        (unsigned)WiFi.softAPgetStationNum());
          Serial.printf("     канал: %d   MAC AP: %s   TX: %d dBm\n",
                        WiFi.channel(), WiFi.softAPmacAddress().c_str(), WiFi.getTxPower());
          if (WiFi.status() == WL_CONNECTED)
            Serial.printf("STA: %s   IP: %s   RSSI: %d dBm\n", STA_SSID,
                          WiFi.localIP().toString().c_str(), WiFi.RSSI());
          else
            Serial.println(F("STA: не подключено (только точка доступа)"));
          break;
        case 'x': {
          Serial.println(F("Скан Wi-Fi (STA), пара секунд..."));
          WiFi.mode(WIFI_AP_STA);
          int found = WiFi.scanNetworks(false, false);
          Serial.printf("найдено сетей: %d\n", found);
          for (int i = 0; i < found && i < 20; i++)
            Serial.printf("  %2d) '%s'  %d dBm  канал %d\n", i + 1,
                          WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i));
          WiFi.scanDelete();
          WiFi.mode(WIFI_AP);
          Serial.printf("AP канал %d, TX %d dBm\n", WiFi.channel(), WiFi.getTxPower());
          break;
        }
        case 'z': htSleep(); Serial.println(F("LCD sleep: SYS DIS (единицы мкА)")); break;
        case 'w': htWake();  Serial.println(F("LCD wake: картинка из ОЗУ")); break;
        case 'Z':
          htSleep();
          Serial.println(F("LCD sleep + ESP32 deep sleep на 20 с (проснётся сам)"));
          Serial.flush();
          esp_sleep_enable_timer_wakeup(20ULL * 1000000ULL);
          esp_deep_sleep_start();
          break;
        case 'h': help(); break;
        default: if (len) Serial.println(F("? h - справка")); break;
      }
      len = 0;
    } else if (len < sizeof(line) - 1) {
      line[len++] = ch;
    }
  }
}
