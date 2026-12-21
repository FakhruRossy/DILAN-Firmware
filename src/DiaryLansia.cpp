#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <WiFiClientSecure.h>

#include "TaskService.h"
#include "DataPacket.h"
#include "WifiService.h"
#include "GpsService.h"
#include "LocationService.h"
#include "TimeService.h"
#include "SupabaseService.h"
#include "MedService.h"
#include "BatteryService.h"
#include "DisplayService.h"

/* ============ [ Pin Definition ] ============ */
#define BATTERY_ADC_PIN 0

#define BUZZER_VIBRATE_PIN 16
#define BUTTON_WEAR_PIN 5
#define BUTTON_ALARM_PIN 4

#define I2C_SDA_PIN 19
#define I2C_SCL_PIN 20
#define I2C_INSTANCE &Wire

#define LCD_SCK_PIN 23
#define LCD_MOSI_PIN 22
#define LCD_MISO_PIN 14
#define LCD_CS_PIN 21
#define LCD_DC_PIN 7
#define LCD_RST_PIN 6

#define LCD_WIDTH_PX 240
#define LCD_HEIGHT_PX 280

#define GPS_UART_TX_PIN 8
#define GPS_UART_RX_PIN 17
#define GPS_UART_BAUDRATE 9600
#define GPS_UART_PORT &Serial1

/* ============== [ Wear Alarm Configuration ] ============= */
#define WEAR_TRIGGER_INTERVAL 3 * 60 * 60 * 1000
// #define WEAR_TRIGGER_INTERVAL  5 * 60 * 1000
#define WEAR_TIMEOUT_LIMIT 2 * 60 * 1000

/* =============== [ Battery Configuration ] =============== */
#define MINIMUM_BATTERY_VOLTAGE_MV 3300
#define MAXIMUM_BATTERY_VOLTAGE_MV 4000

/* ================= [ NTP Configuration ] ================= */
#define NTP_SERVER_ADDR "pool.ntp.org"
#define GMT_OFFSET_SEC 7 * 60 * 60
#define DAYLIGHT_OFFSET_SEC 0

/* ============== [ Supabase Configuration ] =============== */
#define SUPABASE_URL "https://yeuenkefawobmnqfxvic.supabase.co/rest/v1"
#define SUPABASE_API_KEY "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6InlldWVua2VmYXdvYm1ucWZ4dmljIiwicm9sZSI6ImFub24iLCJpYXQiOjE3OTU5NDk4NTAsImV4cCI6MjExMTUyNTg1MH0.rS59Lc--24xww4zOZCtsMKiQZPalF16LN131K9cEGPo"
#define ESP_CLIENT_ID "d5771398-887d-44b8-ae08-1dea8d53752c"

/* ========== [ Supabase Sync/Push Configuration ] ========= */
#define MIN_INTERVAL_PUSH_PENDING_UPDATE 5
#define MIN_INTERVAL_PUSH_NODE_UPDATE 19
#define MIN_INTERVAL_SYNC_CLIENT_UPDATE 29
#define MIN_INTERVAL_SYNC_MEDICINE_UPDATE 59

// First medicine sync after boot is done from loop() (not in setup) and retried at this pace until it works
#define INITIAL_MED_SYNC_RETRY_MS 20000UL
// Network self-healing (counted in failed requests in a row, see SupabaseService::getConnFailStreak)
#define NETWORK_FAIL_DIAG_STREAK 4
#define NETWORK_FAIL_RECOVER_STREAK 6
#define NETWORK_RECOVER_MIN_INTERVAL_MS 300000UL

/* =================== [ Wifi Service ] ==================== */
#define DEVICE_HOSTNAME "DiaryLansia"
#define DEFAULT_WIFI_SSID "DilanWiFi"
#define DEFAULT_WIFI_PASS "Password123"

/* ================== [ Wifi Credential ] ================== */
char userSsid[WIFI_SSID_MAX_LENGTH] = "SSIDWiFiTest";
char userPassword[WIFI_PASS_MAX_LENGTH] = "PassWiFiTest123";
bool deviceOfflineMode = true;

/* ================== [ Global Variable ] ================== */
EspClientData clientData;
NodePropData propData(0, 0, 0);

uint32_t supabaseUpdatedAt = 0;

