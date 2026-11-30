#ifndef TIMESERVICE_H
#define TIMESERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#include <RTClib.h>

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

    maxDate_ = DateTime(defaultTm_.tm_year + 2 + 1900,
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

protected:
  void onStart() override {
    rtc_.begin(wireInstance_);

    updateCacheFromRtc();
    if(WiFi.status() == WL_CONNECTED) {
      configTime(gmtOffsetSec_, daylightOffsetSec_, ntpServer_);
      // struct tm tempNtp;
      if (getLocalTime(&tempNtp_)) {
        ntpNow_ = DateTime(tempNtp_.tm_year + 1900,
                           tempNtp_.tm_mon + 1,
                           tempNtp_.tm_mday,
                           tempNtp_.tm_hour,
                           tempNtp_.tm_min,
                           tempNtp_.tm_sec);

        if (ntpNow_ > defaultDate_ && ntpNow_ < maxDate_) {               
          syncedTime_ = setCurrentDate(ntpNow_);
          updateCacheFromRtc();
        }
      }
    }

    // Try GPS if NTP fails
    // DateTime gpsNow;
    updateCacheFromRtc();
    if (!syncedTime_ && getGpsTimeWithOffset(gpsNow_)) {
      if (gpsNow_ > defaultDate_ && gpsNow_ < maxDate_) {
        syncedTime_ = setCurrentDate(gpsNow_);
        updateCacheFromRtc();
      }
    }

    // Fallback to default if both fail and RTC time is too old
    updateCacheFromRtc();
    if (!syncedTime_) {
      // DateTime rtcNow_ = rtc_.now();
      rtcNow_ = rtc_.now();
      if (rtcNow_ < defaultDate_ || rtcNow_ > maxDate_) {
        rtc_.adjust(defaultDate_);
        updateCacheFromRtc();
      }
    }
  }

  void onUpdate() override {
    updateCacheFromRtc();
    if(syncedTime_) return;

    // Try NTP first
    updateCacheFromRtc();
    if(WiFi.status() == WL_CONNECTED) {
      configTime(gmtOffsetSec_, daylightOffsetSec_, ntpServer_);
      // struct tm tempNtp;
      if (getLocalTime(&tempNtp_)) {
        // DateTime rtcNow_ = rtc_.now();
        rtcNow_ = rtc_.now();
        ntpNow_ = DateTime(tempNtp_.tm_year + 1900,
                           tempNtp_.tm_mon + 1,
                           tempNtp_.tm_mday,
                           tempNtp_.tm_hour,
                           tempNtp_.tm_min,
                           tempNtp_.tm_sec);

        if(ntpNow_ < defaultDate_ || ntpNow_ > maxDate_) return;

        int32_t offset = ntpNow_.unixtime() - rtcNow_.unixtime();
        if (abs(offset) > TIME_MAX_OFFSET_SEC) {
          syncedTime_ = setCurrentDate(ntpNow_);
        }
        else {
          syncedTime_ = true;
        }
      }
    }

    // If NTP fails, try GPS
    // DateTime gpsNow;
    updateCacheFromRtc();
    if (!syncedTime_ && getGpsTimeWithOffset(gpsNow_)) {
      // DateTime rtcNow_ = rtc_.now();
      if(gpsNow_ < defaultDate_ || gpsNow_ > maxDate_) return;
      rtcNow_ = rtc_.now();
      int32_t offset = gpsNow_.unixtime() - rtcNow_.unixtime();
      if (abs(offset) > TIME_MAX_OFFSET_SEC) {
        syncedTime_ = setCurrentDate(gpsNow_);
      } else {
        syncedTime_ = true;
      }
    }
  }

private:
  bool setCurrentDate(const DateTime& newTime) {
    DateTime defaultDate(defaultTm_.tm_year + 1900,
                         defaultTm_.tm_mon + 1,
                         defaultTm_.tm_mday,
                         defaultTm_.tm_hour,
                         defaultTm_.tm_min,
                         defaultTm_.tm_sec);
    if (newTime > defaultDate) {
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

  bool getGpsTimeWithOffset(DateTime& out) {
    if (!gpsService_ || !gpsService_->hasFix()) {
      return false;
    }
    
    out = DateTime(
      gpsService_->getDateYear(),
      gpsService_->getDateMonth(),
      gpsService_->getDateDay(),
      gpsService_->getTimeHour(),
      gpsService_->getTimeMin(),
      gpsService_->getTimeSec()
    );

    out = out + TimeSpan(gmtOffsetSec_);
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