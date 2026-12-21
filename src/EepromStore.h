#ifndef EEPROMSTORE_H
#define EEPROMSTORE_H

#include <Arduino.h>
#include <uEEPROMLib.h>

#include "DataPacket.h"

/*
  EEPROM layout (AT24C32, 4 KB, 32 byte pages):
    0     slot A  : header 24 B + 8 x 147 B  (1200 B)
    1216  slot B  : same
    2432  taken A : 24 B
    2464  taken B : 24 B
  The slot / record with the newest number is used, the other one is written next,
  so one valid copy survives a power cut during a write.
*/
class EepromStore {
public:
  explicit EepromStore(uEEPROMLib* eeprom) : eeprom_(eeprom) {}

  static const uint32_t SLOT_MAGIC  = 0x32444C44UL; // "DLD2"
  static const uint32_t TAKEN_MAGIC = 0x324B5444UL; // "DTK2"
  static const uint8_t  VERSION     = 2;

  static const size_t HEADER_SIZE = 24;
  static const size_t SCHED_SIZE  = 16 + 3;
  static const size_t MED_SIZE    = 16 + MAX_MED_NAME_LENGTH + 4 + MAX_MED_UNIT_LENGTH + 1 + MAX_MED_SCHEDULE * SCHED_SIZE;
  static const size_t IMAGE_SIZE  = HEADER_SIZE + MAX_MEDICINES * MED_SIZE;
  static const unsigned int SLOT_STRIDE = 1216;
  static const unsigned int TAKEN_ADDR  = EEPROM_MED_START_ADDR + 2 * SLOT_STRIDE;
  static const size_t TAKEN_SIZE = 24;

  static_assert(IMAGE_SIZE <= SLOT_STRIDE, "medicine image does not fit its slot");
  static_assert(MAX_MEDICINES * MAX_MED_SCHEDULE <= 32, "taken mask is 32 bit");

  static uint32_t takenMask(const MedicineData* meds, size_t count) {
    uint32_t mask = 0;
    for (size_t i = 0; i < count && i < MAX_MEDICINES; i++)
      for (size_t j = 0; j < meds[i].frequency && j < MAX_MED_SCHEDULE; j++)
        if (meds[i].schedule[j].taken) mask |= 1UL << (i * MAX_MED_SCHEDULE + j);
    return mask;
  }

  static void applyMask(MedicineData* meds, size_t count, uint32_t mask) {
    for (size_t i = 0; i < count && i < MAX_MEDICINES; i++)
      for (size_t j = 0; j < meds[i].frequency && j < MAX_MED_SCHEDULE; j++)
        meds[i].schedule[j].taken = (mask >> (i * MAX_MED_SCHEDULE + j)) & 1UL;
  }

  // Returns false when no valid slot exists (blank chip, old format, damaged data).
  // `date` is the day (yyyymmdd) the taken flags belong to, 0 = unknown.
  bool load(MedicineData* meds, size_t& count, uint32_t& date) {
    memset(meds, 0, sizeof(MedicineData) * MAX_MEDICINES);
    count = 0;
    date = 0;
    seq_ = 0;
    activeSlot_ = -1;
    ioError_ = false;
    scanTaken();

    uint8_t head[2][HEADER_SIZE];
    bool candidate[2];
    for (int s = 0; s < 2; s++) {
      candidate[s] = readRetry(slotAddr(s), head[s], HEADER_SIZE) &&
                     get32(head[s]) == SLOT_MAGIC && head[s][4] == VERSION && head[s][5] <= MAX_MEDICINES;
      if (candidate[s] && get32(head[s] + 8) > seq_) seq_ = get32(head[s] + 8);
    }

    int first = (candidate[1] && (!candidate[0] || get32(head[1] + 8) > get32(head[0] + 8))) ? 1 : 0;
    for (int n = 0; n < 2; n++) {
      int s = n == 0 ? first : 1 - first;
      if (!candidate[s]) continue;
      if (!readRetry(slotAddr(s), image_, IMAGE_SIZE)) continue;
      if (get32(image_ + 20) != imageCrc()) continue;

      activeSlot_ = s;
      count = image_[5];
      for (size_t i = 0; i < count; i++) decodeMed(image_ + HEADER_SIZE + i * MED_SIZE, meds[i]);

      uint32_t mask = get32(image_ + 12);
      date = get32(image_ + 16);
      const uint32_t slotSeq = get32(image_ + 8);

      // Newer taken record of the same list wins over the snapshot inside the slot.
      int best = -1;
      for (int t = 0; t < 2; t++)
        if (taken_[t].valid && taken_[t].seq == slotSeq && (best < 0 || taken_[t].counter > taken_[best].counter)) best = t;
      if (best >= 0) {
        mask = taken_[best].mask;
        date = taken_[best].date;
      }
      applyMask(meds, count, mask);
      loadedSeq_ = slotSeq;
      return true;
    }
    return false;
  }

