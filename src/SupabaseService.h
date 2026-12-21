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

  // Number of requests in a row that failed before the server answered
  // (HTTP code < 0: connection refused, timeout, DNS, TLS ...). 0 after any answer.
  uint8_t getConnFailStreak() const { return connFailStreak_; }
  void resetConnFailStreak() { connFailStreak_ = 0; }

  // Prints network details; meant to be called after repeated connection failures.
  void logNetworkDiagnostics()
  {
    Serial.println(F("[NETWORK] --- Diagnostics (repeated connection failures) ---"));
    Serial.printf("[NETWORK] WiFi status=%d RSSI=%d dBm\n", (int)WiFi.status(), (int)WiFi.RSSI());
    Serial.printf("[NETWORK] IP=%s GW=%s DNS=%s\n",
                  WiFi.localIP().toString().c_str(),
                  WiFi.gatewayIP().toString().c_str(),
                  WiFi.dnsIP().toString().c_str());
    Serial.printf("[NETWORK] Free heap=%u, largest free block=%u\n",
                  (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

    char host[96];
    if (extractHost(host, sizeof(host)))
    {
      IPAddress ip;
      int ok = WiFi.hostByName(host, ip);
      Serial.printf("[NETWORK] DNS lookup %s: %s %s\n", host, ok == 1 ? "OK" : "FAILED",
                    ok == 1 ? ip.toString().c_str() : "");
    }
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

    // WiFi credentials: an empty ssid/password from the server (unset column) must NOT
    // overwrite what the caller already holds, otherwise the saved WiFi gets wiped.
    // The caller checks data.ssid / data.pass for empty after this call.
    const char *newSsid = obj["ssid"] | "";
    const char *newPass = obj["password"] | "";
    if (newSsid[0] != '\0' && newPass[0] != '\0')
    {
      strncpy(data.ssid, newSsid, WIFI_SSID_MAX_LENGTH - 1);
      data.ssid[WIFI_SSID_MAX_LENGTH - 1] = '\0';
      strncpy(data.pass, newPass, WIFI_PASS_MAX_LENGTH - 1);
      data.pass[WIFI_PASS_MAX_LENGTH - 1] = '\0';
    }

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
    if (data.hasLocation)
    {
      docBuffer_["latitude"] = data.latitudeGps;
      docBuffer_["longitude"] = data.longitudeGps;
    }
    docBuffer_["esp_owner"] = espClientId_;
    // Seconds since the last successful medicine sync (null = not synced since boot).
    // The UI derives per-medicine "not synced yet" from this single number.
    if (data.medSyncAgeS >= 0)
      docBuffer_["med_sync_age_s"] = data.medSyncAgeS;
    else
      docBuffer_["med_sync_age_s"] = static_cast<const char *>(nullptr);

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

  // One request returns every medicine of this device together with its schedules:
  //   medicine_prop?select=...,medicine_status(...)
  // (medicine_status.medicine_id -> medicine_prop.id is a foreign key, so PostgREST can embed it)
  // Ordering is explicit so the order stays stable between syncs.
  bool fetchMedicinesWithStatus(JsonDocument &doc)
  {
    int len = snprintf(urlBuffer_, sizeof(urlBuffer_),
                       "%s/medicine_prop?esp_owner=eq.%s"
                       "&select=id,name,qty,category,dosage_qty,updated_at,medicine_status(id,alarm_time,is_taken,updated_at)"
                       "&order=created_at.asc,id.asc"
                       "&medicine_status.order=alarm_time.asc,id.asc",
                       supabaseUrl_, espClientId_);
    if (len < 0 || (size_t)len >= sizeof(urlBuffer_))
    {
      Serial.println(F("[SUPABASE SERVICE] Medicine URL too long."));
      return false;
    }
    return sendGetRequest(urlBuffer_, doc);
  }

  // Fills `medicines` (normally a staging buffer, NOT the live list) and `medicineCount`.
  // Returns true only when the whole response was received and parsed.
  // On false, `medicines` / `medicineCount` must be ignored by the caller.
  bool fetchAllMedicineData(MedicineData *medicines, size_t &medicineCount, uint32_t &latestUpdatedAt)
  {
    DynamicJsonDocument doc(MED_JSON_BUFFER_SIZE);
    if (doc.capacity() == 0)
    {
      Serial.println(F("[SUPABASE SERVICE] Not enough heap for medicine JSON buffer."));
      return false;
    }

    startTime_ = millis();
    size_t attempt = 0;
    while (true)
    {
      doc.clear();
      if (fetchMedicinesWithStatus(doc))
        break;

      attempt++;
      if (attempt >= MED_MAX_RETRY || (millis() - startTime_ > MED_REQ_TIMEOUT))
        return false;
      delay(1000);
    }

    if (!doc.is<JsonArray>())
      return false;

    JsonArray propArray = doc.as<JsonArray>();
    size_t count = 0;

    for (JsonObject prop : propArray)
    {
      if (count >= MAX_MEDICINES)
      {
        Serial.printf("[SUPABASE SERVICE] More than %d medicines on server, extra ones ignored.\n", MAX_MEDICINES);
        break;
      }

      MedicineData &med = medicines[count];
      memset(&med, 0, sizeof(MedicineData));

      strncpy(med.medicinePropId, prop["id"] | "", MAX_PROP_ID_LENGTH - 1);
      strncpy(med.name, prop["name"] | "", MAX_MED_NAME_LENGTH - 1);
      med.dosage = prop["qty"] | 0.0f;
      strncpy(med.unit, prop["category"] | "", MAX_MED_UNIT_LENGTH - 1);

      int dosageQtyFromDB = prop["dosage_qty"] | 0;

      uint32_t updatedAtEpoch = parseIso8601ToEpoch(prop["updated_at"] | "");
      if (updatedAtEpoch > latestUpdatedAt)
        latestUpdatedAt = updatedAtEpoch;

      size_t scheduleIndex = 0;
      JsonArray statusArray = prop["medicine_status"].as<JsonArray>();
      for (JsonObject status : statusArray)
      {
        if (scheduleIndex >= MAX_MED_SCHEDULE)
        {
          Serial.printf("[SUPABASE SERVICE] More than %d schedules for %s, extra ones ignored.\n", MAX_MED_SCHEDULE, med.name);
          break;
        }

        MedicineSchedule &sched = med.schedule[scheduleIndex];

        uint8_t hour = 0, minute = 0;
        if (!parseAlarmTime(status["alarm_time"] | "", hour, minute))
        {
          Serial.printf("[SUPABASE SERVICE] Invalid alarm_time for %s, schedule skipped.\n", med.name);
          continue;
        }

        strncpy(sched.medicineStatusId, status["id"] | "", MAX_STATUS_ID_LENGTH - 1);
        sched.hour = hour;
        sched.minute = minute;
        sched.day = 0;
        sched.taken = status["is_taken"] | false;

        uint32_t statusUpdatedAt = parseIso8601ToEpoch(status["updated_at"] | "");
        if (statusUpdatedAt > latestUpdatedAt)
          latestUpdatedAt = statusUpdatedAt;

        scheduleIndex++;
      }

      med.frequency = scheduleIndex;
      if (med.frequency != dosageQtyFromDB)
      {
        Serial.printf("[SUPABASE SERVICE] Mismatch for %s: frequency=%d, dosage_qty=%d\n", med.name, med.frequency, dosageQtyFromDB);
      }

      count++;
    }

    medicineCount = count;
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
  uint8_t connFailStreak_ = 0;

  void noteHttpResult(int httpCode)
  {
    if (httpCode < 0)
    {
      if (connFailStreak_ < 250) connFailStreak_++;
    }
    else
    {
      connFailStreak_ = 0;
    }
  }

  // Copies the host part of supabaseUrl_ ("https://abc.supabase.co/rest/v1" -> "abc.supabase.co")
  bool extractHost(char *out, size_t outSize) const
  {
    const char *p = strstr(supabaseUrl_, "://");
    p = p ? p + 3 : supabaseUrl_;
    size_t n = 0;
    while (p[n] && p[n] != '/' && p[n] != ':' && n < outSize - 1)
    {
      out[n] = p[n];
      n++;
    }
    out[n] = '\0';
    return n > 0;
  }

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
    noteHttpResult(httpCode);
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
    noteHttpResult(httpCode);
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
    noteHttpResult(httpCode);
    Serial.printf("[SUPABASE SERVICE] POST Request: HTTP %d\n", httpCode);
    bool success = httpCode >= 200 && httpCode < 300;

    http.clearAllCookies();
    http.end();
    return success;
  }

  // Converts a Postgres `timetz` text ("14:00:00+07", "07:00:00+00", "07:00:00.5-03", ...)
  // into local clock time (offset ALARM_LOCAL_UTC_OFFSET_MIN). Text without an offset is
  // taken as already local. Returns false when the text cannot be understood.
  static bool parseAlarmTime(const char *text, uint8_t &hourOut, uint8_t &minuteOut)
  {
    int hour = 0, minute = 0, second = 0, consumed = 0;
    if (sscanf(text, "%d:%d:%d%n", &hour, &minute, &second, &consumed) < 3)
      return false;
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59)
      return false;

    const char *p = text + consumed;
    if (*p == '.')
    {
      p++;
      while (*p >= '0' && *p <= '9')
        p++;
    }

    int offsetMinutes = ALARM_LOCAL_UTC_OFFSET_MIN; // no offset in text -> already local time
    if (*p == '+' || *p == '-')
    {
      int sign = (*p == '-') ? -1 : 1;
      p++;
      int offHour = 0, offMin = 0;
      if (sscanf(p, "%2d:%2d", &offHour, &offMin) < 1)
        return false;
      offsetMinutes = sign * (offHour * 60 + offMin);
    }
    else if (*p == 'Z')
    {
      offsetMinutes = 0;
    }

    int total = hour * 60 + minute - offsetMinutes + ALARM_LOCAL_UTC_OFFSET_MIN;
    total = ((total % 1440) + 1440) % 1440;
    hourOut = total / 60;
    minuteOut = total % 60;
    return true;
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