#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHTesp.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";
const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
#define TOPIC_BASE "tkhtnhung/thieu/lab3_smartfarm"

const char* T_STATUS = TOPIC_BASE "/status";
const char* T_ALERT  = TOPIC_BASE "/alert";
const char* T_ONLINE = TOPIC_BASE "/online";
const char* T_CMD    = TOPIC_BASE "/cmd";

#define PIN_DHT   15
#define PIN_SOIL  34
#define PIN_LDR   32
#define PIN_TRIG   5
#define PIN_ECHO  18
#define PIN_BZ    14

#define RL_PUMP   23
#define RL_MIST   19
#define RL_FAN    26
#define RL_LIGHT  25

WiFiClient net;
PubSubClient mqtt(net);
DHTesp dht;
LiquidCrystal_I2C lcd(0x27, 20, 4);

struct Device { const char* key; uint8_t pin; bool on; };
Device devs[] = {
  {"pump",  RL_PUMP,  false},
  {"mist",  RL_MIST,  false},
  {"fan",   RL_FAN,   false},
  {"light", RL_LIGHT, false}
};
enum { D_PUMP, D_MIST, D_FAN, D_LIGHT };

bool autoMode = true;
float soilMin = 35.0, soilMax = 75.0; // Ngưỡng tưới tự động (%)
float tempMax = 34.0, luxMin  = 250.0;
const float TANK_H = 150.0;           // Chiều cao bồn nước (cm)

float temp = 0, hum = 0, soil = 0, lux = 0, waterLvl = 100;
uint32_t tSensor = 0, tDht = 0, tPub = 0, tLcd = 0, tRetry = 0, tAlert = 0;
String lastLcd[4] = {"", "", "", ""};

void setDev(int i, bool on) {
  if (devs[i].on == on) return;
  devs[i].on = on;
  digitalWrite(devs[i].pin, on ? HIGH : LOW);
}

void publishAlert(const char* level, const String& msg) {
  if (!mqtt.connected() || millis() - tAlert < 5000) return;
  tAlert = millis();
  JsonDocument d;
  d["level"] = level; d["msg"] = msg;
  char buf[200]; serializeJson(d, buf);
  mqtt.publish(T_ALERT, buf);
}

float readLux() {
  int a = analogRead(PIN_LDR);
  float v = a / 4095.0 * 3.3;
  if (v >= 3.29) return 0;
  float r = 2000.0 * v / (1.0 - v / 3.3);
  return r <= 0 ? 100000 : pow(50.0 * 1e3 * pow(10, 0.7) / r, 1.0 / 0.7);
}

float readWaterLevel() {
  digitalWrite(PIN_TRIG, LOW); delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 30000);
  if (us == 0) return waterLvl;
  float dist = us / 58.0;
  return constrain((TANK_H - dist) / TANK_H * 100.0, 0, 100);
}

void readSensors() {
  if (millis() - tDht >= 2000 || tDht == 0) {
    tDht = millis();
    TempAndHumidity th = dht.getTempAndHumidity();
    if (dht.getStatus() == 0) { temp = th.temperature; hum = th.humidity; }
  }
  soil = analogRead(PIN_SOIL) / 4095.0 * 100.0;
  lux = readLux();
  waterLvl = readWaterLevel();
}

void autoLogic() {
  if (waterLvl < 10.0) {
    if (devs[D_PUMP].on) setDev(D_PUMP, false);
    tone(PIN_BZ, 1800, 150);
    publishAlert("danger", "Bồn nước cạn (<10%)! Đã ngắt bơm bảo vệ.");
  }
  if (!autoMode) return;

  // Tưới tự động theo độ ẩm đất (có kiểm tra nước trong bồn)
  if (soil < soilMin && waterLvl >= 15.0) setDev(D_PUMP, true);
  else if (soil > soilMax) setDev(D_PUMP, false);

  // Làm mát & thông gió theo nhiệt độ
  setDev(D_FAN, temp >= tempMax);
  setDev(D_MIST, temp >= tempMax + 2.0 || hum < 45.0);

  // Đèn quang hợp khi thiếu sáng
  setDev(D_LIGHT, lux < luxMin);
}

void updateLcd() {
  auto line = [&](int r, String s) {
    while (s.length() < 20) s += ' ';
    s = s.substring(0, 20);
    if (lastLcd[r] == s) return;
    lastLcd[r] = s;
    lcd.setCursor(0, r); lcd.print(s);
  };
  line(0, String("SMART FARM ") + (autoMode ? "[AUTO]" : "[MAN] "));
  line(1, "T:" + String(temp, 1) + "C H:" + String(hum, 0) + "% D:" + String(soil, 0) + "%");
  line(2, "Lux:" + String((int)lux) + " Nuoc:" + String(waterLvl, 0) + "%");
  line(3, String("B:") + devs[D_PUMP].on + " S:" + devs[D_MIST].on +
          " Q:" + devs[D_FAN].on + " L:" + devs[D_LIGHT].on);
}

