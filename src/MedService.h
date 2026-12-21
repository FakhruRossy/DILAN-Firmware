#ifndef MEDSERVICE_H
#define MEDSERVICE_H

#include <Arduino.h>
#include <uEEPROMLib.h>
#include <time.h>

#include "TaskService.h"
#include "SupabaseService.h"
#include "DataPacket.h"
#include "TimeService.h" 
#include "EepromStore.h"

#define DATE_STABLE_READS 3           // identical RTC date this many times (1 per second) before use
#define SERVER_TAKEN_GRACE_MINUTES 10 // after 00:00, do not take "taken" from server (cron / clock skew)
#define EEPROM_RETRY_MS 30000UL       // retry pace after a failed EEPROM write

class MedService : public TaskService {
public:
  MedService(SupabaseService* supabase,
             TimeService* timeService,
             uEEPROMLib* eeprom,
             MedicineData* medicines,
             size_t& medicineCount,
             DueMedicineIndex* dueMedicines,
             size_t& dueCount,
             uint32_t& supabaseUpdatedAt)
    : supabase_(supabase),
      timeService_(timeService),
      store_(eeprom),
      medicines_(medicines),
      medicineCount_(medicineCount),
      dueMedicines_(dueMedicines),
      dueCount_(dueCount),
      pendingCount_(0),
      supabaseUpdatedAt_(supabaseUpdatedAt) {}

  bool loadFromEeprom() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Loading data from eeprom..."));

    bool ok = store_.load(medicines_, medicineCount_, takenDate_);

