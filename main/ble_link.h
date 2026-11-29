#pragma once
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "config.h"
#include "buffer_store.h"

/*
 * Ingestion path (a): device -> BLE -> phone -> Supabase.
 *
 * The phone is the gateway, so detections reach the map anywhere there is
 * mobile data. The full contract is docs/device-protocol.md §3; the parts
 * that are easy to get subtly wrong:
 *
 *   - Advertise the SERVICE UUID. The app filters scans on it, not on name.
 *   - Frame as newline-delimited JSON. At the default 23-byte MTU a record
 *     does not fit in one notification, so lines are chunked and the phone
 *     reassembles them.
 *   - Finish with {"end":true,"count":N}.
 *   - Free records on ACK, never on send.
 */

class BleLink;
static BleLink *g_bleLink = nullptr;

class BleLink {
 public:
  void begin(BufferStore *store, const String &uid,
             std::function<void(long)> onTime,
             std::function<int()> batteryMv,
             std::function<bool()> gpsFix,
             std::function<float()> calibration) {
    store_ = store;
    uid_ = uid;
    onTime_ = onTime;
    batteryMv_ = batteryMv;
    gpsFix_ = gpsFix;
    calibration_ = calibration;
    g_bleLink = this;

    BLEDevice::init(("PathWatch-" + uid).c_str());
    // Asking for a bigger MTU is the single biggest win for sync speed. If the
    // phone refuses, chunking still works at the default.
    BLEDevice::setMTU(185);

    server_ = BLEDevice::createServer();
    server_->setCallbacks(new ServerCallbacks());

    BLEService *service = server_->createService(SERVICE_UUID);

    data_ = service->createCharacteristic(CHAR_DATA,
                                          BLECharacteristic::PROPERTY_NOTIFY);
    data_->addDescriptor(new BLE2902());

    BLECharacteristic *control = service->createCharacteristic(
        CHAR_CONTROL,
        BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    control->setCallbacks(new ControlCallbacks());

    status_ = service->createCharacteristic(CHAR_STATUS,
                                            BLECharacteristic::PROPERTY_READ);
    refreshStatus();

    service->start();

    // NOTE: advertising is deliberately NOT started here. Every service must
    // exist in the GATT table before any central connects, or a late-added
    // one (the console) can be missed. main.ino calls startAdvertising()
    // once all services are registered.
  }

  /// Call after every service has been created.
  void startAdvertising() {
    BLEAdvertising *adv = BLEDevice::getAdvertising();
    adv->addServiceUUID(SERVICE_UUID);
    adv->setScanResponse(true);
    adv->setMinPreferred(0x06);  // helps iOS discovery
    BLEDevice::startAdvertising();
  }

  void refreshStatus() {
    char json[240];
    const int mv = batteryMv_();

    // Omit battery_mv entirely when the divider is not wired, rather than
    // sending 0. The app treats a missing field as "unknown" and shows
    // nothing; a 0 would render as a flat battery, which is simply false.
    if (mv > 0) {
      snprintf(json, sizeof(json),
               "{\"uid\":\"%s\",\"fw\":\"%s\",\"pending\":%lu,"
               "\"battery_mv\":%d,\"calib_g\":%.3f,\"gps_fix\":%s}",
               uid_.c_str(), FIRMWARE_VERSION,
               (unsigned long)store_->pending(),
               mv, calibration_(), gpsFix_() ? "true" : "false");
    } else {
      snprintf(json, sizeof(json),
               "{\"uid\":\"%s\",\"fw\":\"%s\",\"pending\":%lu,"
               "\"calib_g\":%.3f,\"gps_fix\":%s}",
               uid_.c_str(), FIRMWARE_VERSION,
               (unsigned long)store_->pending(),
               calibration_(), gpsFix_() ? "true" : "false");
    }
    status_->setValue((uint8_t *)json, strlen(json));
  }

  /// Call from loop(). Streaming is done here, not in the BLE callback, to
  /// keep the stack's callback thread short.
  void service() {
    if (provRequested_) {
      provRequested_ = false;
      String reply;
      if (!onProvision) {
        reply = "{\"prov\":\"error\",\"msg\":\"This firmware has no WiFi upload.\"}";
      } else if (!provSsid_.length() || !provRef_.length() || !provToken_.length()) {
        reply = "{\"prov\":\"error\",\"msg\":\"Network, project ref and token are all required.\"}";
      } else {
        reply = onProvision(provSsid_, provPass_, provRef_, provToken_);
      }
      // Do not keep credentials in RAM longer than needed.
      provSsid_ = provPass_ = provRef_ = provToken_ = "";
      notifyLine(reply);
    }
    if (!syncRequested_) return;
    syncRequested_ = false;
    streamBuffer();
  }

  /*
   * BLE provisioning: the app writes NET_SSID / NET_PASS / NET_REF /
   * NET_TOKEN, then NET_SAVE. Set by main.ino on WiFi builds; it saves,
   * test-joins, and returns one JSON line ({"prov":"ok"|"saved"|"error",...})
   * that is notified on the DATA characteristic. Runs from loop(), never from
   * the BLE callback, because the join test blocks for up to 15 s.
   */
  std::function<String(const String &, const String &, const String &,
                       const String &)> onProvision;

  /*
   * Push one detection the moment it happens, for live mode.
   *
   * Purely additive: the record is already in flash and will be offered again
   * at the next SYNC. That is safe rather than wasteful, because the server's
   * dedupe key is <uid>:<epoch_seconds> — the same detection arriving live and
   * again in a batch collapses onto one row. So a dropped live packet costs
   * nothing; the batch path is still the guarantee.
   *
   * Suppressed during a SYNC stream, or the live line would interleave with
   * the batch and the phone would see a corrupt record.
   */
  void pushLive(const Detection &d) {
    if (!connected_ || !liveEnabled_ || streaming_) return;
    char line[256];
    d.toJson(line, sizeof(line));
    // The "live" marker lets the phone tell an unsolicited push apart from a
    // line belonging to a SYNC batch.
    String tagged = String(line);
    tagged.replace("{", "{\"live\":true,");
    notifyLine(tagged);
  }

  bool connected() const { return connected_; }

  /// Why the last BLE link ended. 0 drops = none since boot.
  uint32_t drops() const { return drops_; }
  uint8_t lastDropReason() const { return lastDropReason_; }
  uint32_t lastDropAfterMs() const { return lastDropAfterMs_; }

  /// Plain-words HCI disconnect reason (Core spec Vol 1 Part F).
  static const char *reasonText(uint8_t r) {
    switch (r) {
      case 0x08: return "(link lost: radio/antenna/power)";
      case 0x13: return "(phone ended it)";
      case 0x16: return "(unit ended it)";
      case 0x22: return "(protocol timeout)";
      case 0x3B: return "(bad connection parameters)";
      case 0x3D: return "(MIC failure)";
      case 0x3E: return "(never fully connected: radio)";
      default:   return "";
    }
  }

  /// Shared with BleConsole — a second BLEServer is not possible.
  BLEServer *server() const { return server_; }
  bool liveEnabled() const { return liveEnabled_; }

 private:
  BufferStore *store_ = nullptr;
  BLEServer *server_ = nullptr;
  BLECharacteristic *data_ = nullptr;
  BLECharacteristic *status_ = nullptr;
  String uid_;
  volatile bool connected_ = false;
  volatile uint32_t connectedAtMs_ = 0, lastDropAfterMs_ = 0, drops_ = 0;
  volatile uint8_t lastDropReason_ = 0;
  volatile bool syncRequested_ = false;
  volatile bool liveEnabled_ = false;
  volatile bool streaming_ = false;
  volatile bool provRequested_ = false;
  String provSsid_, provPass_, provRef_, provToken_;

  std::function<void(long)> onTime_;
  std::function<int()> batteryMv_;
  std::function<bool()> gpsFix_;
  std::function<float()> calibration_;

  void notifyLine(const String &line) {
    String payload = line + "\n";
    const int CHUNK = 180;
    for (unsigned int i = 0; i < payload.length(); i += CHUNK) {
      int end = min((unsigned int)(i + CHUNK), payload.length());
      String part = payload.substring(i, end);
      data_->setValue((uint8_t *)part.c_str(), part.length());
      data_->notify();
      // Without this the stack silently drops notifications under load.
      delay(20);
    }
  }

  void streamBuffer() {
    streaming_ = true;
    const int MAX = 200;
    static String lines[MAX];
    int n = store_->peek(lines, MAX);

    Serial.printf("[BLE] streaming %d detection(s)\n", n);
    for (int i = 0; i < n; i++) notifyLine(lines[i]);

    char endMarker[48];
    snprintf(endMarker, sizeof(endMarker), "{\"end\":true,\"count\":%d}", n);
    notifyLine(String(endMarker));
    Serial.println(F("[BLE] end marker sent; awaiting ACK"));
    streaming_ = false;
  }

  class ServerCallbacks : public BLEServerCallbacks {
    // The param overloads, not the bare ones: they carry the HCI reason a
    // link ended with, which is the only way to tell a radio problem from
    // the phone simply hanging up.
    void onConnect(BLEServer *s, esp_ble_gatts_cb_param_t *) override {
      if (g_bleLink) {
        g_bleLink->connected_ = true;
        g_bleLink->connectedAtMs_ = millis();
      }
      Serial.println(F("[BLE] connected"));
    }
    void onDisconnect(BLEServer *s, esp_ble_gatts_cb_param_t *param) override {
      const uint8_t reason = param ? param->disconnect.reason : 0;
      if (g_bleLink) {
        g_bleLink->connected_ = false;
        g_bleLink->liveEnabled_ = false;   // never leave it armed for the next phone
        g_bleLink->lastDropReason_ = reason;
        g_bleLink->lastDropAfterMs_ = millis() - g_bleLink->connectedAtMs_;
        g_bleLink->drops_++;
      }
      Serial.printf("[BLE] disconnected: 0x%02X %s after %.1f s; advertising again\n",
                    reason, BleLink::reasonText(reason),
                    g_bleLink ? g_bleLink->lastDropAfterMs_ / 1000.0f : 0.0f);
      BLEDevice::startAdvertising();
    }
  };

  class ControlCallbacks : public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *c) override {
      if (!g_bleLink) return;
      String cmd = String(c->getValue().c_str());