MedicineData medicineData[MAX_MEDICINES];
size_t medicineCount = 0;

DueMedicineIndex dueMedicines[MAX_MEDICINES];
size_t dueCount = 0;

uint32_t lastPrint = 0;
bool firstLoopPassed = false;

// Time of the last successful medicine sync (millis). Reported to the server as an "age".
uint32_t lastMedSyncOkMs = 0;
bool medEverSynced = false;

/* ============== [ Class Constructor Calls ] ============== */
Preferences preferences;
uEEPROMLib eeprom(0x57);
Adafruit_ST7789 st7789Driver = Adafruit_ST7789(LCD_CS_PIN, LCD_DC_PIN, LCD_RST_PIN);

WifiService wifiService(DEVICE_HOSTNAME, DEFAULT_WIFI_SSID, DEFAULT_WIFI_PASS);
GpsService gpsService(GPS_UART_PORT, GPS_UART_RX_PIN, GPS_UART_TX_PIN, GPS_UART_BAUDRATE);
LocationService locationService(&gpsService);
TimeService timeService(I2C_INSTANCE, &gpsService, NTP_SERVER_ADDR, GMT_OFFSET_SEC, DAYLIGHT_OFFSET_SEC);
BatteryService batteryService(BATTERY_ADC_PIN, MINIMUM_BATTERY_VOLTAGE_MV, MAXIMUM_BATTERY_VOLTAGE_MV);
SupabaseService supabaseService(SUPABASE_URL, SUPABASE_API_KEY, ESP_CLIENT_ID);
MedService medService(&supabaseService, &timeService, &eeprom, medicineData, medicineCount, dueMedicines, dueCount, supabaseUpdatedAt);
DisplayService displayService(&SPI, &st7789Driver, LCD_SCK_PIN, LCD_MISO_PIN, LCD_MOSI_PIN, LCD_CS_PIN);

/* =============== [ Interrupt Configuration ] ============= */
hw_timer_t *buzzerTimer = NULL;

// volatile uint8_t  buzzerPattern     = 0;

volatile bool alarmBuzzerActive = false;
volatile bool wearBuzzerActive = false;

volatile bool alarmButtonTriggered = false;
volatile bool wearButtonTriggered = false;

// void IRAM_ATTR handleInteruptBuzzerPattern() {
//   if(!alarmBuzzerActive && !wearBuzzerActive) { buzzerPattern = 0; return; }

//   buzzerPattern = (buzzerPattern + 1) % 15;
// }

void IRAM_ATTR handleInterruptMedicineAlarm()
{
  static uint32_t lastClick = 0;

  if (alarmButtonTriggered && (millis() - lastClick < 500))
    return;
  lastClick = millis();

  if (alarmBuzzerActive)
  {
    alarmButtonTriggered = true;
    alarmBuzzerActive = false;
  }
}

void IRAM_ATTR handleInteruptWearAlarm()
{
  static uint32_t lastClick = 0;

  if (wearButtonTriggered && (millis() - lastClick < 500))
    return;
  lastClick = millis();

  if (wearBuzzerActive)
  {
    wearButtonTriggered = true;
    wearBuzzerActive = false;
  }
}

/* ================== [ Helper Function ] ================== */

void printMedicines(const MedicineData *medicines, size_t count)
{
  Serial.println(F("=== Medicine Data ==="));
  for (size_t i = 0; i < count; i++)
  {
    const MedicineData &m = medicines[i];
    Serial.print(F("Medicine #"));
    Serial.println(i + 1);

    Serial.print(F("  Prop ID: "));
    Serial.println(m.medicinePropId);
    Serial.print(F("  Name: "));
    Serial.println(m.name);
    Serial.print(F("  Dosage: "));
    Serial.print(m.dosage);
    Serial.print(" ");
    Serial.println(m.unit);
    Serial.print(F("  Frequency: "));
    Serial.println(m.frequency);

    Serial.println(F("  Schedules:"));
    for (size_t j = 0; j < m.frequency && j < MAX_MED_SCHEDULE; j++)
    {
      const MedicineSchedule &s = m.schedule[j];
      Serial.print(F("    Schedule #"));
      Serial.println(j + 1);

      Serial.print(F("      Status ID: "));
      Serial.println(s.medicineStatusId);
      Serial.print(F("      Day: "));
      Serial.println(s.day);
      Serial.print(F("      Hour: "));
      Serial.println(s.hour);
      Serial.print(F("      Minute: "));
      Serial.println(s.minute);
      Serial.print(F("      Taken: "));
      Serial.println(s.taken ? "Yes" : "No");
    }
    Serial.println();
  }
}

