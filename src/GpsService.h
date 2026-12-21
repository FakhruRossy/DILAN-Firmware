#ifndef GPSSERVICE_H
#define GPSSERVICE_H

#include <Arduino.h>
#include <TinyGPSPlus.h>

#include "TaskService.h"
#include "DataPacket.h"

class GpsService : public TaskService {
public:
  GpsService(HardwareSerial* serialPort, int rxPin, int txPin, uint32_t baudRate)
    : serial_(serialPort), rx_(rxPin), tx_(txPin), baud_(baudRate) {}

  // True while position, date and time were all refreshed recently (GPS_FIX_MAX_AGE_MS).
  // Based on age, not on TinyGPS "isUpdated()": that flag is cleared the moment a value is read,
  // so the old check was already false by the time TimeService asked (GPS time never worked).
  // Date/time alone are not enough: a module without a fix can output a made-up time.
  bool hasFix() const {
    return gps_.location.isValid() && gps_.date.isValid() && gps_.time.isValid() &&
           gps_.location.age() < GPS_FIX_MAX_AGE_MS &&
           gps_.date.age() < GPS_FIX_MAX_AGE_MS &&
           gps_.time.age() < GPS_FIX_MAX_AGE_MS;
  }

  bool datetimeFix() const {
    return gps_.date.isValid() && gps_.time.isValid() &&
           gps_.date.age() < GPS_FIX_MAX_AGE_MS && gps_.time.age() < GPS_FIX_MAX_AGE_MS;
  }

  // Milliseconds since the GPS time (getTime*/getDate*) was received. Add it to the
  // reported time to get "now".
  uint32_t getTimeAgeMs() const { return gps_.time.age(); }

  double getLatitude() const    { return latitude_;   }
  double getLongitude() const   { return longitude_;  }
  double getAltitude() const    { return altitude_;   }

  String getDatestamp() const   { return String(datestamp_);  }
  String getTimestamp() const   { return String(timestamp_);  }

  uint8_t getDateDay() const    { return dateDay_;    }
  uint8_t getDateMonth() const  { return dateMonth_;  }
  uint16_t getDateYear() const  { return dateYear_;   }

  uint8_t getTimeSec() const    { return timeSec_;    }
  uint8_t getTimeMin() const    { return timeMin_;    }
  uint8_t getTimeHour() const   { return timeHour_;   }

protected:
  void onStart() override {
    serial_->begin(baud_, SERIAL_8N1, rx_, tx_);
  }

  void onUpdate() override {
    startPoint_ = millis();
    while ((serial_->available() > 0) && (millis() - startPoint_ < GPS_TASK_TIMEOUT_MS)) {
      gps_.encode(serial_->read());
    }
    
    if(!hasFix()) return;
    
    latitude_    = gps_.location.lat();
    longitude_   = gps_.location.lng();

    altitude_    = gps_.altitude.meters();

    dateDay_     = gps_.date.day();
    dateMonth_   = gps_.date.month();
    dateYear_    = gps_.date.year();

    timeSec_     = gps_.time.second();
    timeMin_     = gps_.time.minute();
    timeHour_    = gps_.time.hour();

    snprintf(datestamp_, sizeof(datestamp_), "%02u/%02u/%04u", dateDay_, dateMonth_, dateYear_);
    snprintf(timestamp_, sizeof(timestamp_), "%02u:%02u:%02u", timeHour_, timeMin_, timeSec_);
  }

private:
  HardwareSerial* serial_ = nullptr;
  int rx_;
  int tx_;
  uint32_t baud_;
  TinyGPSPlus gps_;

  double latitude_   = -6.175386088415766;
  double longitude_  = 106.82714816591619;
  double altitude_   = 0;

  uint8_t dateDay_   = 0;
  uint8_t dateMonth_ = 0;
  uint16_t dateYear_ = 0;

  uint8_t timeSec_   = 0;
  uint8_t timeMin_   = 0;
  uint8_t timeHour_  = 0;

  uint32_t startPoint_ = 0;

  char datestamp_[12];
  char timestamp_[10];
};

#endif