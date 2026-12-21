#ifndef DATAPACKET_H
#define DATAPACKET_H

#include <Arduino.h>

#define ENABLE_SERIAL_MONITOR_DEBUG_ALL true

// WiFi Service Macros
#define WIFI_CONNECT_TIMEOUT_MS 30000 // Maximum waiting time to connect to wifi
#define WIFI_SSID_MAX_LENGTH 25       // 24 char + null terminator
#define WIFI_PASS_MAX_LENGTH 25       // 24 char + null terminator
#define WIFI_HOSTNAME_MAX_LENGTH 25   // 24 char + null terminator

// GPS Service Macros
#define GPS_TASK_TIMEOUT_MS 100 // Maximum execution time for reading gps serial data
#define GPS_FIX_MAX_AGE_MS 3000 // A fix (position + date + time) older than this is no longer a fix

// Time Service Macros
#define TIME_MAX_OFFSET_SEC 5                                  // RTC is corrected only when it differs more than this from NTP/GPS
#define TIME_RESYNC_INTERVAL_MS (6UL * 60UL * 60UL * 1000UL)   // re-check the RTC against NTP/GPS every 6 hours
#define TIME_SYNC_RETRY_MS 5000UL                              // pace of attempts while a (re)sync is due but no reference was available
#define TIME_NTP_FRESH_MS (2UL * 60UL * 60UL * 1000UL)         // system clock counts as "internet time" if SNTP updated it within this
#define TIME_MAX_YEARS_AHEAD 20                                // newest year accepted = default date year + this

// HTTP Service Macros
#define HTTP_CONNECTION_TIMEOUT 8000 // Maximum waiting time to initiate HTTP connection
#define HTTP_RESPONSE_TIMEOUT 8000   // Maximum waiting time to receive HTTP response
#define MAX_URL_LENGTH 257           // 256 char + null terminator
#define MAX_LONG_URL_LENGTH 513      // 512 char + null terminator
#define MAX_PROJECT_URL_LENGTH 65    //  64 char + null terminator
#define MAX_API_KEY_LENGTH 217       // 216 char + null terminator
#define MAX_CLIENT_ID_LENGTH 49      //  48 char + null terminator

// Medicine Service Macros
#define EEPROM_MED_START_ADDR 0    // Starting address of medicine data in the EEPROM
// Alarm rings from hh:mm:00 until the clock reaches hh:(mm+5):00 = 5 minutes.
// (minutes are compared with "<=", so a value of 4 covers minutes 0..4)
#define ALARM_MED_WINDOW_MINUTES 4

#define MED_REQ_TIMEOUT 10000 // Maximum waiting time for fetching medicine data
#define MED_MAX_RETRY 2       // Maximum attempts for fetching medicine data (periodic sync repeats every ~minute anyway)

// Size of the JSON buffer (heap, allocated only during a medicine sync).
// 8 medicines x 4 schedules needs roughly 6 KB, 12 KB leaves a safe margin.
#define MED_JSON_BUFFER_SIZE 12288

// Alarm times from Supabase (timetz) are converted to this local offset (WIB = UTC+7 = 420 minutes)
#define ALARM_LOCAL_UTC_OFFSET_MIN 420

#define MAX_CLIENT_NAME_LENGTH 33 // 32 char + null terminator

// Struct to store data from esp_client table
struct EspClientData
{
  uint32_t lastUpdate;
  char name[MAX_CLIENT_NAME_LENGTH];
  char ssid[WIFI_SSID_MAX_LENGTH];
  char pass[WIFI_PASS_MAX_LENGTH];
};

// Struct to store data from node_prop table
struct NodePropData
{
  uint32_t lastUpdate;
  float batteryPercentage;
  double latitudeGps;
  double longitudeGps;
  bool hasLocation = false; // false = jangan kirim latitude/longitude
  int32_t medSyncAgeS; // seconds since the last successful medicine sync, -1 = not synced since boot

  NodePropData(float batteryPercentage, double latitudeGps, double longitudeGps)
      : lastUpdate(0), // you can set default here
        batteryPercentage(batteryPercentage),
        latitudeGps(latitudeGps),
        longitudeGps(longitudeGps),
        medSyncAgeS(-1)
  {
  }
};

#define MAX_STATUS_ID_LENGTH 49 // 48 char + null terminator
#define MAX_PROP_ID_LENGTH 49   // 48 char + null terminator
#define MAX_MED_NAME_LENGTH 33  // 32 char + null terminator
#define MAX_MED_UNIT_LENGTH 17  // 16 char + null terminator

#define MAX_DISP_MED_NAME_LENGTH 18
// #define MAX_DISP_MED_UNIT_LENGTH     5

#define MAX_MED_SCHEDULE 4     // Maximum 4 dose for each medicine
#define MAX_MEDICINES 8        // Maximum 8 medicine (EEPROM use: 4 + 8 x 320 = 2564 bytes, needs a 4 KB chip)
#define MAX_PENDING_UPDATES 16 // Maximum cache size for pending update on taken medicine status

// Struct to store data from medicine_status table
struct MedicineSchedule
{
  char medicineStatusId[MAX_STATUS_ID_LENGTH];
  uint8_t day;
  uint8_t hour;
  uint8_t minute;
  bool taken;
};

struct MedicineData
{
  char medicinePropId[MAX_PROP_ID_LENGTH];
  char name[MAX_MED_NAME_LENGTH];
  float dosage;
  char unit[MAX_MED_UNIT_LENGTH];
  uint8_t frequency;
  MedicineSchedule schedule[MAX_MED_SCHEDULE];
};

struct DueMedicineList
{
  char name[MAX_MED_NAME_LENGTH];
  float dosage;
  char unit[MAX_MED_UNIT_LENGTH];
  uint8_t hour;
  uint8_t minute;
};

struct DueMedicineIndex
{
  size_t medicineIndex;
  size_t scheduleIndex;
};

struct PendingUpdate
{
  char medicineStatusId[MAX_STATUS_ID_LENGTH];
  bool taken;
};

#endif