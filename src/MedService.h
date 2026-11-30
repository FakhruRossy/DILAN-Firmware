#ifndef MEDSERVICE_H
#define MEDSERVICE_H

#include <Arduino.h>
#include <uEEPROMLib.h>

#include "TaskService.h"
#include "SupabaseService.h"
#include "DataPacket.h"
#include "TimeService.h" 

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
      eeprom_(eeprom),
      medicines_(medicines),
      medicineCount_(medicineCount),
      dueMedicines_(dueMedicines),
      dueCount_(dueCount),
      pendingCount_(0),
      supabaseUpdatedAt_(supabaseUpdatedAt) {}

  bool loadFromEeprom() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Loading data from eeprom..."));

    eeprom_->eeprom_read(EEPROM_MED_START_ADDR, (byte*)&medicineCount_, sizeof(medicineCount_));
    if (medicineCount_ > MAX_MEDICINES) medicineCount_ = 0;
    eeprom_->eeprom_read(EEPROM_MED_START_ADDR + sizeof(medicineCount_), (byte*)medicines_, sizeof(MedicineData) * MAX_MEDICINES);
    //eeprom_->eeprom_read(EEPROM_MED_START_ADDR + sizeof(medicineCount_) + (sizeof(MedicineData) * MAX_MEDICINES), (byte*)&supabaseUpdatedAt_, sizeof(supabaseUpdatedAt_));
    return true;
  }

  bool saveToEeprom() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Saving data to eeprom..."));

    eeprom_->eeprom_write(EEPROM_MED_START_ADDR, medicineCount_);
    eeprom_->eeprom_write(EEPROM_MED_START_ADDR + sizeof(medicineCount_), (byte*)medicines_, sizeof(MedicineData) * MAX_MEDICINES);
    //eeprom_->eeprom_write(EEPROM_MED_START_ADDR + sizeof(medicineCount_) + (sizeof(MedicineData) * MAX_MEDICINES), supabaseUpdatedAt_);
    return true;
  }

  bool syncFromSupabase() {
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Sync data from supabase..."));

    lastestUpdateAt_ = 0;
    if (!supabase_->fetchAllMedicineData(medicines_, medicineCount_, lastestUpdateAt_)) {
      if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Failed to sync medicine data from supabase."));

      return false;
    }
    if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Data synced successfully!"));

    // if(lastestUpdateAt_ > supabaseUpdatedAt_) {
    //   if(ENABLE_SERIAL_MONITOR_DEBUG_ALL) Serial.println(F("[MED_SERVICE] Data saved on eeprom!"));

    //   supabaseUpdatedAt_ = lastestUpdateAt_;
    //   saveToEeprom();
    // }

    saveToEeprom();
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

    saveToEeprom();
    cachePendingUpdate(sched.medicineStatusId, sched.taken);
    return true;
  }

  void flushPendingUpdates() {
    if (pendingCount_ == 0) return;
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
    updateDueMedicines();
    // flushPendingUpdates();
  }

private:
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
  uEEPROMLib* eeprom_ = nullptr;

  MedicineData* medicines_ = nullptr;
  size_t& medicineCount_;
  uint32_t& supabaseUpdatedAt_;
  uint32_t lastestUpdateAt_;

  DueMedicineIndex* dueMedicines_ = nullptr;
  size_t& dueCount_;

  uint32_t startTime_ = 0;
  PendingUpdate pendingUpdates_[MAX_PENDING_UPDATES];
  size_t pendingCount_;
};

#endif // MEDSERVICE_H