      // Provisioning values are taken verbatim (a WiFi password may begin or
      // end with a space), minus only the newline the app appends. They are
      // never echoed to the log.
      if (cmd.startsWith("NET_")) {
        while (cmd.endsWith("\n") || cmd.endsWith("\r")) cmd.remove(cmd.length() - 1);
        const int colon = cmd.indexOf(':');
        const String key = colon < 0 ? cmd : cmd.substring(0, colon);
        const String val = colon < 0 ? String() : cmd.substring(colon + 1);
        Serial.printf("[BLE] <- %s\n", key.c_str());
        if      (key == "NET_SSID")  g_bleLink->provSsid_  = val;
        else if (key == "NET_PASS")  g_bleLink->provPass_  = val;
        else if (key == "NET_REF")   g_bleLink->provRef_   = val;
        else if (key == "NET_TOKEN") g_bleLink->provToken_ = val;
        else if (key == "NET_SAVE")  g_bleLink->provRequested_ = true;
        return;
      }

      cmd.trim();
      if (cmd.isEmpty()) return;
      Serial.printf("[BLE] <- %s\n", cmd.c_str());

      if (cmd == "SYNC") {
        g_bleLink->syncRequested_ = true;
      } else if (cmd.startsWith("ACK:")) {
        uint32_t n = (uint32_t)cmd.substring(4).toInt();
        g_bleLink->store_->dropFirst(n);
        Serial.printf("[BLE] acked %lu; %lu remain\n",
                      (unsigned long)n,
                      (unsigned long)g_bleLink->store_->pending());
        g_bleLink->refreshStatus();
      } else if (cmd == "CLEAR") {
        g_bleLink->store_->clear();
        g_bleLink->refreshStatus();
      } else if (cmd.startsWith("TIME:")) {
        g_bleLink->onTime_(cmd.substring(5).toInt());
      } else if (cmd.startsWith("LIVE:")) {
        // Explicit opt-in rather than inferring from the CCCD subscription
        // state: the protocol is clearer, and the device knows for certain
        // whether anyone is actually watching.
        g_bleLink->liveEnabled_ = cmd.substring(5).toInt() != 0;
        Serial.printf("[BLE] live mode %s\n",
                      g_bleLink->liveEnabled_ ? "ON" : "OFF");
      }
    }
  };
};
