// =================================================================
// 專案: CPM-12D 智慧電表數據採集 (ESP32-C3 最終版 v4 - 校準版)
// 功能: Web Server(含BIN上傳), mDNS, 5分鐘喚醒/睡眠週期, Modbus, WiFi, MariaDB, OLED, OTA
// 作者: Gemini
// =================================================================

// 1. 引用必要的函式庫
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <HTTPUpdateServer.h>
#include <ArduinoOTA.h>
#include <ModbusMaster.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <MySQL_Connection.h>
#include <MySQL_Cursor.h>
#include <NTPClient.h>
#include <WiFiUdp.h>

// 2. WiFi & OTA & Web 設定 (請根據您的環境修改)
const char* ssid = "哨長";
const char* password = "a0982665196";
const char* ota_hostname = "cpm12d-esp32c3"; 
const char* web_user = "admin"; // 網頁登入帳號
const char* web_pass = "admin"; // 網頁登入密碼

// 3. MariaDB 資料庫設定 (請根據您的環境修改)
IPAddress server_addr(192, 168, 213, 170);
char db_user[] = "sunneo";
char db_password[] = "0982665196";
char db_name[] = "esp32_data";
uint16_t server_port = 3306;

// 4. Modbus Register 位址定義為常數
const uint16_t REG_VOLTAGE   = 0x0137;
const uint16_t REG_CURRENT   = 0x0147;
const uint16_t REG_PF        = 0x0166;
const uint16_t REG_WATT      = 0x0151;
const uint16_t REG_KWH       = 0x0185;

// 5. 硬體 & Modbus 設定
#define METER_ADDR    1   // 電表 Modbus 位址 (Slave ID)

// 6. 時間與睡眠設定
#define AWAKE_DURATION_MS   (5 * 60 * 1000)
#define SLEEP_DURATION_SEC  (5 * 60)
#define uS_TO_S_FACTOR      1000000

// 7. 物件實例化
WebServer server(80);
HTTPUpdateServer httpUpdater;
ModbusMaster node;
Adafruit_SSD1306 display(128, 64, &Wire, -1);
WiFiClient client;
MySQL_Connection conn(&client);
WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "pool.ntp.org", 8 * 3600, 60000);

// 8. 全域變數 - 用於儲存電表數據 (使用浮點數類型)
struct MeterData {
  float voltage;
  float current;
  float pf;
  float watt;
  float total_kwh;
  bool isValid;
};
MeterData meterData;
uint32_t wakeStartTime = 0;

// =================================================================
//  網頁伺服器處理函式
// =================================================================
void handleRoot() {
  if (!server.authenticate(web_user, web_pass)) {
    return server.requestAuthentication();
  }
  String html = "<!DOCTYPE html><html><head><title>ESP32 Smart Meter</title>";
  html += "<meta charset='UTF-8'>";
  html += "<meta http-equiv='refresh' content='10'>";
  html += "<style>body{font-family:sans-serif; text-align:center;} table{margin:auto;} td{padding:5px; text-align:left;}</style>";
  html += "</head><body><h1>ESP32-C3 智慧電表</h1>";
  if (meterData.isValid) {
    html += "<table>";
    html += "<tr><td>電壓 (V):</td><td>" + String(meterData.voltage, 1) + "</td></tr>";
    html += "<tr><td>電流 (A):</td><td>" + String(meterData.current, 3) + "</td></tr>";
    html += "<tr><td>功率因數 (PF):</td><td>" + String(meterData.pf, 3) + "</td></tr>";
    html += "<tr><td>有效功率 (W):</td><td>" + String(meterData.watt, 0) + "</td></tr>";
    html += "<tr><td>累積電量 (kWh):</td><td>" + String(meterData.total_kwh, 1) + "</td></tr>";
    html += "</table>";
  } else {
    html += "<p>無法讀取電表數據</p>";
  }
  long remainingTimeSec = (AWAKE_DURATION_MS - (millis() - wakeStartTime)) / 1000;
  html += "<p>裝置將在 " + String(remainingTimeSec) + " 秒後進入睡眠</p>";
  html += "<hr><p><a href='/update'>[韌體更新 Firmware Update]</a></p>";
  html += "</body></html>";
  server.send(200, "text/html", html);
}

// =================================================================
//  OLED 顯示函式
// =================================================================
void displayMsg(const String& line1, const String& line2 = "", const String& line3 = "", const String& line4 = "") {
  display.clearDisplay();
  display.setCursor(0, 0);
  display.println(line1);
  display.println(line2);
  display.println(line3);
  display.println(line4);
  display.display();
}

// =================================================================
//  通用的 Modbus 讀取輔助函式
// =================================================================
bool readUint16FromModbus(uint16_t address, uint16_t &destinationValue) {
  uint8_t result = node.readHoldingRegisters(address, 1);
  if (result == node.ku8MBSuccess) {
    destinationValue = node.getResponseBuffer(0);
    return true;
  }
  return false;
}
bool readUint32FromModbus(uint16_t address, uint32_t &destinationValue) {
  uint8_t result = node.readHoldingRegisters(address, 2);
  if (result == node.ku8MBSuccess) {
    destinationValue = (node.getResponseBuffer(0) << 16) | node.getResponseBuffer(1);
    return true;
  }
  return false;
}