void printProcess()
{
  Serial.printf("------------- Void Loop [%u] ------------- \n", lastPrint);
  Serial.printf("Wifi Ssid    : %s   \n", wifiService.getWifiSsid());
  Serial.printf("Wifi Rssi    : %d   \n", wifiService.getWifiRssi());
  Serial.print("Wifi IP Addr : ");
  Serial.println(wifiService.getIpAddress());
  Serial.println("");
  Serial.printf("GPS Date     : %s   \n", gpsService.getDatestamp());
  Serial.printf("GPS Time     : %s   \n", gpsService.getTimestamp());
  Serial.printf("GPS Pos Lng  : %.6f \n", gpsService.getLongitude());
  Serial.printf("GPS Pos Lat  : %.6f \n", gpsService.getLatitude());
  Serial.printf("GPS Pos Alt  : %.1f \n", gpsService.getAltitude());
  Serial.println("");
  Serial.printf("Device Date  : %s   \n", timeService.getDatestamp());
  Serial.printf("Device Time  : %s   \n", timeService.getTimestamp());
  Serial.println("");

  printMedicines(medicineData, medicineCount);

  if (medService.hasDueMedicines())
  {
    DueMedicineList due[MAX_MEDICINES];
    size_t count = 0;
    if (medService.getDueMedicines(due, count) && count > 0)
    {
      Serial.println(F("== DUE MEDICINES =="));
      for (size_t i = 0; i < count; i++)
      {
        Serial.printf("%u) %s — %.2f %s at %02u:%02u\n",
                      (unsigned)i,
                      due[i].name,
                      due[i].dosage,
                      due[i].unit,
                      due[i].hour,
                      due[i].minute);
      }
    }
    Serial.println("");
  }
  else
  {
    Serial.println("No due medicine...");
    Serial.println("");
  }
  Serial.println("\n \n");
}

void buzzerRoutine()
{
  if (medService.hasDueMedicines())
  {
    if (!alarmBuzzerActive)
      alarmBuzzerActive = true;

    if (alarmButtonTriggered)
    {
      medService.confirmTaken(0);
      alarmButtonTriggered = false;
    }
  }
  else
  {
    alarmBuzzerActive = false;
    alarmButtonTriggered = false;
  }

  static uint32_t lastTriggerTime = 0;
  static uint32_t buzzerOnTime = 0;

  if (millis() - lastTriggerTime > WEAR_TRIGGER_INTERVAL)
  {
    lastTriggerTime = millis();
    buzzerOnTime = millis();
    wearBuzzerActive = true;

    displayService.setNotificationDisplay();
  }

  if ((wearBuzzerActive && (millis() - buzzerOnTime > WEAR_TIMEOUT_LIMIT)) || (wearButtonTriggered))
  {
    wearBuzzerActive = false;
    wearButtonTriggered = false;

    displayService.clearNotificationDisplay();
  }

  static uint8_t currentBuzzerPattern = 0;
  static uint32_t lastUpdatePattern = 0;
  if (alarmBuzzerActive)
  {
    if (millis() - lastUpdatePattern > 1000)
    {
      lastUpdatePattern = millis();

      if (currentBuzzerPattern == 0)
      {
        tone(BUZZER_VIBRATE_PIN, 600);
      }
      else if (currentBuzzerPattern == 1)
      {
        noTone(BUZZER_VIBRATE_PIN);
        // digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
      }
      else if (currentBuzzerPattern == 2)
      {
        tone(BUZZER_VIBRATE_PIN, 600);
      }
      else if (currentBuzzerPattern == 3)
      {
        noTone(BUZZER_VIBRATE_PIN);
        // digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
      }

      currentBuzzerPattern = (currentBuzzerPattern + 1) % 4;
    }
    // if(buzzerPattern == currentBuzzerPattern) return;
    // currentBuzzerPattern = buzzerPattern;

    // switch(currentBuzzerPattern) {
    //   case 0:
    //     tone(BUZZER_VIBRATE_PIN, 800);
    //     break;
    //   case 3:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
    //     break;
    //   case 6:
    //     tone(BUZZER_VIBRATE_PIN, 800);
    //     break;
    //   case 9:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
    //     break;
    //   case 12:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, LOW);
    //     break;
    // }
  }
  else if (wearBuzzerActive)
  {
    if (millis() - lastUpdatePattern > 1000)
    {
      lastUpdatePattern = millis();

      if (currentBuzzerPattern == 0)
      {
        tone(BUZZER_VIBRATE_PIN, 800);
      }
      else if (currentBuzzerPattern == 1)
      {
        noTone(BUZZER_VIBRATE_PIN);
        // digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
      }
      else if (currentBuzzerPattern == 2)
      {
        tone(BUZZER_VIBRATE_PIN, 800);
      }
      else if (currentBuzzerPattern == 3)
      {
        noTone(BUZZER_VIBRATE_PIN);
        // digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
      }

      currentBuzzerPattern = (currentBuzzerPattern + 1) % 4;
    }
    // if(buzzerPattern == currentBuzzerPattern) return;
    // currentBuzzerPattern = buzzerPattern;

    // switch(currentBuzzerPattern) {
    //   case 0:
    //     tone(BUZZER_VIBRATE_PIN, 800);
    //     break;
    //   case 3:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
    //     break;
    //   case 6:
    //     tone(BUZZER_VIBRATE_PIN, 800);
    //     break;
    //   case 9:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, HIGH);
    //     break;
    //   case 12:
    //     noTone(BUZZER_VIBRATE_PIN);
    //     digitalWrite(BUZZER_VIBRATE_PIN, LOW);
    //     break;
    // }
  }
  else
  {
    currentBuzzerPattern = 0;
    noTone(BUZZER_VIBRATE_PIN);
    pinMode(BUZZER_VIBRATE_PIN, OUTPUT);
    digitalWrite(BUZZER_VIBRATE_PIN, LOW);
  }
}

