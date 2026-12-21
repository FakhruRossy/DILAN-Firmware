#ifndef TIMESERVICE_H
#define TIMESERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#include <RTClib.h>
#include <esp_sntp.h>

#include "TaskService.h"
#include "DataPacket.h"
#include "GpsService.h"

class TimeService : public TaskService {
public:
  TimeService(TwoWire* wireInstance,
              GpsService* gpsService,
              const char* ntpServer = "pool.ntp.org",
              int32_t gmtOffsetSec = 0,
              int16_t daylightOffsetSec = 0)
    : wireInstance_(wireInstance),
      gpsService_(gpsService),
      ntpServer_(ntpServer),
      gmtOffsetSec_(gmtOffsetSec),
      daylightOffsetSec_(daylightOffsetSec) {
    memset(&defaultTm_, 0, sizeof(defaultTm_));
    defaultTm_.tm_year = 2000 - 1900;
    defaultTm_.tm_mon  = 1;
    defaultTm_.tm_mday = 1;
    defaultTm_.tm_hour = 12;
    defaultTm_.tm_min  = 30;
    defaultTm_.tm_sec  = 15;
  }

  void setDefaultDate(uint16_t year, uint8_t month, uint8_t day,
                      uint8_t hour, uint8_t minute, uint8_t second) {
    defaultTm_.tm_year = year - 1900;
    defaultTm_.tm_mon  = month - 1;
    defaultTm_.tm_mday = day;
    defaultTm_.tm_hour = hour;
    defaultTm_.tm_min  = minute;
    defaultTm_.tm_sec  = second;

    defaultDate_ = DateTime(defaultTm_.tm_year + 1900,
                            defaultTm_.tm_mon + 1,
                            defaultTm_.tm_mday,
                            defaultTm_.tm_hour,
                            defaultTm_.tm_min,
                            defaultTm_.tm_sec);

    // Newest date accepted from NTP/GPS. It used to be default + 2 years (= 2027-08-17), after which
    // every NTP/GPS time was rejected and the RTC was reset to the default date on boot.
    maxDate_ = DateTime(defaultTm_.tm_year + TIME_MAX_YEARS_AHEAD + 1900,
                        defaultTm_.tm_mon + 1,
                        defaultTm_.tm_mday,
                        defaultTm_.tm_hour,
                        defaultTm_.tm_min,
                        defaultTm_.tm_sec);
  }

  String getDatestamp() const { return String(datestamp_); }
  String getTimestamp() const { return String(timestamp_); }

  uint8_t getDateDay() const  { return dateDay_; }
  uint8_t getDateMonth() const{ return dateMonth_; }
  uint16_t getDateYear() const{ return dateYear_; }

  uint8_t getTimeSec() const  { return timeSec_; }
  uint8_t getTimeMin() const  { return timeMin_; }
  uint8_t getTimeHour() const { return timeHour_; }

  // While true the RTC is never corrected (used while a medicine alarm is active, so the
  // clock cannot jump under the alarm). The correction is simply done afterwards.
  void setHoldCorrection(bool hold) { holdCorrection_ = hold; }
  bool isSynced() const { return syncedTime_; }

protected:
  void onStart() override {
    rtc_.begin(wireInstance_);
    updateCacheFromRtc();

    // Internet time first (waits at most 5 s for the first SNTP answer, same as before).
    if (WiFi.status() == WL_CONNECTED) {
      startSntp();
      uint32_t waitStart = millis();
      while (!sntpSeen_ && millis() - waitStart < 5000) delay(50);

      if (getNtpTime(ntpNow_) && inValidRange(ntpNow_)) {
        syncedTime_ = setCurrentDate(ntpNow_);
        updateCacheFromRtc();
      }
    }

    // GPS if there is no internet time
    if (!syncedTime_ && getGpsTimeWithOffset(gpsNow_) && inValidRange(gpsNow_)) {
      syncedTime_ = setCurrentDate(gpsNow_);
      updateCacheFromRtc();
    }

    // Fallback to default if both fail and RTC time is out of range.
    // (Alarms keep running on whatever the RTC shows, also when it is not valid.)
    if (!syncedTime_) {
      rtcNow_ = rtc_.now();
      if (rtcNow_ < defaultDate_ || rtcNow_ > maxDate_) {
        rtc_.adjust(defaultDate_);
        updateCacheFromRtc();
      }
    }

    if (syncedTime_) lastSyncMs_ = millis();
  }

