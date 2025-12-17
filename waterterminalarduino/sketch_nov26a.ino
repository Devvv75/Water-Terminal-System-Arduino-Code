#include <SPI.h>
#include <MFRC522.h>
#include <WiFi.h>
#include <Arduino_MQTT_Client.h> 
#include <ThingsBoard.h>

// --- KONFIGURASI WIFI & THINGSBOARD ---
#define WIFI_SSID           "kennethiPhone"
#define WIFI_PASSWORD       "kennn123"
#define TOKEN               "aBrxABD5xCwZPV8howEg"
#define THINGSBOARD_SERVER  "172.20.10.4" 

// --- DEFINISI PIN ---
#define PIN_RFID_SS     5
#define PIN_RFID_RST    22
#define PIN_RELAY       25  
#define PIN_FLOW        4   
#define PIN_WATER_LEVEL 34
#define PIN_TDS         35

// --- KONFIGURASI BATASAN ---
const float BATAS_TDS = 300.0;      
const int   BATAS_AIR_MIN = 300;    
const int   BATAS_AIR_DARURAT = 50; 

// --- OBJEK ---
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);
WiFiClient espClient; 
Arduino_MQTT_Client tbMqttClient(espClient); 
ThingsBoard tb(tbMqttClient); 

// --- ID KARTU TERDAFTAR ---
// Update sesuai log terakhir bos
String MasterTag = "54 98 6F 06"; // KARTU 1 (MOBIL 1)
String UserTag   = "0C 49 2E 06";  // KARTU 2 (MOBIL 2 - Update dari Log)

// --- VARIABEL SISTEM ---
volatile unsigned long totalPulse; 
float volumeSekarang = 0.0;
float currentTargetML = 0.0; 
float mlPerPulse = 2.25; 
bool isFilling = false; 

// Variabel Anti-Baper (Debounce Air Habis)
int counterAirHabis = 0; 

// Interrupt Flow Sensor
void IRAM_ATTR pulseCounter() { 
  if (isFilling) {
    totalPulse++;
  }
}

void InitWiFi() {
  Serial.println("Menghubungkan ke WiFi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nTerhubung ke WiFi");
}

void ReconnectTB() {
  if (!tb.connected()) {
    Serial.print("Menghubungkan ke ThingsBoard...");
    if (!tb.connect(THINGSBOARD_SERVER, TOKEN)) {
      Serial.println("GAGAL");
      delay(2000); 
      return;
    }
    Serial.println("BERHASIL");
  }
}

