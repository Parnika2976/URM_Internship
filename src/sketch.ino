#include <Wire.h>
#include <MPU6050.h>
#include "HX711.h"
#include <WiFi.h>
#include <HTTPClient.h>

// -------------------- OBJECTS --------------------
HX711 scale;
MPU6050 mpu;

// -------------------- WIFI & CLOUD CONFIG --------------------
const char* ssid = "Wokwi-GUEST";       // Virtual Network Name for local Wokwi simulation
const char* password = "";              // Must remain blank to match Wokwi-GUEST router protocol
String apiKey = "DXRD0G7RX17CKNBH";    // Your validated ThingSpeak Channel Private Write API Key

// -------------------- PINS --------------------
#define DT 18
#define SCK 19
#define casePin 32
#define magnetPin 33
#define resetPin 26
#define weightCheckPin 25
#define buzzerPin 14
#define relayPin 27

// -------------------- VARIABLES --------------------
float calibration_factor = 420.0;
bool tampered = false;
bool tamperPrinted = false;
String tamperReason = "";

unsigned long lastUpdate = 0;

// -------------------- SETUP --------------------
void setup() {
  Serial.begin(115200);

  // HX711 Load Cell Configuration
  scale.begin(DT, SCK);
  scale.set_scale(calibration_factor);
  scale.set_offset(0);

  // MPU6050 Accelerometer/Gyroscope Initialization
  Wire.begin();
  mpu.initialize();
  if (!mpu.testConnection()) Serial.println("MPU6050 initialization failed!");

  // Pin Architecture Setup
  pinMode(casePin, INPUT_PULLUP);
  pinMode(magnetPin, INPUT_PULLUP);
  pinMode(resetPin, INPUT_PULLUP);
  pinMode(weightCheckPin, INPUT_PULLUP);
  pinMode(relayPin, OUTPUT);

  digitalWrite(relayPin, LOW);

  // Fixed ESP32 Core Setup for Buzzer (Channel 0, 1000Hz tone, 8-bit accuracy resolution)
  ledcSetup(0, 1000, 8);
  ledcAttachPin(buzzerPin, 0);
  ledcWrite(0, 0); // Keep audio system silent at boot initialization

  // Establish Wireless Connection
  WiFi.begin(ssid, password);
  Serial.print("Connecting to Wi-Fi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWi-Fi Connected to Wokwi-GUEST!");

  Serial.println("System Ready for Operation");
}

// -------------------- MAIN LOOP --------------------
void loop() {
  int caseStatus = (digitalRead(casePin) == LOW) ? 1 : 0;
  int magnetStatus = (digitalRead(magnetPin) == LOW) ? 1 : 0;
  int tamperScore = 0;
  float maxAngle = 0.0;

  // Process MPU6050 Motion Dynamics
  int16_t ax, ay, az;
  mpu.getAcceleration(&ax, &ay, &az);
  float angleX = atan2(ay, az) * 180 / PI;
  float angleY = atan2(ax, az) * 180 / PI;
  maxAngle = max(abs(angleX), abs(angleY));

  // -------- SYSTEM MANUAL RESET RESET --------
  if (digitalRead(resetPin) == LOW && tampered) {
    tampered = false;
    tamperPrinted = false;
    tamperReason = "";
    ledcWrite(0, 0); // Disable audio alert safely via local hardware channel 0
    digitalWrite(relayPin, LOW);
    Serial.println("Tampering Cleared via Hardware Toggle");
    delay(300); // Debounce delay window
  }

  // -------- TAMPER DETECTION EVALUATION BLOCK --------
  if (!tampered) {
    tamperReason = "";

    if (caseStatus == 1) {
      tamperReason += "[Case]";
      tamperScore++;
    }
    if (magnetStatus == 1) {
      tamperReason += "[Magnet]";
      tamperScore++;
    }
    if (maxAngle > 30) {
      tamperReason += "[Tilt]";
      tamperScore++;
    }

    float weight = getWeight();
    if (weight < -1 || weight > 100) {
      tamperReason += "[Weight]";
      tamperScore++;
    }

    if (tamperScore > 0) {
      tampered = true;
      if (tamperScore >= 2) {
        tamperReason += "[HIGH]";
      }
    }
  }

  // -------- SYSTEM OUTPUT TRIGGER RESPONSES --------
  if (tampered) {
    ledcWrite(0, 128); // Trigger alert buzzer at 50% square wave cycle volume
    digitalWrite(relayPin, HIGH); // Disconnect load distribution circuit via safety relay

    if (!tamperPrinted) {
      Serial.print("CRITICAL ALERT: Tampering Detected -> ");
      Serial.println(tamperReason);

      // Map security levels: If 2 or more vectors breached, alert index is flagged as high severity (Level 2)
      int confidenceLevel = (tamperScore >= 2) ? 2 : 1;
      sendToCloud(1, getWeight(), caseStatus, magnetStatus, maxAngle, confidenceLevel);
      tamperPrinted = true;
    }
  } else {
    ledcWrite(0, 0); // Clear audio alert channel 0
    digitalWrite(relayPin, LOW); // Maintain normal active distribution line
  }

  // -------- HARDWARE WEIGHT SAMPLING TOGGLE BUTTON --------
  if (digitalRead(weightCheckPin) == LOW) {
    float weight = getWeight();
    Serial.print("Local Manual Weight Verification: ");
    Serial.print(weight, 2);
    Serial.println(" kg");
    delay(300); // Input push debounce validation delay
  }

  // -------- TIMED CLOUD SYNCHRONIZATION EVENT LOGGING (15s Loop Guard) --------
  if (millis() - lastUpdate > 15000) {
    if (!tampered) {
      // Stream routine structural metrics to cloud fields
      sendToCloud(0, getWeight(), caseStatus, magnetStatus, maxAngle, 0);
    } else {
      // Re-transmit state vectors to dashboard charts
      int confidenceLevel = (tamperScore >= 2) ? 2 : 1;
      sendToCloud(1, getWeight(), caseStatus, magnetStatus, maxAngle, confidenceLevel);
    }
    lastUpdate = millis();
  }

  delay(50); // Yield cycle window for background network task loops
}

// -------------------- CORE PROCESSING FUNCTIONS --------------------

float getWeight() {
  if (scale.is_ready()) {
    return scale.get_units();
  } else {
    return 0.0;
  }
}

void sendToCloud(int statusFlag, float weight, int cBox, int magnet, float tilt, int confidence) {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;

    // 🔑 FIXED: Added the exact "/update?api_key=" link parameters needed by ThingSpeak
    String url = "http://api.thingspeak.com/update?api_key=" + apiKey;
    url += "&field1=" + String(statusFlag);
    url += "&field2=" + String(weight, 2);
    url += "&field3=" + String(cBox);
    url += "&field4=" + String(magnet);
    url += "&field5=" + String(tilt, 1);
    url += "&field6=" + String(confidence);

    http.begin(url);
    int httpCode = http.GET();
    
    if (httpCode > 0) {
      Serial.print("Telemetry synced to Cloud. API Response Code: ");
      Serial.println(httpCode); 
    } else {
      Serial.print("Cloud submission request encountered an error: ");
      Serial.println(httpCode);
    }
    http.end();
  } else {
    Serial.println("Network link is currently unestablished.");
  }
}