  // Runs every tick: refreshes the cached time. A (re)sync against NTP/GPS is attempted
  //  - until the first success after boot, and
  //  - every TIME_RESYNC_INTERVAL_MS (6 h) after that,
  // retrying every TIME_SYNC_RETRY_MS while no reference is available.
  // The RTC is only written when it differs more than TIME_MAX_OFFSET_SEC (5 s).
  void onUpdate() override {
    updateCacheFromRtc();

    if (holdCorrection_) return;

    uint32_t now = millis();
    if (syncedTime_ && now - lastSyncMs_ < TIME_RESYNC_INTERVAL_MS) return;
    if (attempted_ && now - lastAttemptMs_ < TIME_SYNC_RETRY_MS) return;
    attempted_ = true;
    lastAttemptMs_ = now;

    if (WiFi.status() == WL_CONNECTED) startSntp(); // only does something the first time

    DateTime ref;
    const char* source = "NTP";
    if (!getNtpTime(ref)) {
      source = "GPS";
      if (!getGpsTimeWithOffset(ref)) return;
    }
    if (!inValidRange(ref)) return;

    rtcNow_ = rtc_.now();
    int32_t offset = (int32_t)(ref.unixtime() - rtcNow_.unixtime());
    if (abs(offset) > TIME_MAX_OFFSET_SEC) {
      if (!setCurrentDate(ref)) return;
      Serial.printf("[TIME] RTC corrected by %ld s (%s)\n", (long)offset, source);
    }
    syncedTime_ = true;
    lastSyncMs_ = now;
  }

private:
  bool inValidRange(const DateTime& t) const {
    return t > defaultDate_ && t < maxDate_;
  }

  // SNTP keeps the system clock updated in the background after configTime(); the callback
  // records when that last happened, so an old system clock is never used as a reference.
  static void sntpCallback(struct timeval* tv) {
    sntpSeen_ = true;
    lastSntpMs_ = millis();
  }

  void startSntp() {
    if (sntpStarted_) return;
    sntp_set_time_sync_notification_cb(sntpCallback);
    configTime(gmtOffsetSec_, daylightOffsetSec_, ntpServer_);
    sntpStarted_ = true;
  }

  // System clock (local time, set by SNTP) as DateTime. False if SNTP never answered or
  // its last answer is older than TIME_NTP_FRESH_MS. Never blocks.
  bool getNtpTime(DateTime& out) const {
    if (!sntpSeen_ || millis() - lastSntpMs_ > TIME_NTP_FRESH_MS) return false;
    time_t nowSec = time(nullptr);
    struct tm t;
    localtime_r(&nowSec, &t);
    if (t.tm_year + 1900 < 2020) return false;
    out = DateTime(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    return true;
  }

  bool setCurrentDate(const DateTime& newTime) {
    if (newTime > defaultDate_) {
      rtc_.adjust(newTime);
      updateCacheFromRtc();
      return true;
    }
    return false;
  }

  void updateCacheFromRtc() {
    // DateTime now = rtc_.now();
    timeBuffer_ = rtc_.now();
    dateDay_    = timeBuffer_.day();
    dateMonth_  = timeBuffer_.month();
    dateYear_   = timeBuffer_.year();
    timeSec_    = timeBuffer_.second();
    timeMin_    = timeBuffer_.minute();
    timeHour_   = timeBuffer_.hour();
    snprintf(datestamp_, sizeof(datestamp_), "%02u/%02u/%04u", dateDay_, dateMonth_, dateYear_);
    snprintf(timestamp_, sizeof(timestamp_), "%02u:%02u:%02u", timeHour_, timeMin_, timeSec_);
  }

  // GPS time (UTC) + local offset + the time it has been waiting since it was received.
  bool getGpsTimeWithOffset(DateTime& out) {
    if (!gpsService_ || !gpsService_->hasFix()) {
      return false;
    }

    uint16_t year = gpsService_->getDateYear();
    if (year < 2020 || year > 2099) return false; // module default / week-rollover dates

    out = DateTime(
      year,
      gpsService_->getDateMonth(),
      gpsService_->getDateDay(),
      gpsService_->getTimeHour(),
      gpsService_->getTimeMin(),
      gpsService_->getTimeSec()
    );

    out = out + TimeSpan(gmtOffsetSec_ + (int32_t)(gpsService_->getTimeAgeMs() / 1000));
    return true;
  }

  TwoWire* wireInstance_ = nullptr;
  GpsService* gpsService_ = nullptr;
  RTC_DS3231 rtc_;
  struct tm defaultTm_;
  struct tm tempNtp_;
  const char* ntpServer_;
  int32_t gmtOffsetSec_;
  int16_t daylightOffsetSec_;

  DateTime defaultDate_;
  DateTime maxDate_;

  DateTime timeBuffer_;
  DateTime ntpNow_;
  DateTime gpsNow_;
  DateTime rtcNow_;

  bool syncedTime_ = false;
  bool holdCorrection_ = false;
  bool attempted_ = false;
  bool sntpStarted_ = false;
  uint32_t lastSyncMs_ = 0;
  uint32_t lastAttemptMs_ = 0;

  inline static volatile bool sntpSeen_ = false;
  inline static volatile uint32_t lastSntpMs_ = 0;
  uint8_t dateDay_ = 0;
  uint8_t dateMonth_ = 0;
  uint16_t dateYear_ = 0;
  uint8_t timeSec_ = 0;
  uint8_t timeMin_ = 0;
  uint8_t timeHour_ = 0;
  char datestamp_[12];
  char timestamp_[10];
};

#endif