void setup() {
  Serial.begin(115200);
  SPI.begin();
  rfid.PCD_Init();
  
  pinMode(PIN_RELAY, OUTPUT);
  digitalWrite(PIN_RELAY, HIGH); // Relay Mati (High)
  pinMode(PIN_FLOW, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_FLOW), pulseCounter, RISING);
  pinMode(PIN_WATER_LEVEL, INPUT);
  pinMode(PIN_TDS, INPUT);

  InitWiFi();
  Serial.println("=== SISTEM WATER STATION (FIXED DISPLAY) SIAP ===");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) InitWiFi();
  if (!tb.connected()) ReconnectTB();
  tb.loop();

  // --- LOGIKA STANDBY (Menunggu Kartu) ---
  if (!isFilling) {
    if (rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
      String content= "";
      for (byte i = 0; i < rfid.uid.size; i++) {
        // Hapus spasi tambahan biar ID bersih
        content.concat(String(rfid.uid.uidByte[i] < 0x10 ? " 0" : " "));
        content.concat(String(rfid.uid.uidByte[i], HEX));
      }
      content.toUpperCase();
      String ID_Kartu = content.substring(1);

      // Kirim ID Kartu Mentah ke Dashboard
      tb.sendTelemetryData("uidKartu", ID_Kartu.c_str());
      Serial.println("Kartu Terdeteksi: " + ID_Kartu);

      // --- LOGIKA IDENTIFIKASI MOBIL ---
      String namaMobil = "";
      bool aksesDiterima = false; 

      // Cek ID (Logic Contains/Equals)
      if (ID_Kartu == MasterTag) {
        // SETTING MOBIL 1
        namaMobil = "MOBIL 1 (Truk Besar)";
        currentTargetML = 2000.0; 
        aksesDiterima = true; 
      } 
      // Pakai Logic indexOf biar kalau ada spasi di ujung tetap kebaca
      else if (ID_Kartu == UserTag || ID_Kartu.indexOf("AA 85 3A") >= 0) {
        // SETTING MOBIL 2
        namaMobil = "MOBIL 2 (Pickup)";
        currentTargetML = 1000.0; 
        aksesDiterima = true; 
      } 
      else {
        // KARTU ASING
        namaMobil = "UNKNOWN (DITOLAK)";
        aksesDiterima = false; 
      }
      
      tb.sendTelemetryData("tipeKendaraan", namaMobil.c_str());

      if (aksesDiterima) {
          tb.sendTelemetryData("targetVolume", currentTargetML);
          Serial.print("✅ AKSES DIZINKAN UNTUK: "); Serial.println(namaMobil);

          // 1. Cek TDS
          int rawTDS = analogRead(PIN_TDS);
          float voltageTDS = rawTDS * (3.3 / 4095.0);
          float cekTDS = (133.42 * voltageTDS * voltageTDS * voltageTDS - 255.86 * voltageTDS * voltageTDS + 857.39 * voltageTDS) * 0.5;
          
          tb.sendTelemetryData("tdsPPM", cekTDS);

          if (cekTDS > BATAS_TDS) {
              Serial.println("⛔ BATAL: Air Kotor!");
              tb.sendTelemetryData("statusSistem", "ERROR: AIR KOTOR");
              aksesDiterima = false;
          } 
          
          // 2. Cek Level Air
          int rawWaterLevel = analogRead(PIN_WATER_LEVEL);
          if (rawWaterLevel < BATAS_AIR_MIN) {
              Serial.println("⚠ ERROR: Air Sumber Habis!");
              tb.sendTelemetryData("statusSistem", "ERROR_AIR_HABIS");
              aksesDiterima = false;
          }

          // EKSEKUSI NYALAKAN POMPA
          if (aksesDiterima) {
             Serial.println("💦 MEMULAI PENGISIAN...");
             totalPulse = 0;      
             volumeSekarang = 0;  
             isFilling = true;    
             counterAirHabis = 0; 
             
             digitalWrite(PIN_RELAY, LOW); // Pompa ON
             tb.sendTelemetryData("izinAkses", "ACCESS GRANTED"); 
             tb.sendTelemetryData("statusPompa", true);
             tb.sendTelemetryData("statusSistem", "MENGISI");
          }
      } 
      else {
          Serial.println("⛔ AKSES DITOLAK: Kartu Tidak Terdaftar!");
          tb.sendTelemetryData("izinAkses", "ACCESS DENIED"); 
          tb.sendTelemetryData("statusSistem", "DITOLAK");
          tb.sendTelemetryData("statusPompa", false);
          digitalWrite(PIN_RELAY, HIGH);
      }

      rfid.PICC_HaltA();
      rfid.PCD_StopCrypto1();
    }
  }

  // --- LOGIKA PENGISIAN (Sedang Jalan) ---
  if (isFilling) {
    volumeSekarang = totalPulse * mlPerPulse;
    int rawWaterLevel = analogRead(PIN_WATER_LEVEL);
    
    int rawTDS = analogRead(PIN_TDS);
    float voltageTDS = rawTDS * (3.3 / 4095.0);
    float tdsValue = (133.42 * voltageTDS * voltageTDS * voltageTDS - 255.86 * voltageTDS * voltageTDS + 857.39 * voltageTDS) * 0.5;

    // >>> LOG SERIAL MONITOR (FIXED) <<<
    Serial.print("Vol: "); 
    Serial.print(volumeSekarang);
    Serial.print(" ml"); // <--- "ml" sudah dipindah kesini
    
    Serial.print(" | Status: ");
    if (currentTargetML == 2000.0) {
      Serial.println("MOBIL 1 (Truk)");
    } else if (currentTargetML == 1000.0) {
      Serial.println("MOBIL 2 (Pickup)"); // <--- Logic Mobil 2 sudah benar
    } else {
      Serial.println("UNKNOWN");
    }

    // Kirim ke ThingsBoard
    tb.sendTelemetryData("volumeAir", volumeSekarang);
    tb.sendTelemetryData("tdsPPM", tdsValue); 
    tb.sendTelemetryData("levelAirRaw", rawWaterLevel);

    // 1. STOP JIKA TARGET TERCAPAI
    if (volumeSekarang >= currentTargetML) {
      Serial.println("✅ STOP: Target Tercapai.");
      digitalWrite(PIN_RELAY, HIGH); 
      isFilling = false;             
      tb.sendTelemetryData("statusPompa", false);
      tb.sendTelemetryData("statusSistem", "SELESAI");
    }

    // 2. STOP JIKA AIR HABIS
    if (rawWaterLevel < BATAS_AIR_DARURAT) {
        counterAirHabis++; 
    } else {
        counterAirHabis = 0; 
    }

    if (counterAirHabis > 15) { 
        Serial.println("⚠ DARURAT: Air Habis!");
        digitalWrite(PIN_RELAY, HIGH); 
        isFilling = false;
        tb.sendTelemetryData("statusPompa", false);
        tb.sendTelemetryData("statusSistem", "ERROR_AIR_HABIS");
    }
    
    // 3. STOP JIKA AIR KOTOR
    if (tdsValue > BATAS_TDS) {
       Serial.println("⚠ STOP: Air kotor!");
       digitalWrite(PIN_RELAY, HIGH); 
       isFilling = false;
       tb.sendTelemetryData("statusPompa", false);
       tb.sendTelemetryData("statusSistem", "ERROR: AIR KOTOR");
    }
    
    delay(200); 
  }
}
