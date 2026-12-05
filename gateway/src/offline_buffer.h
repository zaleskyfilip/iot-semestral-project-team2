#pragma once

#include <stdint.h>

#include "config.h"

// On-disk ring record. Layout is fixed so seek(slot * 40) stays inside the
// preallocated /offline.bin (500 * 40 = 20000 bytes).
struct __attribute__((packed)) OfflineRecord {
  uint32_t epoch;
  uint8_t mode;
  uint8_t batteryPct;
  uint8_t validMask;
  uint8_t reserved;
  float values[kSensorCount];
};

static_assert(sizeof(OfflineRecord) == 40, "OfflineRecord must be 40 bytes");

class OfflineBuffer {
 public:
  bool init();
  bool push(const TelemetrySample& sample);
  uint8_t peekBatch(TelemetrySample* out, uint8_t maxCount = 20);
  void popCount(uint8_t n);
  uint16_t count() const;

 private:
  struct Index {
    uint32_t magic;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
  };

  bool ready_ = false;
  Index index_{};

  static_assert(sizeof(Index) == 16, "offline.idx is 16 bytes");

  bool preallocateBin();
  bool loadIndex();
  bool saveIndex();
  bool writeSlot(uint32_t slot, const OfflineRecord& record);
  bool readSlot(uint32_t slot, OfflineRecord& record) const;
  void resetIndex();
};

extern OfflineBuffer offlineBuffer;