void wifiCredentialBegin()
{
  char ssidBuffer[WIFI_SSID_MAX_LENGTH];
  char passBuffer[WIFI_PASS_MAX_LENGTH];

  preferences.begin("credentials", true);
  String ssid = preferences.getString("ssid", "");
  String password = preferences.getString("password", "");
  preferences.end();

  ssid.toCharArray(ssidBuffer, sizeof(ssidBuffer));
  password.toCharArray(passBuffer, sizeof(passBuffer));

  strncpy(userSsid, ssidBuffer, WIFI_SSID_MAX_LENGTH - 1);
  userSsid[WIFI_SSID_MAX_LENGTH - 1] = '\0';

  strncpy(userPassword, passBuffer, WIFI_PASS_MAX_LENGTH - 1);
  userPassword[WIFI_PASS_MAX_LENGTH - 1] = '\0';
}

void wifiCredentialUpdate()
{
  char ssidBuffer[WIFI_SSID_MAX_LENGTH];
  char passBuffer[WIFI_PASS_MAX_LENGTH];

  preferences.begin("credentials", true);
  String ssid = preferences.getString("ssid", "");
  String password = preferences.getString("password", "");
  preferences.end();

  ssid.toCharArray(ssidBuffer, sizeof(ssidBuffer));
  password.toCharArray(passBuffer, sizeof(passBuffer));

  preferences.begin("credentials", false);
  if (strcmp(userSsid, ssidBuffer) != 0)
  {
    preferences.putString("ssid", userSsid);
  }
  if (strcmp(userPassword, passBuffer) != 0)
  {
    preferences.putString("password", userPassword);
  }
  preferences.end();
}

/* ================ [ WiFi Callback Function ] ============= */

// All medicine syncs go through here so the age of the last successful one is known.
static bool syncMedicines()
{
  bool ok = medService.syncFromSupabase();
  if (ok)
  {
    lastMedSyncOkMs = millis();
    medEverSynced = true;
  }
  return ok;
}

