#ifndef LOCATIONSERVICE_H
#define LOCATIONSERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>

#include "GpsService.h"
#include "secrets.h"

#define UNWIRED_URL "https://us1.unwiredlabs.com/v2/process"
#define LOC_FIRST_WAIT_MS (2UL * 60UL * 1000UL) // tunggu GPS dulu
#define LOC_RETRY_MS (5UL * 60UL * 1000UL)      // bila gagal
#define LOC_REFRESH_MS (30UL * 60UL * 1000UL)   // bila berhasil
#define LOC_MAX_ACCURACY_M 20000                // tebakan lebih kasar dibuang
#define LOC_MAX_AP 10

// Urutan sumber posisi: GPS -> WiFi (Unwired Labs) -> posisi tersimpan -> tidak ada.
class LocationService
{
public:
  explicit LocationService(GpsService *gps) : gps_(gps) {}

  void begin()
  {
    Preferences p;
    p.begin("location", true);
    valid_ = p.isKey("lat") && p.isKey("lng");
    if (valid_)
    {
      lat_ = p.getDouble("lat");
      lng_ = p.getDouble("lng");
    }
    p.end();
    startMs_ = millis();
  }

  // busy = alarm sedang bunyi, jangan mulai permintaan internet
  void update(bool busy)
  {
    uint32_t now = millis();

    if (now - logMs_ >= 15000)
    { // status tiap 15 detik
      logMs_ = now;
      Serial.printf("[LOCATION] status: uptime=%lus gps=%d wifi=%d alarm=%d scan=%d tersimpan=%d\n",
                    (unsigned long)(now / 1000), gps_->hasFix(), WiFi.isConnected(), busy, scanning_, valid_);
    }

    if (gps_->hasFix())
    {
      set(gps_->getLatitude(), gps_->getLongitude());
      // simpan saat fix pertama, lalu tiap 5 menit (hemat tulis flash)
      if (!gpsSaved_ || now - savedMs_ >= LOC_RETRY_MS)
      {
        save();
        gpsSaved_ = true;
      }
      lastGpsMs_ = now;
      hadGps_ = true;
      return;
    }

    return; // matikan lokasi WiFi
    if (scanning_)
    {
      int n = WiFi.scanComplete();
      if (n == WIFI_SCAN_RUNNING || busy)
        return;
      scanning_ = false;
      Serial.printf("[LOCATION] WiFi terdeteksi: %d (minimal 2)\n", n);
      bool ok = n >= 2 && query(n);
      WiFi.scanDelete();
      waitMs_ = ok ? LOC_REFRESH_MS : LOC_RETRY_MS;
      tryMs_ = millis();
      tried_ = true;
      return;
    }

    if (busy || !WiFi.isConnected())
      return;
    if (now - (hadGps_ ? lastGpsMs_ : startMs_) < LOC_FIRST_WAIT_MS)
      return;
    if (tried_ && now - tryMs_ < waitMs_)
      return;

    // scan async supaya layar dan alarm tidak berhenti
    scanning_ = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
    Serial.println(scanning_ ? "[LOCATION] mulai scan WiFi" : "[LOCATION] scan WiFi gagal dimulai");
    if (!scanning_)
    {
      tried_ = true;
      tryMs_ = now;
      waitMs_ = LOC_RETRY_MS;
    }
  }

  bool hasLocation() const { return valid_; }
  double getLatitude() const { return lat_; }
  double getLongitude() const { return lng_; }

private:
  void set(double lat, double lng)
  {
    lat_ = lat;
    lng_ = lng;
    valid_ = true;
  }

  void save()
  {
    Preferences p;
    p.begin("location", false);
    p.putDouble("lat", lat_);
    p.putDouble("lng", lng_);
    p.end();
    savedMs_ = millis();
  }

  bool query(int n)
  {
    StaticJsonDocument<1536> req;
    req["token"] = UNWIRED_TOKEN;
    JsonObject fb = req.createNestedObject("fallbacks");
    fb["ipf"] = 0; // jangan tebak dari IP (bisa salah kota)
    JsonArray wifi = req.createNestedArray("wifi");
    for (int i = 0; i < n && i < LOC_MAX_AP; i++)
    {
      JsonObject ap = wifi.createNestedObject();
      ap["bssid"] = WiFi.BSSIDstr(i);
      ap["channel"] = WiFi.channel(i);
      ap["signal"] = WiFi.RSSI(i);
    }
    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.begin(client, UNWIRED_URL);
    http.addHeader("Content-Type", "application/json");
    http.setConnectTimeout(5000);
    http.setTimeout(5000);
    int code = http.POST(body);
    String payload = code > 0 ? http.getString() : String();
    http.end();

    StaticJsonDocument<768> res;
    if (code != 200 || deserializeJson(res, payload) ||
        strcmp(res["status"] | "", "ok") != 0)
    {
      Serial.printf("[LOCATION] Gagal: HTTP %d %s\n", code, payload.c_str());
      return false;
    }
    int accuracy = res["accuracy"] | 1000000;
    if (!res.containsKey("lat") || !res.containsKey("lon") || accuracy > LOC_MAX_ACCURACY_M)
    {
      Serial.printf("[LOCATION] Ditolak, terlalu kasar: %s\n", payload.c_str());
      return false;
    }

    set(res["lat"].as<double>(), res["lon"].as<double>());
    save();
    Serial.printf("[LOCATION] WiFi: %.6f, %.6f (+-%d m)\n", lat_, lng_, accuracy);
    return true;
  }

  GpsService *gps_;
  double lat_ = 0, lng_ = 0;
  bool valid_ = false, scanning_ = false, tried_ = false, hadGps_ = false, gpsSaved_ = false;
  uint32_t logMs_ = 0, startMs_ = 0, tryMs_ = 0, waitMs_ = 0, lastGpsMs_ = 0, savedMs_ = 0;
};

#endif