void publishStatus() {
  JsonDocument d;
  d["temp"] = round(temp * 10.0) / 10.0;
  d["hum"] = round(hum * 10.0) / 10.0;
  d["soil"] = round(soil * 10.0) / 10.0;
  d["lux"] = (int)lux;
  d["water"] = round(waterLvl * 10.0) / 10.0;
  d["autoMode"] = autoMode;
  d["soilMin"] = soilMin; d["tempMax"] = tempMax;
  JsonObject sw = d["dev"].to<JsonObject>();
  for (int i = 0; i < 4; i++) sw[devs[i].key] = devs[i].on;
  char buf[384]; serializeJson(d, buf);
  mqtt.publish(T_STATUS, buf);
}

void onMqtt(char* topic, byte* payload, unsigned int len) {
  JsonDocument d;
  if (deserializeJson(d, payload, len)) return;

  if (d["dev"].is<const char*>()) {
    autoMode = false; // Điều khiển tay sẽ tắt chế độ tự động
    const char* key = d["dev"];
    bool st = d["state"] | false;
    for (int i = 0; i < 4; i++) {
      if (strcmp(key, devs[i].key) == 0) {
        if (i == D_PUMP && st && waterLvl < 10.0) {
          publishAlert("warning", "Không thể bật bơm vì bồn cạn nước!");
        } else setDev(i, st);
      }
    }
  } else if (d["autoMode"].is<bool>()) {
    autoMode = d["autoMode"];
    if (autoMode) autoLogic();
  } else if (d["cfg"].is<JsonObject>()) {
    soilMin = d["cfg"]["soilMin"] | soilMin;
    tempMax = d["cfg"]["tempMax"] | tempMax;
    if (autoMode) autoLogic();
  }
  updateLcd();
  tPub = millis() ? millis() : 1;
  publishStatus();
}

void mqttLoop() {
  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - tRetry >= 5000) {
      tRetry = millis();
      Serial.print("[WIFI] Reconnecting... status=");
      Serial.println(WiFi.status());
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
    return;
  }
  if (!mqtt.connected()) {
    if (millis() - tRetry < 4000) return;
    tRetry = millis();
    String cid = "smartfarm-thieu-" + String((uint32_t)ESP.getEfuseMac(), HEX) + "-" + String(random(1000, 9999));
    Serial.print("[MQTT] Connecting as "); Serial.println(cid);
    if (mqtt.connect(cid.c_str(), T_ONLINE, 0, true, "0")) {
      Serial.println("[MQTT] Connected!");
      mqtt.publish(T_ONLINE, "1", true);
      mqtt.subscribe(T_CMD);
      publishStatus();
    } else {
      Serial.print("[MQTT] Failed, rc="); Serial.println(mqtt.state());
    }
    return;
  }
  mqtt.loop();
}

void setup() {
  Serial.begin(115200);
  randomSeed(micros());
  for (int i = 0; i < 4; i++) { pinMode(devs[i].pin, OUTPUT); digitalWrite(devs[i].pin, LOW); }
  pinMode(PIN_TRIG, OUTPUT); pinMode(PIN_ECHO, INPUT); pinMode(PIN_BZ, OUTPUT);
  analogReadResolution(12);
  dht.setup(PIN_DHT, DHTesp::DHT22);
  lcd.init(); lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("SMART FARM WIFI...");

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  Serial.print("[WIFI] Connecting");
  uint32_t t0 = millis();
  bool retried = false;
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) {
    delay(250);
    Serial.print(".");
    if (!retried && millis() - t0 >= 5000) {
      retried = true;
      Serial.println("\n[WIFI] Retry without channel...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\n[WIFI] Connected! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.print("\n[WIFI] Timeout, status=");
    Serial.println(WiFi.status());
  }
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(onMqtt);
  mqtt.setBufferSize(512);
  lcd.clear();
}

void loop() {
  uint32_t now = millis();
  mqttLoop();
  if (now - tSensor >= 1000) { tSensor = now; readSensors(); autoLogic(); }
  if (now - tLcd >= 1000) { tLcd = now; updateLcd(); }
  if (mqtt.connected() && (tPub == 0 || now - tPub >= 2000)) { tPub = now ? now : 1; publishStatus(); }
  delay(10);
}