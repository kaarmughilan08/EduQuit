#include <WiFi.h>
#include <Firebase_ESP_Client.h>
#include <driver/i2s.h>
#include <math.h>
#include <HardwareSerial.h>

// -------------------- WIFI CONFIG --------------------
#define WIFI_SSID "Mughil's Mobile"
#define WIFI_PASSWORD "vnrx4123"

// -------------------- FIREBASE CONFIG --------------------
#define API_KEY "AIzaSyAvYOoiKGv4NP5HUlgSvfr3uGgXaBdCb2w"
#define DATABASE_URL "https://eduiot-eduquiet-default-rtdb.europe-west1.firebasedatabase.app"
#define DATABASE_SECRET "gebt49bww2S4B8nfXpdf9RmFtCrdOaaBT3JaNXgQ"

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

// -------------------- INMP441 MICROPHONE CONFIG --------------------
#define I2S_WS 25
#define I2S_SD 22
#define I2S_SCK 26
#define SAMPLE_BUFFER_SIZE 1024

// -------------------- RFID CONFIG (EM18) --------------------
#define EM18_RX_PIN 16
#define EM18_BAUD 9600
HardwareSerial RFIDSerial(1);

// -------------------- ALERT & VARIABLES --------------------
#define LED_PIN 14
#define LED_GND 5
#define ALERT_PIN 2
#define NOISE_THRESHOLD 200        
#define UPLOAD_INTERVAL 3000
#define PRESENCE_INTERVAL 10000

bool systemEnabled = true;
String facultyName = "Unknown";
String lastUID = "";
unsigned long lastUpload = 0;
unsigned long lastPresence = 0;

// -------------------- UID → Faculty Map --------------------
String getFacultyName(String uid) {
  if (uid == "060032A560F1") return "Prof. Ramalingam";
  else if (uid == "3C009E52FD0D") return "Prof. Sakthikumar";
  else if (uid == "07002B1A4076") return "ECE-HOD";
  else return "Unknown";
}

// -------------------- I2S Microphone Setup --------------------
void setupI2SMic() {
  i2s_config_t i2s_config = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
      .sample_rate = 44100,
      .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
      .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
      .communication_format = I2S_COMM_FORMAT_I2S,
      .intr_alloc_flags = 0,
      .dma_buf_count = 4,
      .dma_buf_len = 256,
      .use_apll = false,
      .tx_desc_auto_clear = false,
      .fixed_mclk = 0};

  i2s_pin_config_t pin_config = {
      .bck_io_num = I2S_SCK,
      .ws_io_num = I2S_WS,
      .data_out_num = I2S_PIN_NO_CHANGE,
      .data_in_num = I2S_SD};

  i2s_driver_install(I2S_NUM_0, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_NUM_0, &pin_config);
  i2s_set_clk(I2S_NUM_0, 44100, I2S_BITS_PER_SAMPLE_32BIT, I2S_CHANNEL_MONO);
  i2s_zero_dma_buffer(I2S_NUM_0);
}

// -------------------- Sound Level Calculation (RMS) --------------------
float getSoundLevel() {
  int32_t samples[SAMPLE_BUFFER_SIZE];
  size_t bytes_read;
  i2s_read(I2S_NUM_0, (void *)samples, sizeof(samples), &bytes_read, portMAX_DELAY);
  int samples_read = bytes_read / sizeof(int32_t);
  if (samples_read <= 0) return 0;

  double mean = 0, sum_squares = 0;
  for (int i = 0; i < samples_read; i++) {
    int32_t s = (samples[i] >> 8);
    mean += s;
  }
  mean /= samples_read;

  for (int i = 0; i < samples_read; i++) {
    int32_t s = (samples[i] >> 8);
    double diff = s - mean;
    sum_squares += diff * diff;
  }

  double rms = sqrt(sum_squares / samples_read);
  return rms / 10000.0; // scaled RMS (typical 0.5–3.0 range)
}

