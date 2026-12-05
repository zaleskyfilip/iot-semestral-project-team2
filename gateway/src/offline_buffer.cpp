#include "offline_buffer.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <string.h>

namespace {

constexpr uint32_t kOfflineMagic = 0x41544D31u;
constexpr uint32_t kCapacity = 500;
constexpr const char* kBinPath = "/offline.bin";
constexpr const char* kIdxPath = "/offline.idx";

static_assert(kCapacity * sizeof(OfflineRecord) == 20000, "offline.bin is 20000 bytes");

OfflineRecord toRecord(const TelemetrySample& sample) {
  OfflineRecord record{};
  record.epoch = sample.epoch;
  record.mode = static_cast<uint8_t>(sample.mode);
  record.batteryPct = sample.batteryPct;
  record.validMask = sample.validMask;
  record.reserved = 0;
  memcpy(record.values, sample.values, sizeof(record.values));
  return record;
}

TelemetrySample toSample(const OfflineRecord& record) {
  TelemetrySample sample{};
  sample.epoch = record.epoch;
  if (record.mode <= static_cast<uint8_t>(OperatingMode::NightMode)) {
    sample.mode = static_cast<OperatingMode>(record.mode);
  } else {
    sample.mode = OperatingMode::StandardOffice;
  }
  sample.batteryPct = record.batteryPct;
  sample.validMask = record.validMask;
  memcpy(sample.values, record.values, sizeof(sample.values));
  return sample;
}

}  // namespace

OfflineBuffer offlineBuffer;

bool OfflineBuffer::preallocateBin() {
  File file = LittleFS.open(kBinPath, "w");
  if (!file) {
    return false;
  }
  uint8_t zeros[128] = {0};
  size_t left = kCapacity * sizeof(OfflineRecord);
  while (left > 0) {
    size_t chunk = left > sizeof(zeros) ? sizeof(zeros) : left;
    if (file.write(zeros, chunk) != chunk) {
      file.close();
      return false;
    }
    left -= chunk;
  }
  file.flush();
  file.close();

  File check = LittleFS.open(kBinPath, "r");
  bool ok = (bool)check && check.size() == kCapacity * sizeof(OfflineRecord);
  if (check) {
    check.close();
  }
  return ok;
}

void OfflineBuffer::resetIndex() {
  index_.magic = kOfflineMagic;
  index_.head = 0;
  index_.tail = 0;
  index_.count = 0;
  saveIndex();
}

bool OfflineBuffer::loadIndex() {
  if (!LittleFS.exists(kIdxPath)) {
    return false;
  }
  File file = LittleFS.open(kIdxPath, "r");
  if (!file || file.size() != sizeof(Index)) {
    if (file) {
      file.close();
    }
    return false;
  }
  Index loaded{};
  size_t got = file.read(reinterpret_cast<uint8_t*>(&loaded), sizeof(loaded));
  file.close();
  bool consistent = loaded.magic == kOfflineMagic && loaded.count <= kCapacity && loaded.head < kCapacity &&
                    loaded.tail < kCapacity && loaded.tail == (loaded.head + loaded.count) % kCapacity;
  if (got != sizeof(loaded) || !consistent) {
    return false;
  }
  index_ = loaded;
  return true;
}

bool OfflineBuffer::saveIndex() {
  if (!ready_ && index_.magic != kOfflineMagic) {
    return false;
  }
  File file = LittleFS.open(kIdxPath, "w");
  if (!file) {
    return false;
  }
  size_t wrote = file.write(reinterpret_cast<const uint8_t*>(&index_), sizeof(index_));
  file.flush();
  file.close();
  return wrote == sizeof(index_);
}

bool OfflineBuffer::writeSlot(uint32_t slot, const OfflineRecord& record) {
  File file = LittleFS.open(kBinPath, "r+");
  if (!file) {
    return false;
  }
  if (!file.seek(slot * sizeof(OfflineRecord))) {
    file.close();
    return false;
  }
  size_t wrote = file.write(reinterpret_cast<const uint8_t*>(&record), sizeof(record));
  file.flush();
  file.close();
  return wrote == sizeof(record);
}

bool OfflineBuffer::readSlot(uint32_t slot, OfflineRecord& record) const {
  File file = LittleFS.open(kBinPath, "r");
  if (!file) {
    return false;
  }
  if (!file.seek(slot * sizeof(OfflineRecord))) {
    file.close();
    return false;
  }
  size_t got = file.read(reinterpret_cast<uint8_t*>(&record), sizeof(record));
  file.close();
  return got == sizeof(record);
}

bool OfflineBuffer::init() {
  if (ready_) {
    return true;
  }
  index_ = Index{};
  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed, offline buffer disabled");
    ready_ = false;
    return false;
  }

  bool binOk = false;
  if (LittleFS.exists(kBinPath)) {
    File file = LittleFS.open(kBinPath, "r");
    binOk = (bool)file && file.size() == kCapacity * sizeof(OfflineRecord);
    if (file) {
      file.close();
    }
  }
  if (!binOk) {
    if (!preallocateBin()) {
      Serial.println("offline.bin preallocate failed, offline buffer disabled");
      ready_ = false;
      return false;
    }
    ready_ = true;
    resetIndex();
    return true;
  }

  ready_ = true;
  if (!loadIndex()) {
    resetIndex();
  }
  return true;
}

bool OfflineBuffer::push(const TelemetrySample& sample) {
  if (!ready_ || sample.epoch < kMinValidEpoch) {
    return false;
  }
  bool full = index_.count >= kCapacity;
  uint32_t slot = index_.tail;
  if (!writeSlot(slot, toRecord(sample))) {
    return false;
  }
  if (full) {
    index_.head = (index_.head + 1) % kCapacity;
  } else {
    index_.count += 1;
  }
  index_.tail = (index_.tail + 1) % kCapacity;
  if (!saveIndex()) {
    Serial.println("offline.idx write failed");
  }
  return true;
}

uint8_t OfflineBuffer::peekBatch(TelemetrySample* out, uint8_t maxCount) {
  if (!ready_ || out == nullptr || maxCount == 0 || index_.count == 0) {
    return 0;
  }
  uint32_t n = index_.count;
  if (n > maxCount) {
    n = maxCount;
  }
  uint8_t copied = 0;
  for (uint32_t i = 0; i < n; ++i) {
    OfflineRecord record{};
    uint32_t slot = (index_.head + i) % kCapacity;
    if (!readSlot(slot, record)) {
      break;
    }
    out[copied] = toSample(record);
    copied += 1;
  }
  return copied;
}

void OfflineBuffer::popCount(uint8_t n) {
  if (!ready_ || n == 0 || index_.count == 0) {
    return;
  }
  uint32_t drop = n;
  if (drop > index_.count) {
    drop = index_.count;
  }
  index_.count -= drop;
  if (index_.count == 0) {
    index_.head = 0;
    index_.tail = 0;
  } else {
    index_.head = (index_.head + drop) % kCapacity;
  }
  saveIndex();
}

uint16_t OfflineBuffer::count() const {
  if (!ready_) {
    return 0;
  }
  return (uint16_t)index_.count;
}
