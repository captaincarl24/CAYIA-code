#include <Wire.h>
#include "DHTesp.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

const char* WIFI_NAME  = "YOUR_WIFI_NAME";
const char* WIFI_PASS  = "YOUR_WIFI_PASSWORD";
const char* NTFY_TOPIC = "YOUR_NTFY_TOPIC";

const int MPU = 0x68;
#define BUZZER      13
#define BUTTON       0
#define EXT_BUTTON  18
#define DHT_POWER   25
#define DHT_DATA    26
#define GREEN_LED    4
#define RED_LED     14
#define OLED_POWER  27

const float FALL_THRESHOLD    = 3.0;
const float FREEFALL_G        = 0.6;
const float HARD_IMPACT_G     = 4.0;
const int   FREEFALL_WINDOW   = 800;
const int   COUNTDOWN_SECONDS = 15;
const int   HOLD_MS           = 2000;
const float TEMP_LOW          = 10.0;
const float TEMP_HIGH         = 35.0;

DHTesp dht;
TwoWire I2C_OLED = TwoWire(1);
Adafruit_SSD1306 display(128, 64, &I2C_OLED, -1);

unsigned long lastTempCheck = 0;
unsigned long lastDisplay   = 0;
unsigned long freefallTime  = 0;
bool  tempAlertActive = false;
bool  inFreefall      = false;
float lastTemp        = 0;

void sendNotification(const char* title, const char* message,
                      const char* tags, const char* priority) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("(No WiFi - notification not sent)");
    return;
  }
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient https;
  https.begin(client, String("https://ntfy.sh/") + NTFY_TOPIC);
  https.addHeader("Title", title);
  https.addHeader("Priority", priority);
  https.addHeader("Tags", tags);
  int code = https.POST(String(message));
  Serial.print("Notification sent, HTTP code: ");
  Serial.println(code);
  https.end();
}

float readForce() {
  Wire.beginTransmission(MPU);
  Wire.write(0x3B);
  Wire.endTransmission(false);
  Wire.requestFrom(MPU, 6, true);

  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();

  int16_t x = (b[0] << 8) | b[1];
  int16_t y = (b[2] << 8) | b[3];
  int16_t z = (b[4] << 8) | b[5];

  return sqrt(sq(x / 16384.0) + sq(y / 16384.0) + sq(z / 16384.0));
}

void showOkScreen() {
  display.clearDisplay();
  display.setTextSize(2);
  display.setCursor(0, 0);
  display.println("MapleGuard");
  display.setTextSize(1);
  display.setCursor(0, 26);
  display.println("Status: ALL OK");
  display.setCursor(0, 42);
  display.print("Temp: ");
  display.print(lastTemp, 1);
  display.println(" C");
  display.display();
}