// -------------------- Firebase Upload --------------------
void uploadToFirebase(float noiseLevel, bool alertActive) {
  FirebaseJson json;
  json.set("noiseLevel", noiseLevel);
  json.set("alert", alertActive ? "ACTIVE" : "NORMAL");
  json.set("status", systemEnabled ? "ENABLED" : "DISABLED");
  json.set("faculty", facultyName);
  json.set("timestamp", millis());

  if (Firebase.RTDB.setJSON(&fbdo, "/EduQuiet/current", &json))
    Serial.println("✅ Uploaded to Firebase");
  else
    Serial.printf("❌ Upload failed: %s\n", fbdo.errorReason().c_str());
}

// -------------------- Presence Update --------------------
void updatePresence() {
  FirebaseJson json;
  json.set("connectionStatus", "ONLINE");
  json.set("lastUpdate", millis());
  Firebase.RTDB.updateNode(&fbdo, "/EduQuiet", &json);
  Serial.println("📡 Presence updated");
}

// -------------------- RFID Handling --------------------
void checkRFID() {
  if (RFIDSerial.available()) {
    String uid = "";
    delay(50);
    while (RFIDSerial.available()) {
      char c = RFIDSerial.read();
      if (c != '\r' && c != '\n') uid += c;
    }
    uid.trim();

    if (uid.length() > 0) {
      Serial.printf("Card UID: %s\n", uid.c_str());
      String newFaculty = getFacultyName(uid);

      if (newFaculty != "Unknown") {
        facultyName = newFaculty;
        if (uid == lastUID) {
          systemEnabled = !systemEnabled;
          Serial.printf("🔁 %s tapped again → System %s\n", facultyName.c_str(),
                        systemEnabled ? "ENABLED" : "DISABLED");
        } else {
          lastUID = uid;
          systemEnabled = false;
          Serial.printf("🧑 Faculty changed to %s → System DISABLED\n", facultyName.c_str());
        }
      } else {
        Serial.println("⚠️ Unknown Card Detected!");
      }

      Firebase.RTDB.setString(&fbdo, "/EduQuiet/current/faculty", facultyName);
      Firebase.RTDB.setString(&fbdo, "/EduQuiet/current/status", systemEnabled ? "ENABLED" : "DISABLED");
    }
  }
}

// -------------------- Setup --------------------
void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  pinMode(ALERT_PIN, OUTPUT);
  pinMode(LED_GND, OUTPUT);
  digitalWrite(LED_GND, LOW);
  digitalWrite(LED_PIN, LOW);
  digitalWrite(ALERT_PIN, LOW);

  Serial.println("Connecting to Wi-Fi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\n✅ Wi-Fi Connected! IP: %s\n", WiFi.localIP().toString().c_str());

  config.api_key = API_KEY;
  config.database_url = DATABASE_URL;
  config.signer.tokens.legacy_token = DATABASE_SECRET;
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
  Serial.println("🔥 Firebase Connected");

  setupI2SMic();
  RFIDSerial.begin(EM18_BAUD, SERIAL_8N1, EM18_RX_PIN, -1);
  Serial.println("🎙️ INMP441 Ready | 📡 RFID Ready");

  Firebase.RTDB.setString(&fbdo, "/EduQuiet/connectionStatus", "ONLINE");
}

// -------------------- Loop --------------------
void loop() {
  checkRFID();

  if (millis() - lastPresence > PRESENCE_INTERVAL) {
    lastPresence = millis();
    updatePresence();
  }

  if (!systemEnabled) {
    digitalWrite(LED_PIN, LOW);
    digitalWrite(ALERT_PIN, LOW);
    delay(200);
    return;
  }

  // ---- SOUND ANALYSIS ----
  float noiseLevel = getSoundLevel();
  Serial.printf("🔊 Noise Level: %.2f\n", noiseLevel);

  bool alertActive = noiseLevel > NOISE_THRESHOLD;
  digitalWrite(LED_PIN, alertActive ? HIGH : LOW);
  digitalWrite(ALERT_PIN, alertActive ? HIGH : LOW);

  if (alertActive)
    Serial.println("🚨 ALERT! High classroom noise detected!");

  // ---- FIREBASE UPLOAD ----
  if (millis() - lastUpload > UPLOAD_INTERVAL) {
    lastUpload = millis();
    uploadToFirebase(noiseLevel, alertActive);
  }

  delay(200);
}