// =================================================================
//  全新、簡潔的 readMeterData 函式 (已加入比例換算)
// =================================================================
bool readMeterData() {
  uint32_t raw_u32;
  uint16_t raw_u16;

  if (readUint32FromModbus(REG_VOLTAGE, raw_u32)) {
    meterData.voltage = raw_u32 / 10.0;
  } else { return false; }

  if (readUint32FromModbus(REG_CURRENT, raw_u32)) {
    meterData.current = raw_u32 / 1000.0;
  } else { return false; }

  if (readUint16FromModbus(REG_PF, raw_u16)) {
    meterData.pf = raw_u16 / 1000.0;
  } else { return false; }
  
  if (readUint32FromModbus(REG_WATT, raw_u32)) {
    meterData.watt = raw_u32 / 1.0; // 功率沒有比例，直接轉換
  } else { return false; }

  if (readUint32FromModbus(REG_KWH, raw_u32)) {
    meterData.total_kwh = raw_u32 / 10.0;
  } else { return false; }
  
  return true;
}

// =================================================================
//  doWork - 主要工作流程
// =================================================================
void doWork() {
  meterData.isValid = false;
  for (int i = 0; i < 3; i++) {
    displayMsg("Reading Meter...", "Attempt: " + String(i + 1));
    if (readMeterData()) {
      meterData.isValid = true;
      Serial.println("Meter data read successfully.");
      displayMsg("Read Success!", "V: " + String(meterData.voltage, 1), "A: " + String(meterData.current, 3), "W: " + String(meterData.watt, 0));
      delay(1000);
      break;
    } else {
      Serial.println("Failed to read meter data, retrying...");
      displayMsg("Read Failed!", "Attempt: " + String(i + 1));
      delay(1000);
    }
  }
  if (meterData.isValid) {
    if (meterData.current <= 0.1 || meterData.current > 9000) { // >9000 作為無效值判斷 
      Serial.println("Current is below threshold or invalid. Skipping upload.");
      displayMsg("Data Invalid", "Current: " + String(meterData.current, 3), "Skipping upload.");
      delay(2000);
    } else {
      displayMsg("Connecting DB...", server_addr.toString());
      if (conn.connect(server_addr, server_port, db_user, db_password)) {
        Serial.println("Database connected.");
        displayMsg("DB Connected!", "Uploading data...");
        delay(1000);
        timeClient.update();
        unsigned long epochTime = timeClient.getEpochTime();
        struct tm *ptm = gmtime ((time_t *)&epochTime);
        char time_str[20];
        sprintf(time_str, "%04d-%02d-%02d %02d:%02d:%02d", ptm->tm_year + 1900, ptm->tm_mon + 1, ptm->tm_mday, ptm->tm_hour, ptm->tm_min, ptm->tm_sec);
        char query[512];
        sprintf(query, "INSERT INTO %s.home (voltage, current, pf, watt, total_watt_hours, timestep) VALUES (%.1f, %.3f, %.3f, %.0f, %.1f, '%s')",
                db_name, meterData.voltage, meterData.current, meterData.pf, meterData.watt, meterData.total_kwh, time_str);
        Serial.println("Executing query:");
        Serial.println(query);
        MySQL_Cursor *cursor = new MySQL_Cursor(&conn);
        if (cursor->execute(query)) {
          Serial.println("Data uploaded successfully.");
          displayMsg("Upload Success!");
        } else {
          Serial.println("Query execution failed.");
          displayMsg("Upload Failed!");
        }
        delete cursor;
        conn.close();
      } else {
        Serial.println("Database connection failed.");
        displayMsg("DB Conn Failed!");
      }
      delay(2000);
    }
  } else {
    Serial.println("Failed to read meter data after 3 attempts.");
    displayMsg("Meter Read Error", "Check connection", "And Modbus ID.");
    delay(3000);
  }
}

// =================================================================
//  goToSleep - 進入深度睡眠
// =================================================================
void goToSleep() {
  Serial.printf("Entering deep sleep for %d minutes...\n", SLEEP_DURATION_SEC / 60);
  displayMsg("Going to sleep...", "Next wake up in", String(SLEEP_DURATION_SEC / 60) + " minutes.");
  delay(1000);
  esp_sleep_enable_timer_wakeup(SLEEP_DURATION_SEC * uS_TO_S_FACTOR);
  esp_deep_sleep_start();
}

// =================================================================
//  SETUP - 程式初始化
// =================================================================
void setup() {
  Serial.begin(115200);
  Wire.begin(8, 9);
  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println(F("SSD1306 allocation failed"));
    for(;;);
  }
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  display.println("CPM-12D Meter C3");
  display.println("Initializing...");
  display.display();
  delay(1000);
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  displayMsg("Connecting WiFi...");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Connected!");
  Serial.println(WiFi.localIP());
  displayMsg("WiFi Connected", WiFi.localIP().toString());
  delay(1000);
  if (MDNS.begin("esp32")) {
    Serial.println("MDNS responder started");
    MDNS.addService("http", "tcp", 80);
  }
  server.on("/", HTTP_GET, handleRoot);
  httpUpdater.setup(&server, "/update", web_user, web_pass);
  server.begin();
  Serial.println("HTTP server started");
  Serial1.begin(9600, SERIAL_8N2, 20, 21);
  node.begin(METER_ADDR, Serial1);
  timeClient.begin();
  doWork();
  wakeStartTime = millis();
  ArduinoOTA.setHostname(ota_hostname);
  ArduinoOTA.onStart([]() { displayMsg("OTA Update", "Receiving..."); });
  ArduinoOTA.onEnd([]() { displayMsg("OTA Complete", "Rebooting..."); });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("Error[%u]: ", error);
    displayMsg("OTA Error!");
  });
  ArduinoOTA.begin();
}

// =================================================================
//  LOOP - 主要循環
// =================================================================
void loop() {
  server.handleClient();
  ArduinoOTA.handle();
  if (millis() - wakeStartTime > AWAKE_DURATION_MS) {
    Serial.println("Awake time is over. Uploading data before sleeping...");
    displayMsg("Uploading data", "before sleep...");
    
    doWork(); // <-- 在睡覺前，再次執行一次數據讀取與上傳

    goToSleep(); // 然後才進入睡眠
  }
}