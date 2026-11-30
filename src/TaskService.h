#ifndef TASKSERVICE_H
#define TASKSERVICE_H

#include <Arduino.h>

class TaskService {
public:
  virtual ~TaskService() = default;

  void begin() {
    onStart();
    lastUpdate = millis();
  }

  void update() {
    if (millis() - lastUpdate >= interval) {
      lastUpdate = millis();
      onUpdate();
    }
  }

  void setInterval(unsigned long intervalMs) {
    interval = intervalMs;
  }

protected:
  virtual void onStart() = 0;
  virtual void onUpdate() = 0;

  unsigned long lastUpdate = 0;
  unsigned long interval = 1000;
};

#endif