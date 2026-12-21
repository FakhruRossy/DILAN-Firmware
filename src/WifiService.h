#ifndef WIFISERVICE_H
#define WIFISERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <functional>
#include <string.h>

#include "TaskService.h"
#include "DataPacket.h"

class WifiService : public TaskService {
public:
  WifiService(const char* deviceHostname, const char* fallbackSsid, const char* fallbackPassword) {
    strncpy(deviceHostname_, deviceHostname, WIFI_HOSTNAME_MAX_LENGTH - 1);
    deviceHostname_[WIFI_HOSTNAME_MAX_LENGTH - 1] = '\0';

    strncpy(fallbackSsid_, fallbackSsid, WIFI_SSID_MAX_LENGTH - 1);
    fallbackSsid_[WIFI_SSID_MAX_LENGTH - 1] = '\0';

    strncpy(fallbackPassword_, fallbackPassword, WIFI_PASS_MAX_LENGTH - 1);
    fallbackPassword_[WIFI_PASS_MAX_LENGTH - 1] = '\0';
  }

  void setUserCredentials(const char* ssid, const char* password) {
    auto hasWhitespace = [](const char* str) -> bool {
      for (size_t i = 0; str[i] != '\0'; ++i) {
        if (isspace(static_cast<unsigned char>(str[i]))) {
          return true;
        }
      }
      return false;
    };

    auto isValidChars = [](const char* str) -> bool {
      for (size_t i = 0; str[i] != '\0'; ++i) {
        char c = str[i];
        if (!isAlphaNumeric(c) && c != '_' && c != '-') {
          return false;
        }
      }
      return true;
    };

    if (ssid && password &&
        ssid[0] != '\0' && password[0] != '\0' &&
        !hasWhitespace(ssid) && !hasWhitespace(password) &&
        isValidChars(ssid) && isValidChars(password)) {
      
      strncpy(userSsid_, ssid, WIFI_SSID_MAX_LENGTH - 1);
      userSsid_[WIFI_SSID_MAX_LENGTH - 1] = '\0';

      strncpy(userPassword_, password, WIFI_PASS_MAX_LENGTH - 1);
      userPassword_[WIFI_PASS_MAX_LENGTH - 1] = '\0';

      useFallbackWifi_ = false;
    }
    else {
      userSsid_[0] = '\0';
      userPassword_[0] = '\0';
      useFallbackWifi_ = true;
    }
  }

  void setRunWithoutWifi(bool offlineMode) {
    offlineMode_ = offlineMode;
  }

  const char* getUserSsid() const { return userSsid_; }
  const char* getUserPassword() const { return userPassword_; }

  bool isConnected() const { return WiFi.isConnected(); }

  // Drops the current link; the normal reconnect logic in onUpdate() then builds a fresh one
  // (new DHCP lease and DNS). If it cannot reconnect in time the existing restart rule applies.
  void forceReconnect() {
    WiFi.disconnect();
    reconnectStartTime_ = 0;
  }
  String getWifiSsid() const { return WiFi.SSID(); }
  int8_t getWifiRssi() const { return WiFi.RSSI(); }
  String getIpAddress() const { return WiFi.localIP().toString(); }

  void onConnect(std::function<void()> callback)   { onConnectCallback = callback; }
  void onReconnect(std::function<void()> callback) { onReconnectCallback = callback; }
  void onDisconnect(std::function<void()> callback){ onDisconnectCallback = callback; }

protected:
  void onStart() override {
    WiFi.onEvent(handleWiFiEvent);
    WiFi.disconnect();
    delay(1000);
    WiFi.setHostname(deviceHostname_);
    WiFi.mode(WIFI_STA);

    const char* ssid     = useFallbackWifi_ ? fallbackSsid_ : userSsid_;
    const char* password = useFallbackWifi_ ? fallbackPassword_ : userPassword_;

    Serial.println();
    Serial.printf("Connecting to Wi-Fi Network | SSID:%s | Password:%s\n", ssid, password);
    WiFi.begin(ssid, password);

    Serial.print("Connecting");
    startTime_ = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startTime_ < WIFI_CONNECT_TIMEOUT_MS) {
      Serial.print(".");
      delay(500);
    }
    Serial.println();

