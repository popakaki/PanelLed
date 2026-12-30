#include <Arduino.h>
#include <WiFi.h>

void setup() {
    Serial.begin(115200);
    delay(1200);
    WiFi.persistent(false);
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    delay(100);
    bool ok = WiFi.softAP("TESTAP", "12345678", 6, 0, 8);
    WiFi.setTxPower(WIFI_POWER_19_5dBm);
    Serial.printf("softAP=%d SSID=%s IP=%s ch=%d tx=%d\n", (int)ok,
                  WiFi.softAPSSID().c_str(), WiFi.softAPIP().toString().c_str(),
                  (int)WiFi.channel(), (int)WiFi.getTxPower());
}

void loop() {
    static uint32_t t = 0;
    if ((uint32_t)(millis() - t) > 5000u) {
        t = millis();
        Serial.printf("clients=%u heap=%lu\n", (unsigned)WiFi.softAPgetStationNum(),
                      (unsigned long)ESP.getFreeHeap());
    }
    delay(50);
}