    if (!ok || !isLoadedDataValid()) {
      if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Eeprom data invalid, starting empty (will be filled by sync)."));
      medicineCount_ = 0;
      takenDate_ = 0;
      memset(medicines_, 0, sizeof(MedicineData) * MAX_MEDICINES);
    }
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.printf("[MED_SERVICE] Loaded medicines=%u taken date=%u\n", (unsigned)medicineCount_, (unsigned)takenDate_);
    return true;
  }

  // Saves the whole list (only needed when the list itself changed).
  bool saveToEeprom() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Saving data to eeprom..."));

    baseDirty_ = !store_.saveBase(medicines_, medicineCount_, takenDate_);
    if (!baseDirty_) takenDirty_ = false;
    lastSaveTry_ = millis();
    return !baseDirty_;
  }

  // Saves only the taken flags and their date (a few bytes).
  bool saveTakenToEeprom() {
    if (baseDirty_) return saveToEeprom(); // flags must never refer to an unsaved list

    takenDirty_ = !store_.saveTaken(medicines_, medicineCount_, takenDate_);
    lastSaveTry_ = millis();
    return !takenDirty_;
  }

  // Atomic sync: data is downloaded into a staging buffer first. The live list
  // (medicines_) is replaced only when the whole download succeeded, so a failed or
  // partial sync can never erase alarms.
  bool syncFromSupabase() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Sync data from supabase..."));

    size_t newCount = 0;
    lastestUpdateAt_ = 0;
    memset(stagingMedicines_, 0, sizeof(stagingMedicines_));

    if (!supabase_->fetchAllMedicineData(stagingMedicines_, newCount, lastestUpdateAt_)) {
      if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Failed to sync medicine data from supabase, keeping current data."));

      return false;
    }

    // A valid but empty answer while we hold data is only accepted when it repeats
    // on two consecutive syncs (protects against a one-off odd answer from the server).
    if (newCount == 0 && medicineCount_ > 0) {
      if (++emptyAnswerStreak_ < 2) {
        if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Server returned no medicine, waiting for a second confirmation."));
        return false;
      }
    }
    if (newCount > 0) emptyAnswerStreak_ = 0;

    // Keep "taken" marks that were pressed on the device but not yet pushed to the server,
    // otherwise the stale server value would switch the alarm on again.
    for (size_t i = 0; i < newCount; i++) {
      for (size_t j = 0; j < stagingMedicines_[i].frequency; j++) {
        MedicineSchedule &sched = stagingMedicines_[i].schedule[j];
        for (size_t k = 0; k < pendingCount_; k++) {
          if (strncmp(pendingUpdates_[k].medicineStatusId, sched.medicineStatusId, MAX_STATUS_ID_LENGTH) == 0) {
            sched.taken = pendingUpdates_[k].taken;
            break;
          }
        }
      }
    }

    // Just after midnight the server may still hold yesterday's marks.
    if (inServerTakenGrace()) {
      for (size_t i = 0; i < newCount; i++) {
        for (size_t j = 0; j < stagingMedicines_[i].frequency; j++) {
          MedicineSchedule &sched = stagingMedicines_[i].schedule[j];
          if (sched.taken && !takenLocally(sched.medicineStatusId)) sched.taken = false;
        }
      }
    }

    bool listChanged = (newCount != medicineCount_) || !sameList(stagingMedicines_, medicines_);
    bool takenChanged = EepromStore::takenMask(stagingMedicines_, newCount) !=
                        EepromStore::takenMask(medicines_, medicineCount_);
    bool changed = listChanged || takenChanged;

    if (changed) {
      memcpy(medicines_, stagingMedicines_, sizeof(MedicineData) * MAX_MEDICINES);
      medicineCount_ = newCount;

      // Indexes in the due list refer to the old list, rebuild them from the new one.
      dueCount_ = 0;
      updateDueMedicines();

      if (listChanged) saveToEeprom();
      else saveTakenToEeprom();
    }

    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) {
      Serial.printf("[MED_SERVICE] Data synced successfully! medicines=%u changed=%s free heap=%u\n",
                    (unsigned)medicineCount_, changed ? "yes" : "no", (unsigned)ESP.getFreeHeap());
    }
    return true;
  }

  bool hasDueMedicines() const {
    // if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Retrieving due medicine count..."));

    return (dueCount_ > 0);
  }

  bool getDueMedicines(DueMedicineList* outList, size_t& count) {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Retrieving due medicine list..."));

    count = 0;
    for (size_t i = 0; i < dueCount_; i++) {
      if (count < MAX_MEDICINES) {
        const DueMedicineIndex& due = dueMedicines_[i];
        const MedicineData& med = medicines_[due.medicineIndex];
        const MedicineSchedule& sched = med.schedule[due.scheduleIndex];

        strncpy(outList[count].name, med.name, MAX_MED_NAME_LENGTH);
        outList[count].name[MAX_MED_NAME_LENGTH - 1] = '\0';
        outList[count].dosage = med.dosage;
        strncpy(outList[count].unit, med.unit, MAX_MED_UNIT_LENGTH);
        outList[count].unit[MAX_MED_UNIT_LENGTH - 1] = '\0';
        outList[count].hour = sched.hour;
        outList[count].minute = sched.minute;

        count++;
      }
    }
    return (count > 0);
  }

  bool confirmTaken(size_t dueIndex) {
    if (dueIndex >= dueCount_) return false;
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Confirm taken medicine, saving on eeprom and cache..."));

    DueMedicineIndex &dm = dueMedicines_[dueIndex];
    MedicineSchedule &sched = medicines_[dm.medicineIndex].schedule[dm.scheduleIndex];
    sched.taken = true;

    saveTakenToEeprom();
    cachePendingUpdate(sched.medicineStatusId, sched.taken);
    return true;
  }

  void flushPendingUpdates() {
    if (pendingCount_ == 0) return;

    // New day not processed yet: yesterday's marks must not reach the server after its reset.
    uint32_t today = rtcDate();
    if (takenDate_ != 0 && today > takenDate_) return;
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Flush pending update to supabase..."));

    startTime_ = millis();
    while (!supabase_->updateTakenStatusBatch(pendingUpdates_, pendingCount_) && (millis() - startTime_ < 5000) && pendingCount_ != 0);
  }

protected:
  void onStart() override {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Starting medicine service..."));

    loadFromEeprom();
    updateDueMedicines();
  }

  void onUpdate() override {
    checkDailyReset();
    retryFailedSave();
    updateDueMedicines();
    // flushPendingUpdates();
  }

