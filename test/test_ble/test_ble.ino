/*
 * PathWatch — test 6 of 6: BLE service with fake detections
 *
 * No extra libraries: BLEDevice.h ships with the ESP32 Arduino core.
 *
 * This is the most useful test in the folder. It implements the full BLE
 * contract from docs/device-protocol.md but serves three MADE-UP detections,
 * so you can pair the real phone app and watch pins land on the map before
 * the IMU or GPS work at all. It isolates "is my app↔device protocol right?"
 * from "is my detector right?", which are otherwise very hard to debug
 * together.
 *
 * Expected flow when the app taps Sync:
 *   phone reads  Status   -> {"uid":"PW-...","pending":3,...}
 *   phone writes TIME:<epoch>
 *   phone writes SYNC
 *   device notifies 3 NDJSON lines, then {"end":true,"count":3}
 *   phone writes ACK:3   -> device clears its buffer
 *
 * ⚠️ The coordinates below are fixed points in Antipolo. They are fake. Do
 * not leave this sketch running against a production database.
 */

#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// These UUIDs MUST match lib/data/services/ble_sync_service.dart exactly —
// the app filters scan results on the service UUID.
#define SERVICE_UUID "7a1f0000-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_DATA    "7a1f0001-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_CONTROL "7a1f0002-5b1e-4c6a-9b2e-0c1a2b3c4d5e"
#define CHAR_STATUS  "7a1f0003-5b1e-4c6a-9b2e-0c1a2b3c4d5e"

static const char *FIRMWARE = "0.1.0-bletest";

BLECharacteristic *dataChar = nullptr;
BLECharacteristic *statusChar = nullptr;

String deviceUid;
bool   connected = false;
bool   syncRequested = false;
long   clockEpoch = 0;          // set by TIME:<epoch>
int    pending = 3;             // fake buffer depth

// Three invented detections near Ortigas Ave Extension, Antipolo.
struct FakeDetection { double lat, lon; float g, kph; const char *type; };
static const FakeDetection FAKES[3] = {
  {14.587100, 121.174200, 1.34f, 38.0f, "pothole"},
  {14.587900, 121.175800, 0.71f, 41.0f, "crack"},
  {14.588600, 121.177100, 1.82f, 29.0f, "pothole"},
};

static String chipUid() {
  uint64_t mac = ESP.getEfuseMac();
  char buf[20];
  snprintf(buf, sizeof(buf), "PW-%04X%08X",
           (uint16_t)(mac >> 32), (uint32_t)mac);
  return String(buf);
}

static void publishStatus() {
  char json[200];
  snprintf(json, sizeof(json),
           "{\"uid\":\"%s\",\"fw\":\"%s\",\"pending\":%d,"
           "\"battery_mv\":3920,\"calib_g\":1.00,\"gps_fix\":true}",
           deviceUid.c_str(), FIRMWARE, pending);
  statusChar->setValue((uint8_t *)json, strlen(json));
}

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer *server) override {
    connected = true;
    Serial.println(F("[BLE] phone connected"));
  }
  void onDisconnect(BLEServer *server) override {
    connected = false;
    Serial.println(F("[BLE] phone disconnected — advertising again"));
    BLEDevice::startAdvertising();
  }
};

class ControlCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String cmd = String(c->getValue().c_str());
    cmd.trim();
    if (cmd.length() == 0) return;
    Serial.printf("[BLE] <- %s\n", cmd.c_str());

    if (cmd == "SYNC") {
      syncRequested = true;
    } else if (cmd.startsWith("ACK:")) {
      // The commit point. Only now is it safe to drop records — the phone has
      // them stored. Acknowledging earlier is how you lose a ride's data.
      int n = cmd.substring(4).toInt();
      pending = max(0, pending - n);
      Serial.printf("[BLE] acked %d, %d remaining\n", n, pending);
      publishStatus();
    } else if (cmd == "CLEAR") {
      pending = 0;
      publishStatus();
    } else if (cmd.startsWith("TIME:")) {
      clockEpoch = cmd.substring(5).toInt();
      Serial.printf("[BLE] clock set to %ld\n", clockEpoch);
    }
  }
};

static void notifyLine(const String &line) {
  // Newline-delimited JSON. At the default MTU only ~20 bytes fit per
  // notification, so long lines are split and the phone reassembles them.
  String payload = line + "\n";
  const int CHUNK = 180;  // safe under a negotiated 185-byte MTU
  for (int i = 0; i < payload.length(); i += CHUNK) {
    String part = payload.substring(i, min((int)payload.length(), i + CHUNK));
    dataChar->setValue((uint8_t *)part.c_str(), part.length());
    dataChar->notify();
    delay(25);  // let the stack drain; without this notifications are dropped
  }
}

static void streamFakes() {
  Serial.println(F("[BLE] streaming 3 fake detections"));
  long base = clockEpoch > 0 ? clockEpoch : 1763000000L;

  for (int i = 0; i < 3; i++) {
    char line[200];
    // Detections must be at least 1 second apart: the server dedupe key is
    // <uid>:<epoch_seconds>, so two in the same second collapse into one.
    snprintf(line, sizeof(line),
             "{\"t\":%ld,\"lat\":%.6f,\"lon\":%.6f,\"g\":%.2f,"
             "\"kph\":%.1f,\"type\":\"%s\",\"hdop\":1.1}",
             base + (i * 7), FAKES[i].lat, FAKES[i].lon,
             FAKES[i].g, FAKES[i].kph, FAKES[i].type);
    notifyLine(String(line));
    Serial.printf("  -> %s\n", line);
  }

  notifyLine("{\"end\":true,\"count\":3}");
  Serial.println(F("[BLE] end marker sent, waiting for ACK"));
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}

  deviceUid = chipUid();
  Serial.println();
  Serial.println(F("PathWatch BLE protocol test — SERVES FAKE DATA"));
  Serial.printf("Device UID: %s\n", deviceUid.c_str());

  BLEDevice::init(("PathWatch-" + deviceUid).c_str());
  BLEServer *server = BLEDevice::createServer();
  server->setCallbacks(new ServerCallbacks());

  BLEService *service = server->createService(SERVICE_UUID);

  dataChar = service->createCharacteristic(
      CHAR_DATA, BLECharacteristic::PROPERTY_NOTIFY);
  dataChar->addDescriptor(new BLE2902());

  BLECharacteristic *control = service->createCharacteristic(
      CHAR_CONTROL,
      BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  control->setCallbacks(new ControlCallbacks());

  statusChar = service->createCharacteristic(
      CHAR_STATUS, BLECharacteristic::PROPERTY_READ);
  publishStatus();

  service->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  // Advertising the service UUID is required: the app filters scans on it,
  // not on the device name.
  adv->addServiceUUID(SERVICE_UUID);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();

  Serial.println(F("Advertising. Open the app -> Device -> Sync over Bluetooth."));
}

void loop() {
  if (syncRequested) {
    syncRequested = false;
    if (pending > 0) {
      streamFakes();
    } else {
      notifyLine("{\"end\":true,\"count\":0}");
      Serial.println(F("[BLE] nothing buffered"));
    }
  }
  delay(20);
}