void handleEvent(const char* reason) {
  Serial.print("\n>>> ");
  Serial.print(reason);
  Serial.println(" <<<");
  Serial.println("HOLD a button for 2 seconds to cancel.");

  digitalWrite(GREEN_LED, LOW);

  unsigned long startTime = millis();
  unsigned long holdStart = 0;
  int  lastSecond = -1;
  bool alertSent  = false;
  bool screenOn   = true;

  while (true) {

    if (!alertSent) {
      unsigned long t = (millis() - startTime) % 1000;
      bool beepOn = (t < 80) || (t >= 160 && t < 240) || (t >= 320 && t < 400);
      if (beepOn) tone(BUZZER, 1000); else noTone(BUZZER);
    } else {
      if (millis() % 160 < 80) tone(BUZZER, 1200); else noTone(BUZZER);
    }

    if (!alertSent) digitalWrite(RED_LED, (millis() % 160  < 80)  ? HIGH : LOW);
    else            digitalWrite(RED_LED, (millis() % 1000 < 500) ? HIGH : LOW);

    bool wantOn;
    if (!alertSent) wantOn = ((millis() - startTime) % 1000 < 750);
    else            wantOn = (millis() % 1000 < 700);
    if (wantOn != screenOn) {
      screenOn = wantOn;
      display.ssd1306_command(screenOn ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
    }

    if (digitalRead(BUTTON) == LOW || digitalRead(EXT_BUTTON) == LOW) {
      if (holdStart == 0) holdStart = millis();

      if (millis() - holdStart >= HOLD_MS) {
        noTone(BUZZER);
        digitalWrite(RED_LED, LOW);
        display.ssd1306_command(SSD1306_DISPLAYON);

        display.clearDisplay();
        display.setTextSize(2);
        display.setCursor(0, 4);
        display.println("CANCELLED");
        display.setTextSize(1);
        display.println(alertSent ? "By user (late)" : "By user");
        if (alertSent) display.println("Caretaker notified");
        display.display();

        int notes[3] = { 880, 1047, 1319 };
        for (int i = 0; i < 3; i++) {
          digitalWrite(GREEN_LED, HIGH);
          if (i < 2) display.ssd1306_command(SSD1306_DISPLAYON);
          tone(BUZZER, notes[i]);
          delay(150);
          digitalWrite(GREEN_LED, LOW);
          if (i < 2) display.ssd1306_command(SSD1306_DISPLAYOFF);
          noTone(BUZZER);
          delay(120);
        }
        digitalWrite(GREEN_LED, HIGH);
        display.ssd1306_command(SSD1306_DISPLAYON);

        if (alertSent) {
          Serial.println("Cancelled late - sending all-clear.\n");
          sendNotification("MapleGuard - All Clear",
                           "Cancelled by user (late) - senior is OK.",
                           "white_check_mark", "default");
        } else {
          Serial.println("Cancelled by user - no alert sent.\n");
        }
        delay(1200);
        return;
      }
    } else {
      holdStart = 0;
    }

    if (!alertSent) {
      int remaining = COUNTDOWN_SECONDS - (int)((millis() - startTime) / 1000);

      if (remaining != lastSecond && remaining >= 0) {
        lastSecond = remaining;
        display.clearDisplay();
        display.setTextSize(1);
        display.setCursor(0, 0);
        display.println(reason);
        display.setCursor(0, 16);
        display.println("HOLD btn if OK");
        display.setTextSize(3);
        display.setCursor(52, 36);
        display.println(remaining);
        display.display();
      }

      if (millis() - startTime >= (unsigned long)COUNTDOWN_SECONDS * 1000) {
        alertSent = true;
        screenOn  = true;
        display.ssd1306_command(SSD1306_DISPLAYON);

        Serial.println(">>> NO RESPONSE - ALERTING CARETAKER <<<");
        display.clearDisplay();
        display.setTextSize(2);
        display.setCursor(0, 0);
        display.println("ALERT SENT");
        display.setTextSize(1);
        display.setCursor(0, 32);
        display.println("Caretaker notified");
        display.setCursor(0, 48);
        display.println("Hold btn to stop");
        display.display();

        String msg = String("EMERGENCY: ") + reason + " Senior did not respond!";
        sendNotification("MapleGuard EMERGENCY", msg.c_str(),
                         "rotating_light", "urgent");
      }
    }

    delay(10);
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(BUZZER,     OUTPUT);
  pinMode(BUTTON,     INPUT_PULLUP);
  pinMode(EXT_BUTTON, INPUT_PULLUP);
  pinMode(DHT_POWER,  OUTPUT);
  pinMode(OLED_POWER, OUTPUT);
  pinMode(GREEN_LED,  OUTPUT);
  pinMode(RED_LED,    OUTPUT);

  digitalWrite(DHT_POWER,  HIGH);
  digitalWrite(OLED_POWER, HIGH);
  delay(300);

  Wire.begin(21, 22);
  Wire.beginTransmission(MPU);
  Wire.write(0x6B);
  Wire.write(0);
  Wire.endTransmission(true);

  I2C_OLED.begin(32, 33);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  display.setTextSize(2);
  display.setCursor(0, 0);
  display.println("MapleGuard");
  display.setTextSize(1);
  display.println("Starting...");
  display.display();

  delay(2000);
  dht.setup(DHT_DATA, DHTesp::DHT22);

  Serial.print("Connecting to WiFi");
  WiFi.begin(WIFI_NAME, WIFI_PASS);
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 20) {
    delay(500);
    Serial.print(".");
    tries++;
  }
  Serial.println(WiFi.status() == WL_CONNECTED
                 ? "\nWiFi connected."
                 : "\nNo WiFi - local alarm still works.");

  lastTemp = dht.getTemperature();
  if (isnan(lastTemp)) lastTemp = 0;

  Serial.println("MapleGuard watching: falls + temperature");
}

void loop() {
  digitalWrite(GREEN_LED, HIGH);
  digitalWrite(RED_LED,   LOW);

  float force = readForce();

  if (force < FREEFALL_G) {
    inFreefall   = true;
    freefallTime = millis();
  }
  if (inFreefall && millis() - freefallTime > FREEFALL_WINDOW) {
    inFreefall = false;
  }
  if (inFreefall && force > FALL_THRESHOLD) {
    inFreefall = false;
    handleEvent("FALL DETECTED!");
  }
  if (force > HARD_IMPACT_G) {
    handleEvent("FALL DETECTED!");
  }

  if (millis() - lastTempCheck > 5000) {
    lastTempCheck = millis();
    float temp = dht.getTemperature();

    if (!isnan(temp)) {
      lastTemp = temp;
      bool danger = (temp < TEMP_LOW) || (temp > TEMP_HIGH);

      if (danger && !tempAlertActive) {
        tempAlertActive = true;
        if (temp < TEMP_LOW) handleEvent("TOO COLD!");
        else                 handleEvent("TOO HOT!");
      } else if (!danger) {
        tempAlertActive = false;
      }
    }
  }

  if (millis() - lastDisplay > 1000) {
    lastDisplay = millis();
    showOkScreen();
  }

  delay(50);
}
