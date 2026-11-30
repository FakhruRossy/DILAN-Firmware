#ifndef SUPABASESERVICE_H
#define SUPABASESERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

#include "TaskService.h"
#include "GpsService.h"
#include "BatteryService.h"
#include "DataPacket.h"

class SupabaseService : public TaskService
{
public:
  SupabaseService(const char *url, const char *apiKey, const char *espClientId)
  {
    strncpy(supabaseUrl_, url, MAX_PROJECT_URL_LENGTH - 1);
    supabaseUrl_[MAX_PROJECT_URL_LENGTH - 1] = '\0';

    strncpy(supabaseKey_, apiKey, MAX_API_KEY_LENGTH - 1);
    supabaseKey_[MAX_API_KEY_LENGTH - 1] = '\0';

    strncpy(espClientId_, espClientId, MAX_CLIENT_ID_LENGTH - 1);
    espClientId_[MAX_CLIENT_ID_LENGTH - 1] = '\0';
  }

  bool fetchEspClient(JsonDocument &doc)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/esp_client?id=eq.%s", supabaseUrl_, espClientId_);
    return sendGetRequest(urlBuffer_, doc);
  }

  bool fetchEspClient(EspClientData &data)
  {
    // DynamicJsonDocument doc(2048);
    docBuffer_.clear();

    if (!fetchEspClient(docBuffer_))
      return false;
    if (!docBuffer_.is<JsonArray>() || docBuffer_.as<JsonArray>().size() == 0)
      return false;

    JsonObject obj = docBuffer_[0];

    strncpy(data.name, obj["name"] | "", MAX_CLIENT_NAME_LENGTH - 1);
    data.name[MAX_CLIENT_NAME_LENGTH - 1] = '\0';
    strncpy(data.ssid, obj["ssid"] | "", WIFI_SSID_MAX_LENGTH - 1);
    data.ssid[WIFI_SSID_MAX_LENGTH - 1] = '\0';
    strncpy(data.pass, obj["password"] | "", WIFI_PASS_MAX_LENGTH - 1);
    data.pass[WIFI_PASS_MAX_LENGTH - 1] = '\0';

    const char *updatedAt = obj["updated_at"] | "";
    data.lastUpdate = parseIso8601ToEpoch(updatedAt);

    return true;
  }

  bool fetchNodeProp(JsonDocument &doc)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/node_prop?esp_owner=eq.%s&order=id.desc&limit=1", supabaseUrl_, espClientId_);
    return sendGetRequest(urlBuffer_, doc);
  }

  bool fetchNodeProp(NodePropData &data)
  {
    // DynamicJsonDocument doc(2048);
    docBuffer_.clear();

    if (!fetchNodeProp(docBuffer_))
      return false;
    if (!docBuffer_.is<JsonArray>() || docBuffer_.as<JsonArray>().size() == 0)
      return false;

    JsonObject obj = docBuffer_[0];

    data.batteryPercentage = obj["battery"] | 0.0f;
    data.latitudeGps = obj["latitude"] | 0.0;
    data.longitudeGps = obj["longitude"] | 0.0;

    const char *updatedAt = obj["updated_at"] | "";
    data.lastUpdate = parseIso8601ToEpoch(updatedAt);

    return true;
  }

  bool patchNodeProp(const JsonDocument &doc)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/node_prop?esp_owner=eq.%s", supabaseUrl_, espClientId_);
    return sendPatchRequest(urlBuffer_, doc);
  }

  bool patchNodeProp(const NodePropData &data)
  {
    // DynamicJsonDocument doc(2048);
    docBuffer_.clear();

    docBuffer_["battery"] = data.batteryPercentage;
    docBuffer_["latitude"] = data.latitudeGps;
    docBuffer_["longitude"] = data.longitudeGps;
    docBuffer_["esp_owner"] = espClientId_;

    return patchNodeProp(docBuffer_);
  }

  bool postNodeProp(const JsonDocument &doc)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/node_prop", supabaseUrl_);
    return sendPostRequest(urlBuffer_, doc);
  }

  bool postNodeProp(const NodePropData &data)
  {
    // DynamicJsonDocument doc(2048);
    docBuffer_.clear();

    docBuffer_["battery"] = data.batteryPercentage;
    docBuffer_["latitude"] = data.latitudeGps;
    docBuffer_["longitude"] = data.longitudeGps;
    docBuffer_["esp_owner"] = espClientId_;

    return postNodeProp(docBuffer_);
  }

  bool fetchMedicineProp(JsonDocument &doc)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/medicine_prop?esp_owner=eq.%s", supabaseUrl_, espClientId_);
    return sendGetRequest(urlBuffer_, doc);
  }

  bool fetchMedicineStatus(JsonDocument &doc, const char *medicinePropId)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/medicine_status?medicine_id=eq.%s", supabaseUrl_, medicinePropId);
    return sendGetRequest(urlBuffer_, doc);
  }

  bool fetchAllMedicineData(MedicineData *medicines, size_t &medicineCount, uint32_t &latestUpdatedAt)
  {
    DynamicJsonDocument propDoc(2048);
    DynamicJsonDocument statusDoc(2048);

    propDoc.clear();
    if (!fetchMedicineProp(propDoc))
      return false;
    if (!propDoc.is<JsonArray>())
      return false;

    JsonArray propArray = propDoc.as<JsonArray>();
    medicineCount = 0;

    for (JsonObject prop : propArray)
    {
      if (medicineCount >= MAX_MEDICINES)
        break;

      MedicineData &med = medicines[medicineCount];
      strncpy(med.medicinePropId, prop["id"] | "", MAX_PROP_ID_LENGTH - 1);
      med.medicinePropId[MAX_PROP_ID_LENGTH - 1] = '\0';
      strncpy(med.name, prop["name"] | "", MAX_MED_NAME_LENGTH - 1);
      med.name[MAX_MED_NAME_LENGTH - 1] = '\0';
      med.dosage = prop["qty"] | 0.0f;
      strncpy(med.unit, prop["category"] | "", MAX_MED_UNIT_LENGTH - 1);
      med.unit[MAX_MED_UNIT_LENGTH - 1] = '\0';

      int dosageQtyFromDB = prop["dosage_qty"] | 0;

      const char *updatedAt = prop["updated_at"] | "";
      uint32_t updatedAtEpoch = parseIso8601ToEpoch(updatedAt);
      if (updatedAtEpoch > latestUpdatedAt)
        latestUpdatedAt = updatedAtEpoch;

      statusDoc.clear();
      startTime_ = millis();
      size_t retryCount = 0;

      while (!fetchMedicineStatus(statusDoc, med.medicinePropId))
      {
        retryCount++;
        if ((millis() - startTime_ > MED_REQ_TIMEOUT) || (retryCount >= MED_MAX_RETRY))
        {
          return false;
        }
        delay(1000);
      }

      if (statusDoc.is<JsonArray>())
      {
        JsonArray statusArray = statusDoc.as<JsonArray>();
        size_t scheduleIndex = 0;

        for (JsonObject status : statusArray)
        {
          if (scheduleIndex >= MAX_MED_SCHEDULE)
            break;

          strncpy(med.schedule[scheduleIndex].medicineStatusId, status["id"] | "", MAX_STATUS_ID_LENGTH - 1);
          med.schedule[scheduleIndex].medicineStatusId[MAX_STATUS_ID_LENGTH - 1] = '\0';

          const char *alarmTimeStr = status["alarm_time"] | "";
          if (strlen(alarmTimeStr) >= 8)
          {
            int hour, minute, second, tzHour = 0;
            char sign = '+';
            sscanf(alarmTimeStr, "%d:%d:%d%c%d", &hour, &minute, &second, &sign, &tzHour);
            int totalMinutes = hour * 60 + minute;
            if (sign == '+')
              totalMinutes -= tzHour * 60;
            else
              totalMinutes += tzHour * 60;
            totalMinutes += 7 * 60;
            totalMinutes = (totalMinutes + 24 * 60) % (24 * 60);
            med.schedule[scheduleIndex].hour = totalMinutes / 60;
            med.schedule[scheduleIndex].minute = totalMinutes % 60;
          }
          else
          {
            med.schedule[scheduleIndex].hour = 0;
            med.schedule[scheduleIndex].minute = 0;
          }

          med.schedule[scheduleIndex].day = 0;
          med.schedule[scheduleIndex].taken = status["is_taken"] | false;

          const char *updatedAt = status["updated_at"] | "";
          uint32_t updatedAtEpoch = parseIso8601ToEpoch(updatedAt);
          if (updatedAtEpoch > latestUpdatedAt)
            latestUpdatedAt = updatedAtEpoch;

          scheduleIndex++;
        }

        med.frequency = scheduleIndex;
        if (med.frequency != dosageQtyFromDB)
        {
          Serial.printf("[SUPABASE SERVICE] Mismatch for %s: frequency=%d, dosage_qty=%d\n", med.name, med.frequency, dosageQtyFromDB);
        }
      }
      else
      {
        med.frequency = 0;
        if (0 != (prop["dosage_qty"] | 0))
        {
          return false;
        }
      }

      medicineCount++;
    }
    return true;
  }

  bool updateTakenStatus(const char *medicineStatusId, bool isTaken)
  {
    // char url[MAX_URL_LENGTH];
    snprintf(urlBuffer_, sizeof(urlBuffer_), "%s/medicine_status?id=eq.%s", supabaseUrl_, medicineStatusId);

    // DynamicJsonDocument doc(2048);
    docBuffer_.clear();
    docBuffer_["is_taken"] = isTaken;

    return sendPatchRequest(urlBuffer_, docBuffer_);
  }

  bool updateTakenStatusBatch(PendingUpdate *updates, size_t &count)
  {
    if (count == 0)
      return true;
    if (count > MAX_PENDING_UPDATES)
      count = MAX_PENDING_UPDATES;

    bool anyOk = false;

    // Try true group
    if (updateTakenStatusBatchGroup(updates, count, true))
    {
      removeBatch(updates, count, true);
      anyOk = true;
    }

    // Try false group
    if (updateTakenStatusBatchGroup(updates, count, false))
    {
      removeBatch(updates, count, false);
      anyOk = true;
    }

    return anyOk;
  }