  // Writes the whole list to the inactive slot. Header goes last.
  bool saveBase(const MedicineData* meds, size_t count, uint32_t date) {
    if (count > MAX_MEDICINES) return false;

    memset(image_, 0, IMAGE_SIZE);
    for (size_t i = 0; i < count; i++) {
      if (!encodeMed(meds[i], image_ + HEADER_SIZE + i * MED_SIZE)) {
        Serial.println(F("[EEPROM] ID is not a UUID, list NOT saved."));
        return false;
      }
    }
    if (ioError_) refreshSequence(); // never reuse a number after a failed read

    const uint32_t newSeq = seq_ + 1;
    const int target = activeSlot_ == 0 ? 1 : 0;
    put32(image_, SLOT_MAGIC);
    image_[4] = VERSION;
    image_[5] = (uint8_t)count;
    put32(image_ + 8, newSeq);
    put32(image_ + 12, takenMask(meds, count));
    put32(image_ + 16, date);
    put32(image_ + 20, imageCrc());

    seq_ = newSeq; // consumed even if the write fails
    if (!writeBytes(slotAddr(target) + HEADER_SIZE, image_ + HEADER_SIZE, IMAGE_SIZE - HEADER_SIZE)) return false;
    if (!writeBytes(slotAddr(target), image_, HEADER_SIZE)) return false;

    activeSlot_ = target;
    loadedSeq_ = newSeq;
    return true;
  }

  // Small write: only the taken flags and their date. Needs a saved list.
  bool saveTaken(const MedicineData* meds, size_t count, uint32_t date) {
    if (activeSlot_ < 0) return saveBase(meds, count, date);

    int newest = -1;
    for (int t = 0; t < 2; t++)
      if (taken_[t].valid && (newest < 0 || taken_[t].counter > taken_[newest].counter)) newest = t;
    const int target = newest == 0 ? 1 : 0;
    const uint32_t counter = newest < 0 ? 1 : taken_[newest].counter + 1;
    const uint32_t mask = takenMask(meds, count);

    uint8_t rec[TAKEN_SIZE];
    put32(rec, TAKEN_MAGIC);
    put32(rec + 4, loadedSeq_);
    put32(rec + 8, counter);
    put32(rec + 12, mask);
    put32(rec + 16, date);
    put32(rec + 20, crc32(rec, 20));

    taken_[target].valid = false;
    if (!writeBytes(TAKEN_ADDR + target * 32, rec, TAKEN_SIZE)) return false;
    taken_[target] = { true, loadedSeq_, counter, mask, date };
    return true;
  }

private:
  struct TakenRecord {
    bool valid;
    uint32_t seq, counter, mask, date;
  };

  static unsigned int slotAddr(int slot) { return EEPROM_MED_START_ADDR + slot * SLOT_STRIDE; }