private:
  bool isLoadedDataValid() const {
    if (medicineCount_ > MAX_MEDICINES) return false;

    for (size_t i = 0; i < medicineCount_; i++) {
      const MedicineData &med = medicines_[i];
      if (med.frequency > MAX_MED_SCHEDULE) return false;
      for (size_t j = 0; j < med.frequency; j++) {
        if (med.schedule[j].hour > 23 || med.schedule[j].minute > 59) return false;
      }
      if (memchr(med.name, '\0', MAX_MED_NAME_LENGTH) == nullptr) return false;
      if (memchr(med.unit, '\0', MAX_MED_UNIT_LENGTH) == nullptr) return false;
    }
    return true;
  }

  // ---------- date / daily reset ----------

  // Oldest date the clock may show: the day this firmware was built. A RTC that lost
  // its battery restarts at 2025-08-17 (TimeService default) and is therefore rejected.
  static uint32_t minValidDate() {
#ifdef DIARY_MIN_DATE
    return DIARY_MIN_DATE;
#else
    const char* d = __DATE__; // "Dec 21 2026"
    const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    uint32_t month = 1;
    for (uint32_t m = 0; m < 12; m++) {
      if (strncmp(d, months + 3 * m, 3) == 0) month = m + 1;
    }
    uint32_t day = (d[4] == ' ' ? 0 : d[4] - '0') * 10 + (d[5] - '0');
    uint32_t year = (uint32_t)atoi(d + 7);
    return year * 10000 + month * 100 + day;
#endif
  }

  // RTC date as yyyymmdd, 0 when it cannot be trusted.
  uint32_t rtcDate() const {
    uint32_t y = timeService_->getDateYear();
    uint32_t m = timeService_->getDateMonth();
    uint32_t d = timeService_->getDateDay();
    if (m < 1 || m > 12 || d < 1 || d > 31) return 0;
    uint32_t date = y * 10000 + m * 100 + d;
    if (date < minValidDate() || date > minValidDate() + 100000UL) return 0; // +10 years
    return date;
  }

  // True when the internet time (system clock, set by NTP) shows the same date.
  static bool confirmedByNtp(uint32_t date) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    uint32_t sys = (uint32_t)(t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
    return sys == date;
  }

  void checkDailyReset() {
    uint32_t today = rtcDate();
    if (today == 0) {
      stableReads_ = 0;
      return;
    }
    if (today != candidateDate_) {
      candidateDate_ = today;
      stableReads_ = 0;
    }
    if (stableReads_ < DATE_STABLE_READS) stableReads_++;
    if (stableReads_ < DATE_STABLE_READS || today == takenDate_) return;

    if (takenDate_ == 0) { // first valid date: remember it, nothing to reset
      takenDate_ = today;
      saveTakenToEeprom();
    } else if (today > takenDate_) {
      if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.printf("[MED_SERVICE] Daily reset: %u -> %u\n", (unsigned)takenDate_, (unsigned)today);
      EepromStore::applyMask(medicines_, medicineCount_, 0);
      pendingCount_ = 0;
      takenDate_ = today;
      saveTakenToEeprom();
      dueCount_ = 0;
      updateDueMedicines();
    } else if (confirmedByNtp(today)) { // stored date was in the future: correct it, no reset
      takenDate_ = today;
      saveTakenToEeprom();
    }
  }

  bool inServerTakenGrace() const {
    return takenDate_ != 0 && rtcDate() == takenDate_ &&
           timeService_->getTimeHour() == 0 && timeService_->getTimeMin() < SERVER_TAKEN_GRACE_MINUTES;
  }

  bool takenLocally(const char* statusId) const { // pending marks are also set in medicines_
    for (size_t i = 0; i < medicineCount_; i++) {
      for (size_t j = 0; j < medicines_[i].frequency; j++) {
        const MedicineSchedule &s = medicines_[i].schedule[j];
        if (s.taken && strncmp(s.medicineStatusId, statusId, MAX_STATUS_ID_LENGTH) == 0) return true;
      }
    }
    return false;
  }

  // Compares two lists while ignoring the taken flags.
  static bool sameList(const MedicineData* a, const MedicineData* b) {
    for (size_t i = 0; i < MAX_MEDICINES; i++) {
      MedicineData x, y;
      memcpy(&x, &a[i], sizeof(MedicineData));
      memcpy(&y, &b[i], sizeof(MedicineData));
      for (size_t j = 0; j < MAX_MED_SCHEDULE; j++) {
        x.schedule[j].taken = false;
        y.schedule[j].taken = false;
      }
      if (memcmp(&x, &y, sizeof(MedicineData)) != 0) return false;
    }
    return true;
  }

  void retryFailedSave() {
    if (!baseDirty_ && !takenDirty_) return;
    if (millis() - lastSaveTry_ < EEPROM_RETRY_MS) return;
    if (baseDirty_) saveToEeprom();
    else saveTakenToEeprom();
  }

  void updateDueMedicines() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Updating due medicine list..."));

    uint8_t nowHour = timeService_->getTimeHour();
    uint8_t nowMin  = timeService_->getTimeMin();
    int nowTotal = nowHour * 60 + nowMin;

    size_t writeIndex = 0;
    for (size_t i = 0; i < dueCount_; i++) {
      const DueMedicineIndex &dm = dueMedicines_[i];
      const MedicineSchedule &sched = medicines_[dm.medicineIndex].schedule[dm.scheduleIndex];
      int schedTotal = sched.hour * 60 + sched.minute;
      int diff = nowTotal - schedTotal;

      bool expired = (diff > ALARM_MED_WINDOW_MINUTES) || sched.taken;
      if (!expired) {
        if (writeIndex != i) {
          dueMedicines_[writeIndex] = dueMedicines_[i];
        }
        writeIndex++;
      }
    }
    dueCount_ = writeIndex;

    for (size_t i = 0; i < medicineCount_; i++) {
      for (size_t j = 0; j < medicines_[i].frequency; j++) {
        MedicineSchedule &sched = medicines_[i].schedule[j];
        int schedTotal = sched.hour * 60 + sched.minute;
        int diff = nowTotal - schedTotal;

        if (diff >= 0 && diff <= ALARM_MED_WINDOW_MINUTES && !sched.taken) {
          bool alreadyListed = false;
          for (size_t k = 0; k < dueCount_; k++) {
            if (dueMedicines_[k].medicineIndex == i &&
                dueMedicines_[k].scheduleIndex == j) {
              alreadyListed = true;
              break;
            }
          }
          if (!alreadyListed && dueCount_ < MAX_MEDICINES) {
            dueMedicines_[dueCount_].medicineIndex = i;
            dueMedicines_[dueCount_].scheduleIndex = j;
            dueCount_++;
          }
        }
      }
    }
  }

  void cachePendingUpdate(const char* id, bool taken) {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Updating pending update list..."));

    for (size_t i = 0; i < pendingCount_; i++) {
      if (strncmp(pendingUpdates_[i].medicineStatusId, id, MAX_STATUS_ID_LENGTH) == 0) {
        pendingUpdates_[i].taken = taken;
        return;
      }
    }

    if (pendingCount_ >= MAX_PENDING_UPDATES) {
      for (size_t j = 1; j < pendingCount_; j++) {
        pendingUpdates_[j - 1] = pendingUpdates_[j];
      }
      pendingCount_--;
    }

    strncpy(pendingUpdates_[pendingCount_].medicineStatusId, id, MAX_STATUS_ID_LENGTH);
    pendingUpdates_[pendingCount_].medicineStatusId[MAX_STATUS_ID_LENGTH - 1] = '\0';
    pendingUpdates_[pendingCount_].taken = taken;
    pendingCount_++;
  }

  SupabaseService* supabase_ = nullptr;
  TimeService* timeService_ = nullptr;
  EepromStore store_;
  uint32_t takenDate_ = 0;      // day (yyyymmdd) the taken flags belong to
  uint32_t candidateDate_ = 0;
  uint8_t stableReads_ = 0;
  bool baseDirty_ = false;
  bool takenDirty_ = false;
  uint32_t lastSaveTry_ = 0;

  MedicineData* medicines_ = nullptr;
  size_t& medicineCount_;
  uint32_t& supabaseUpdatedAt_;
  uint32_t lastestUpdateAt_;

  DueMedicineIndex* dueMedicines_ = nullptr;
  size_t& dueCount_;

  MedicineData stagingMedicines_[MAX_MEDICINES]; // static (not stack) buffer used by atomic sync
  uint8_t emptyAnswerStreak_ = 0;

  uint32_t startTime_ = 0;
  PendingUpdate pendingUpdates_[MAX_PENDING_UPDATES];
  size_t pendingCount_;
};

#endif // MEDSERVICE_H