protected:
  void onStart() override {}

  void onUpdate() override {}

private:
  char supabaseUrl_[MAX_PROJECT_URL_LENGTH];
  char espClientId_[MAX_CLIENT_ID_LENGTH];
  char supabaseKey_[MAX_API_KEY_LENGTH];
  char urlBuffer_[MAX_LONG_URL_LENGTH];

  StaticJsonDocument<2048> docBuffer_;
  uint32_t startTime_ = 0;

  bool updateTakenStatusBatchGroup(PendingUpdate *updates, size_t count, bool takenFlag)
  {
    char idList[MAX_LONG_URL_LENGTH];
    idList[0] = '\0';
    bool first = true;

    for (size_t i = 0; i < count; i++)
    {
      if (updates[i].taken == takenFlag)
      {
        if (!first)
          strlcat(idList, ",", sizeof(idList));
        strlcat(idList, "\"", sizeof(idList));
        strlcat(idList, updates[i].medicineStatusId, sizeof(idList));
        strlcat(idList, "\"", sizeof(idList));
        first = false;
      }
    }

    if (first)
      return true; // no items for this flag

    snprintf(urlBuffer_, sizeof(urlBuffer_),
             "%s/medicine_status?id=in.(%s)",
             supabaseUrl_, idList);

    docBuffer_.clear();
    docBuffer_["is_taken"] = takenFlag;

    return sendPatchRequest(urlBuffer_, docBuffer_);
  }

  void removeBatch(PendingUpdate *updates, size_t &count, bool takenFlag)
  {
    size_t writeIdx = 0;
    for (size_t i = 0; i < count; i++)
    {
      if (updates[i].taken != takenFlag)
      {
        if (writeIdx != i)
        {
          updates[writeIdx] = updates[i];
        }
        writeIdx++;
      }
    }
    count = writeIdx;
  }

  bool sendGetRequest(const char *url, JsonDocument &doc)
  {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.begin(client, url);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", supabaseKey_);

    http.setConnectTimeout(HTTP_CONNECTION_TIMEOUT);
    http.setTimeout(HTTP_RESPONSE_TIMEOUT);

    bool result = false;
    DeserializationError err;

    int httpCode = http.GET();
    Serial.printf("[SUPABASE SERVICE] GET Request: HTTP %d\n", httpCode);
    if (httpCode == HTTP_CODE_OK)
    {
      err = deserializeJson(doc, http.getString());
      if (err)
        Serial.printf("[SUPABASE SERVICE] JSON Parse Error: %s\n", err.c_str());
    }
    if (httpCode == HTTP_CODE_OK && !err)
      result = true;

    http.clearAllCookies();
    http.end();
    return result;
  }

  bool sendPatchRequest(const char *url, const JsonDocument &doc)
  {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.begin(client, url);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", supabaseKey_);

    http.setConnectTimeout(HTTP_CONNECTION_TIMEOUT);
    http.setTimeout(HTTP_RESPONSE_TIMEOUT);

    String jsonStr;
    serializeJson(doc, jsonStr);

    int httpCode = http.PATCH(jsonStr);
    Serial.printf("[SUPABASE SERVICE] PATCH Request: HTTP %d\n", httpCode);
    bool success = httpCode >= 200 && httpCode < 300;

    http.clearAllCookies();
    http.end();
    return success;
  }

  bool sendPostRequest(const char *url, const JsonDocument &doc)
  {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.begin(client, url);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("apikey", supabaseKey_);

    http.setConnectTimeout(HTTP_CONNECTION_TIMEOUT);
    http.setTimeout(HTTP_RESPONSE_TIMEOUT);

    String jsonStr;
    serializeJson(doc, jsonStr);

    int httpCode = http.POST(jsonStr);
    Serial.printf("[SUPABASE SERVICE] POST Request: HTTP %d\n", httpCode);
    bool success = httpCode >= 200 && httpCode < 300;

    http.clearAllCookies();
    http.end();
    return success;
  }

  uint32_t parseIso8601ToEpoch(const char *iso8601)
  {
    if (strlen(iso8601) < 19)
      return 0;

    int year, month, day, hour, minute, second;
    sscanf(iso8601, "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second);

    int tzHour = 0;
    char sign = '+';
    size_t len = strlen(iso8601);
    if (len >= 22)
    {
      sign = iso8601[19];
      tzHour = atoi(&iso8601[20]);
    }
    else if (iso8601[len - 1] == 'Z')
    {
      tzHour = 0;
      sign = '+';
    }

    struct tm t = {0};
    t.tm_year = year - 1900;
    t.tm_mon = month - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = second;

    time_t epoch = mktime(&t);
    if (epoch <= 0)
      return 0;

    if (sign == '+')
      epoch -= tzHour * 3600;
    else
      epoch += tzHour * 3600;

    return static_cast<uint32_t>(epoch);
  }
};

#endif