    if (WiFi.status() != WL_CONNECTED && !useFallbackWifi_) {
      // Fallback attempt
      WiFi.disconnect();
      delay(1000);
      WiFi.mode(WIFI_STA);

      Serial.printf("[FALLBACK] Connecting to Wi-Fi Network | SSID:%s | Password:%s\n", fallbackSsid_, fallbackPassword_);
      WiFi.begin(fallbackSsid_, fallbackPassword_);

      Serial.print("Connecting");
      startTime_ = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - startTime_ < WIFI_CONNECT_TIMEOUT_MS) {
        Serial.print(".");
        delay(500);
      }
      Serial.println();

      if (WiFi.status() == WL_CONNECTED) {
        useFallbackWifi_ = true;
      }
    }

    if (WiFi.status() != WL_CONNECTED && !offlineMode_) {
      Serial.println("Cant connect to Wi-Fi, restarting ESP32...");
      WiFi.disconnect();
      delay(1000);
      ESP.restart();
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("Connected to WiFi Network!");
      Serial.print("SSID: ");
      Serial.println(WiFi.SSID());
      Serial.print("IP Address: ");
      Serial.println(WiFi.localIP().toString());
    }
  }

  void onUpdate() override {
    wl_status_t status = WiFi.status();

    if (status == WL_CONNECTED) {
      if (reconnectStartTime_ > 0) {
        Serial.println("Connected to WiFi Network!");
        Serial.print("SSID: ");
        Serial.println(WiFi.SSID());
        Serial.print("IP Address: ");
        Serial.println(WiFi.localIP().toString());
        if (onReconnectCallback) onReconnectCallback();
      }
      else {
        if (onConnectCallback) onConnectCallback();
      }
      reconnectStartTime_ = 0;
      return;
    }
    else {
      if (reconnectStartTime_ == 0) {
        WiFi.disconnect();
        if (onDisconnectCallback) onDisconnectCallback();
        if (useFallbackWifi_) {
          WiFi.begin(fallbackSsid_, fallbackPassword_);
        } else {
          WiFi.begin(userSsid_, userPassword_);
        }
        reconnectStartTime_ = millis();
        Serial.printf("Disconnected from WiFi, reconnecting... (timeout %ums)\n", WIFI_CONNECT_TIMEOUT_MS);
      }
    }

    if (reconnectStartTime_ > 0 && millis() - reconnectStartTime_ > WIFI_CONNECT_TIMEOUT_MS) {
      if (offlineMode_) { reconnectStartTime_ = 0; return; }
      Serial.println("Cant connect to Wi-Fi, restarting ESP32...");
      WiFi.disconnect();
      delay(1000);
      ESP.restart();
    }
  }

private:
  char deviceHostname_[WIFI_HOSTNAME_MAX_LENGTH] = "DiaryLansia";
  char userSsid_[WIFI_SSID_MAX_LENGTH]           = "";
  char userPassword_[WIFI_PASS_MAX_LENGTH]       = "";
  char fallbackSsid_[WIFI_SSID_MAX_LENGTH]       = "";
  char fallbackPassword_[WIFI_PASS_MAX_LENGTH]   = "";

  bool useFallbackWifi_           = true;
  bool offlineMode_               = true;
  uint32_t startTime_             = 0;
  uint32_t reconnectStartTime_    = 0;

  inline static std::function<void()> onConnectCallback    = nullptr;
  inline static std::function<void()> onReconnectCallback  = nullptr;
  inline static std::function<void()> onDisconnectCallback = nullptr;

  static void handleWiFiEvent(WiFiEvent_t event) {
    // Optional detailed event handling
  }
};

#endif // WIFISERVICE_H