#pragma once
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>

/*
 * Wireless serial console over BLE, so the unit can be worked on outdoors
 * without a laptop.
 *
 * Implements the Nordic UART Service (NUS) rather than a custom protocol,
 * because that is what generic BLE terminal apps already speak — "Serial
 * Bluetooth Terminal" in BLE mode, nRF Connect, and the rest. No pairing
 * code, no app changes.
 *
 * Classic Bluetooth SPP would have been the obvious choice, but enabling the
 * classic stack alongside BLE costs well over the ~100 KB of flash headroom
 * this sketch has left at 91% full.
 *
 * This shares the BLEServer that BleLink already created — a second server is
 * neither possible nor needed.
 */

#define NUS_SERVICE "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define NUS_RX      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  // phone -> device
#define NUS_TX      "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  // device -> phone

class BleConsole;
static BleConsole *g_console = nullptr;

class BleConsole {
 public:
  /// Drain queued commands. MUST be called from loop().
  ///
  /// Commands are queued rather than run inside the write callback. Work done
  /// in that callback happens on the BLE stack's own task while it is still
  /// servicing the write, and notifications emitted from there are not
  /// delivered — so a command appeared to do nothing. Calibration is worse
  /// still: it blocks for three seconds inside the stack.
  void service() {
    while (head_ != tail_) {
      char c = queue_[tail_];
      tail_ = (tail_ + 1) % kQueue;
      if (onCommand_ != nullptr) onCommand_(c);
    }
  }

  /// Attach to the server BleLink already built.
  void begin(BLEServer *server, void (*onCommand)(char)) {
    onCommand_ = onCommand;
    g_console = this;

    BLEService *svc = server->createService(NUS_SERVICE);

    tx_ = svc->createCharacteristic(NUS_TX, BLECharacteristic::PROPERTY_NOTIFY);
    tx_->addDescriptor(new BLE2902());

    BLECharacteristic *rx = svc->createCharacteristic(
        NUS_RX,
        BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    rx->setCallbacks(new RxCallbacks());

    svc->start();
  }

  /// Mirror a line to the terminal. Silently does nothing when nobody is
  /// listening, so it is free to call unconditionally.
  void print(const String &line) {
    if (tx_ == nullptr) return;
    String payload = line;
    if (!payload.endsWith("\n")) payload += "\n";

    // Chunked for the same reason the detection stream is: at the default MTU
    // only ~20 bytes fit per notification.
    const int CHUNK = 180;
    for (unsigned int i = 0; i < payload.length(); i += CHUNK) {
      int end = min((unsigned int)(i + CHUNK), payload.length());
      String part = payload.substring(i, end);
      tx_->setValue((uint8_t *)part.c_str(), part.length());
      tx_->notify();
      delay(12);
    }
  }

 private:
  BLECharacteristic *tx_ = nullptr;
  void (*onCommand_)(char) = nullptr;

  static const int kQueue = 16;
  volatile char queue_[kQueue];
  volatile int head_ = 0, tail_ = 0;

  void enqueue(char c) {
    int next = (head_ + 1) % kQueue;
    if (next == tail_) return;   // full; drop rather than block the stack
    queue_[head_] = c;
    head_ = next;
  }

  class RxCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *c) override {
      if (g_console == nullptr || g_console->onCommand_ == nullptr) return;
      String in = String(c->getValue().c_str());
      // Queue only — see service(). Line ends are passed through: the 'b'
      // speed prompt uses them to know a number is complete. Single-letter
      // commands ignore them (handleCommand drops CR/LF/space first).
      for (unsigned int i = 0; i < in.length(); i++) {
        char ch = in[i];
        if (ch != ' ') g_console->enqueue(ch);
      }
    }
  };
};

/// Write to USB serial and the BLE terminal at once.
#define LOGF(...)                      \
  do {                                 \
    char _b[220];                      \
    snprintf(_b, sizeof(_b), __VA_ARGS__); \
    Serial.print(_b);                  \
    console.print(String(_b));         \
  } while (0)