// Logs network details after repeated connection failures and, if they continue,
// reconnects WiFi (fresh DHCP/DNS). At most once every NETWORK_RECOVER_MIN_INTERVAL_MS.
static void checkNetworkHealth()
{
  static bool diagLogged = false;
  static bool recoveredBefore = false;
  static uint32_t lastRecoverMs = 0;

  uint8_t streak = supabaseService.getConnFailStreak();
  if (streak == 0)
    diagLogged = false;

  if (streak >= NETWORK_FAIL_DIAG_STREAK && !diagLogged)
  {
    diagLogged = true;
    supabaseService.logNetworkDiagnostics();
  }

  if (streak >= NETWORK_FAIL_RECOVER_STREAK &&
      (!recoveredBefore || millis() - lastRecoverMs >= NETWORK_RECOVER_MIN_INTERVAL_MS))
  {
    recoveredBefore = true;
    lastRecoverMs = millis();
    Serial.println("[NETWORK] Repeated connection failures, reconnecting WiFi...");
    supabaseService.resetConnFailStreak();
    wifiService.forceReconnect();
  }
}

void onWifiConnected()
{
  Serial.println("WiFi Connected!");

  if (!alarmBuzzerActive && !wearBuzzerActive && firstLoopPassed)
  {
    // First medicine sync after boot. Done here instead of setup() so a slow network
    // can never keep the screen and alarms waiting; retried every INITIAL_MED_SYNC_RETRY_MS.
    static bool initialMedSyncDone = false;
    static bool initialMedSyncTried = false;
    static uint32_t lastInitialMedSyncTry = 0;
    if (!initialMedSyncDone &&
        (!initialMedSyncTried || millis() - lastInitialMedSyncTry >= INITIAL_MED_SYNC_RETRY_MS))
    {
      initialMedSyncTried = true;
      lastInitialMedSyncTry = millis();
      if (syncMedicines())
        initialMedSyncDone = true;
    }

    static uint8_t pushPendingIntervalCounter = 0;
    if (pushPendingIntervalCounter++ >= MIN_INTERVAL_PUSH_PENDING_UPDATE)
    {
      pushPendingIntervalCounter = 0;

      medService.flushPendingUpdates();
    }

    static uint8_t pushNodeIntervalCounter = 0;
    if (pushNodeIntervalCounter++ >= MIN_INTERVAL_PUSH_NODE_UPDATE)
    {
      pushNodeIntervalCounter = 0;

      propData.batteryPercentage = batteryService.getBatteryPercentage();
      propData.hasLocation = locationService.hasLocation();
      propData.latitudeGps = locationService.getLatitude();
      propData.longitudeGps = locationService.getLongitude();
      propData.medSyncAgeS = medEverSynced ? (int32_t)((millis() - lastMedSyncOkMs) / 1000UL) : -1;

      supabaseService.patchNodeProp(propData);
    }

    static uint8_t syncClientIntervalCounter = 0;
    if (syncClientIntervalCounter++ >= MIN_INTERVAL_SYNC_CLIENT_UPDATE)
    {
      syncClientIntervalCounter = 0;

      // Only use the server's WiFi credentials when the request worked AND both values are
      // filled in. Before, a failed request (clientData still empty) or an empty column
      // overwrote the saved WiFi with "" and the device fell back to the default WiFi.
      bool clientOk = supabaseService.fetchEspClient(clientData);
      if (clientOk && clientData.ssid[0] != '\0' && clientData.pass[0] != '\0')
      {
        bool credentialUpdated = false;
        if (strcmp(userSsid, clientData.ssid) != 0)
        {
          strncpy(userSsid, clientData.ssid, WIFI_SSID_MAX_LENGTH - 1);
          userSsid[WIFI_SSID_MAX_LENGTH - 1] = '\0';
          credentialUpdated = true;
        }
        if (strcmp(userPassword, clientData.pass) != 0)
        {
          strncpy(userPassword, clientData.pass, WIFI_PASS_MAX_LENGTH - 1);
          userPassword[WIFI_PASS_MAX_LENGTH - 1] = '\0';
          credentialUpdated = true;
        }

        if (credentialUpdated)
          wifiCredentialUpdate();
      }
    }

    static uint8_t syncMedicineIntervalCounter = 0;
    if (syncMedicineIntervalCounter++ >= MIN_INTERVAL_SYNC_MEDICINE_UPDATE)
    {
      syncMedicineIntervalCounter = 0;
      syncMedicines();
    }

    checkNetworkHealth();
  }
}

void onWifiReconnected()
{
  Serial.println("WiFi Reconnected!");
}

