#pragma once
#include <LittleFS.h>
#include "config.h"
#include "detection.h"

/*
 * Flash-backed detection buffer.
 *
 * Append-only NDJSON. Records survive power loss, which matters because the
 * unit is on a vehicle and the phone may not be in range for hours.
 *
 * Records are removed only on an explicit ACK from whoever consumed them.
 * Dropping them at transmission instead would lose a ride's worth of data to
 * a single dropped BLE connection.
 */
class BufferStore {
 public:
  bool begin() {
    if (!LittleFS.begin(true)) return false;   // true = format if unmountable
    count_ = countLines();
    return true;
  }

  uint32_t pending() const { return count_; }

  bool append(const Detection &d) {
    if (count_ >= MAX_BUFFERED_DETECTIONS) {
      // Full. Keep the oldest rather than the newest: a ride's early
      // detections are as valid as its late ones, and silently rotating would
      // hide the fact that the buffer was never drained.
      return false;
    }
    File f = LittleFS.open(BUFFER_PATH, FILE_APPEND);
    if (!f) return false;

    char line[256];
    d.toJson(line, sizeof(line));
    f.println(line);
    f.close();
    count_++;
    return true;
  }

  /// Read up to `max` lines without removing them.
  int peek(String *out, int max) {
    File f = LittleFS.open(BUFFER_PATH, FILE_READ);
    if (!f) return 0;
    int n = 0;
    while (f.available() && n < max) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() > 2) out[n++] = line;
    }
    f.close();
    return n;
  }

  /*
   * Drop the oldest `n` records. The commit point — call this only after the
   * consumer confirms it has them durably.
   *
   * Rewrite-and-rename rather than truncate-in-place: if power is lost
   * mid-operation the original file is still intact, so the worst case is
   * re-sending records rather than losing them.
   */
  bool dropFirst(uint32_t n) {
    if (n == 0) return true;
    if (n >= count_) return clear();

    File src = LittleFS.open(BUFFER_PATH, FILE_READ);
    if (!src) return false;
    File tmp = LittleFS.open("/buffer.tmp", FILE_WRITE);
    if (!tmp) { src.close(); return false; }

    uint32_t skipped = 0, kept = 0;
    while (src.available()) {
      String line = src.readStringUntil('\n');
      line.trim();
      if (line.length() < 3) continue;
      if (skipped < n) { skipped++; continue; }
      tmp.println(line);
      kept++;
    }
    src.close();
    tmp.close();

    LittleFS.remove(BUFFER_PATH);
    LittleFS.rename("/buffer.tmp", BUFFER_PATH);
    count_ = kept;
    return true;
  }

  bool clear() {
    LittleFS.remove(BUFFER_PATH);
    count_ = 0;
    return true;
  }

 private:
  uint32_t count_ = 0;

  uint32_t countLines() {
    File f = LittleFS.open(BUFFER_PATH, FILE_READ);
    if (!f) return 0;
    uint32_t n = 0;
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (line.length() > 2) n++;
    }
    f.close();
    return n;
  }
};