  static uint32_t get32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
  }
  static void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
  }

  static uint32_t crc32(const uint8_t* data, size_t n, uint32_t crc = 0) {
    crc = ~crc;
    while (n--) {
      crc ^= *data++;
      for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
    }
    return ~crc;
  }

  uint32_t imageCrc() const { // header (without the CRC field) + records
    return crc32(image_ + HEADER_SIZE, IMAGE_SIZE - HEADER_SIZE, crc32(image_, 20));
  }

  void scanTaken() {
    for (int t = 0; t < 2; t++) {
      uint8_t rec[TAKEN_SIZE];
      taken_[t] = { false, 0, 0, 0, 0 };
      if (!readRetry(TAKEN_ADDR + t * 32, rec, TAKEN_SIZE)) continue;
      if (get32(rec) != TAKEN_MAGIC || get32(rec + 20) != crc32(rec, 20)) continue;
      taken_[t] = { true, get32(rec + 4), get32(rec + 8), get32(rec + 12), get32(rec + 16) };
      if (taken_[t].seq > seq_) seq_ = taken_[t].seq;
    }
  }

  void refreshSequence() {
    ioError_ = false;
    scanTaken();
    for (int s = 0; s < 2; s++) {
      uint8_t head[HEADER_SIZE];
      if (readRetry(slotAddr(s), head, HEADER_SIZE) && get32(head) == SLOT_MAGIC && get32(head + 8) > seq_) seq_ = get32(head + 8);
    }
  }

  bool readRetry(unsigned int addr, uint8_t* out, size_t n) {
    for (int attempt = 0; attempt < 3; attempt++) {
      if (eeprom_->eeprom_read(addr, (byte*)out, (unsigned int)n)) return true;
      delay(10);
    }
    ioError_ = true;
    return false;
  }

  // One I2C transfer per chunk, never crossing a 32 byte page.
  bool writeBytes(unsigned int addr, const uint8_t* data, size_t n) {
    while (n > 0) {
      size_t chunk = 32 - (addr % 32);
      if (chunk > 30) chunk = 30;
      if (chunk > n) chunk = n;

      bool ok = false;
      for (int attempt = 0; attempt < 3 && !ok; attempt++) {
        ok = eeprom_->eeprom_write(addr, (void*)data, (unsigned int)chunk);
        if (!ok) delay(10);
      }
      if (!ok) return false;
      addr += chunk;
      data += chunk;
      n -= chunk;
    }
    delay(10); // let the last write cycle finish
    return true;
  }

  // "8-4-4-4-12" text <-> 16 bytes. Empty text <-> 16 zero bytes.
  static bool packUuid(const char* text, uint8_t* out) {
    memset(out, 0, 16);
    if (text[0] == '\0') return true;
    if (strlen(text) != 36) return false;
    int nibble = 0;
    for (int i = 0; i < 36; i++) {
      const char c = text[i];
      if (i == 8 || i == 13 || i == 18 || i == 23) {
        if (c != '-') return false;
        continue;
      }
      int v;
      if (c >= '0' && c <= '9') v = c - '0';
      else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
      else return false;
      out[nibble / 2] |= (nibble % 2) ? v : (v << 4);
      nibble++;
    }
    return true;
  }

  static void unpackUuid(const uint8_t* in, char* out) { // out: 37+ bytes, already zeroed
    bool empty = true;
    for (int i = 0; i < 16; i++) if (in[i]) empty = false;
    if (empty) return;
    static const char hex[] = "0123456789abcdef";
    int p = 0;
    for (int i = 0; i < 16; i++) {
      if (i == 4 || i == 6 || i == 8 || i == 10) out[p++] = '-';
      out[p++] = hex[in[i] >> 4];
      out[p++] = hex[in[i] & 15];
    }
  }

  static bool encodeMed(const MedicineData& m, uint8_t* p) {
    if (m.frequency > MAX_MED_SCHEDULE || !packUuid(m.medicinePropId, p)) return false;
    p += 16;
    memcpy(p, m.name, MAX_MED_NAME_LENGTH);  p += MAX_MED_NAME_LENGTH;
    memcpy(p, &m.dosage, 4);                 p += 4;
    memcpy(p, m.unit, MAX_MED_UNIT_LENGTH);  p += MAX_MED_UNIT_LENGTH;
    *p++ = m.frequency;
    for (size_t j = 0; j < m.frequency; j++, p += SCHED_SIZE) {
      const MedicineSchedule& s = m.schedule[j];
      if (!packUuid(s.medicineStatusId, p)) return false;
      p[16] = s.day; p[17] = s.hour; p[18] = s.minute;
    }
    return true;
  }

  static void decodeMed(const uint8_t* p, MedicineData& m) { // m already zeroed
    unpackUuid(p, m.medicinePropId);         p += 16;
    memcpy(m.name, p, MAX_MED_NAME_LENGTH);  p += MAX_MED_NAME_LENGTH;
    memcpy(&m.dosage, p, 4);                 p += 4;
    memcpy(m.unit, p, MAX_MED_UNIT_LENGTH);  p += MAX_MED_UNIT_LENGTH;
    m.frequency = *p++;
    if (m.frequency > MAX_MED_SCHEDULE) m.frequency = 0;
    for (size_t j = 0; j < m.frequency; j++, p += SCHED_SIZE) {
      MedicineSchedule& s = m.schedule[j];
      unpackUuid(p, s.medicineStatusId);
      s.day = p[16]; s.hour = p[17]; s.minute = p[18];
    }
  }

  uEEPROMLib* eeprom_;
  uint8_t image_[IMAGE_SIZE];
  TakenRecord taken_[2] = {};
  uint32_t seq_ = 0;       // highest list number ever seen
  uint32_t loadedSeq_ = 0; // number of the list in the active slot
  int activeSlot_ = -1;
  bool ioError_ = false;
};

#endif // EEPROMSTORE_H