void onWifiDisconnected()
{
  Serial.println("WiFi Disconnected!");
}

/* ========================================================= */

void setup()
{
  pinMode(BUZZER_VIBRATE_PIN, OUTPUT);
  digitalWrite(BUZZER_VIBRATE_PIN, LOW);

  pinMode(BUTTON_WEAR_PIN, INPUT_PULLUP);
  pinMode(BUTTON_ALARM_PIN, INPUT_PULLUP);

  attachInterrupt(digitalPinToInterrupt(BUTTON_ALARM_PIN), handleInterruptMedicineAlarm, FALLING);
  attachInterrupt(digitalPinToInterrupt(BUTTON_WEAR_PIN), handleInteruptWearAlarm, FALLING);

  // buzzerTimer = timerBegin(0, 80, true);
  // timerAttachInterrupt(buzzerTimer, &handleInteruptBuzzerPattern, true);
  // timerAlarmWrite(buzzerTimer, 1000000, true);
  // timerAlarmEnable(buzzerTimer);

  // buzzerTimer = timerBegin(10);
  // timerAttachInterrupt(buzzerTimer, &handleInteruptBuzzerPattern);
  // timerAlarm(buzzerTimer, 1000000, true, 0);

  Serial.begin(115200);
  Serial.println("Starting... \n");
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

  // Screen first, so it is not blank while WiFi/NTP are still blocking.
  // begin() only stores the service pointers, it does not read them yet.
  displayService.setSupportingService(&wifiService, &timeService, &batteryService, &medService);
  displayService.setDisplaySize(LCD_WIDTH_PX, LCD_HEIGHT_PX, 2);
  displayService.setInterval(5000);
  displayService.begin();
  displayService.setBaseLayout();
  displayService.setBootStatus("Starting...");

  Serial.printf("Device hostname: %s \n", DEVICE_HOSTNAME);
  Serial.printf("Default SSID   : %s \n", DEFAULT_WIFI_SSID);
  Serial.printf("Default PASS   : %s \n\n", DEFAULT_WIFI_PASS);

  wifiCredentialBegin();
  wifiService.setUserCredentials(userSsid, userPassword);
  wifiService.setRunWithoutWifi(deviceOfflineMode);

  Serial.printf("User SSID      : %s \n", wifiService.getUserSsid());
  Serial.printf("User PASS      : %s \n\n", wifiService.getUserPassword());

  wifiService.onConnect(onWifiConnected);
  wifiService.onReconnect(onWifiReconnected);
  wifiService.onDisconnect(onWifiDisconnected);
  wifiService.setInterval(1000);
  displayService.setBootStatus("Connecting WiFi");
  wifiService.begin();

  gpsService.setInterval(10);
  gpsService.begin();
  locationService.begin();

  timeService.setDefaultDate(2025, 8, 17, 7, 15, 45);
  timeService.setInterval(100);
  displayService.setBootStatus("Syncing time");
  timeService.begin();

  batteryService.setVoltageDividerRatio(2);
  batteryService.setDeadbandMeasurement(8);
  batteryService.setInterval(1000);
  batteryService.begin();

  medService.setInterval(1000);
  medService.begin();

  // Take one battery reading now (otherwise 0% until 1 s later), then draw clock,
  // battery, WiFi and medicine text. This also replaces the boot status text.
  batteryService.setInterval(0);
  batteryService.update();
  batteryService.setInterval(1000);
  displayService.forceUpdate();

  // The first medicine sync now happens in loop() (see onWifiConnected), so a slow or broken
  // network no longer blocks the screen and alarms (stored alarms in EEPROM keep working).
}

void loop()
{
  wifiService.update();
  gpsService.update();
  locationService.update(alarmBuzzerActive || wearBuzzerActive || medService.hasDueMedicines());
  // Never correct the clock while a medicine alarm is active (the correction waits).
  timeService.setHoldCorrection(alarmBuzzerActive || medService.hasDueMedicines());
  timeService.update();
  batteryService.update();
  medService.update();
  displayService.update();

  buzzerRoutine();

  // static uint32_t lastPrint = millis();
  // if(millis() - lastPrint >= 10000) {
  //   lastPrint = millis();
  //   printProcess();
  // }

  if (!firstLoopPassed)
    firstLoopPassed = true;
}