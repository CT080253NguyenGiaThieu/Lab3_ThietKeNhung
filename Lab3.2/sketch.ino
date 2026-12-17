#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <MD_Parola.h>
#include <MD_MAX72xx.h>
#include <SPI.h>

const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
#define TOPIC_BASE "tkhtnhung/thieu/lab3_ledads"

const char* T_STATUS = TOPIC_BASE "/status";
const char* T_CMD    = TOPIC_BASE "/cmd";

#define HW_TYPE MD_MAX72XX::PAROLA_HW
#define MAX_DEV 4

// Biển 1 (SPI cứng) & Biển 2 (SPI mềm)
MD_Parola led1 = MD_Parola(HW_TYPE, 23, 18, 5, MAX_DEV);
MD_Parola led2 = MD_Parola(HW_TYPE, 13, 14, 15, MAX_DEV);
MD_Parola* boards[2] = { &led1, &led2 };

struct BoardState {
  const char* id;
  bool power;
  uint8_t brightness;
  uint16_t speed;
  char effect[16];
  char text[128];
};

BoardState st[2] = {
  {"LED_01", true, 5, 60, "SCROLL", "KHUYEN MAI 50% - BIEN 01"},
  {"LED_02", true, 5, 60, "SCROLL", "CHA0 MUNG QUY KHACH - BIEN 02"}
};

WiFiClient net;
PubSubClient mqtt(net);
uint32_t tPub = 0, tRetry = 0;

void applyBoard(int i) {
  boards[i]->setIntensity(st[i].brightness);
  if (!st[i].power) {
    boards[i]->displayClear();
    return;
  }
  textEffect_t ef = PA_SCROLL_LEFT;
  if (strcmp(st[i].effect, "PRINT") == 0) ef = PA_PRINT;
  else if (strcmp(st[i].effect, "BLINK") == 0) ef = PA_BLINDS;
  else if (strcmp(st[i].effect, "SCROLL_RIGHT") == 0) ef = PA_SCROLL_RIGHT;

  boards[i]->displayText(st[i].text, PA_CENTER, st[i].speed, 800, ef, ef);
  boards[i]->displayReset();
}

void publishStatus() {
  JsonDocument d;
  for (int i = 0; i < 2; i++) {
    JsonObject b = d[st[i].id].to<JsonObject>();
    b["power"] = st[i].power;
    b["brightness"] = st[i].brightness;
    b["speed"] = st[i].speed;
    b["effect"] = st[i].effect;
    b["text"] = st[i].text;
  }
  char buf[512]; serializeJson(d, buf);
  mqtt.publish(T_STATUS, buf, true);
}

void onMqtt(char* topic, byte* payload, unsigned int len) {
  JsonDocument d;
  if (deserializeJson(d, payload, len)) return;
  const char* bid = d["boardId"] | "";
  for (int i = 0; i < 2; i++) {
    if (strcmp(bid, st[i].id) != 0) continue;
    if (d["power"].is<bool>()) st[i].power = d["power"];
    if (d["brightness"].is<int>()) st[i].brightness = constrain((int)d["brightness"], 0, 15);
    if (d["speed"].is<int>()) st[i].speed = constrain((int)d["speed"], 20, 200);
    if (d["effect"].is<const char*>()) {
      strncpy(st[i].effect, d["effect"], sizeof(st[i].effect) - 1);
      st[i].effect[sizeof(st[i].effect) - 1] = '\0';
    }
    if (d["text"].is<const char*>()) {
      strncpy(st[i].text, d["text"], sizeof(st[i].text) - 1);
      st[i].text[sizeof(st[i].text) - 1] = '\0';
    }
    applyBoard(i);
    tPub = millis();
    publishStatus();
  }
}

void mqttLoop() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (!mqtt.connected()) {
    if (millis() - tRetry < 4000) return;
    tRetry = millis();
    String cid = "ledads-" + String((uint32_t)ESP.getEfuseMac(), HEX);
    if (mqtt.connect(cid.c_str())) {
      mqtt.subscribe(T_CMD);
      publishStatus();
    }
    return;
  }
  mqtt.loop();
}

void setup() {
  Serial.begin(115200);
  for (int i = 0; i < 2; i++) { boards[i]->begin(); applyBoard(i); }
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  while (WiFi.status() != WL_CONNECTED) delay(250);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(1024);
}

void loop() {
  mqttLoop();
  for (int i = 0; i < 2; i++) {
    if (st[i].power && boards[i]->displayAnimate()) boards[i]->displayReset();
  }
  if (mqtt.connected() && millis() - tPub > 5000) { tPub = millis(); publishStatus(); }
  delay(10);
}