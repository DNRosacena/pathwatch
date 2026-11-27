#pragma once
#include <WiFi.h>
#include <HTTPClient.h>
#include "config.h"
#include "buffer_store.h"

/*
 * Ingestion path (b): device -> WiFi -> Edge Function.
 *
 * The unit uploads on its own when it reaches a known network. It never holds
 * the Supabase anon key — only a per-device token, whose SHA-256 is all the
 * database stores.
 *
 * Records are dropped only for `accepted` + `duplicates`. A duplicate means
 * the server already has it (it arrived over BLE too), so it is just as safe
 * to discard as a fresh insert. Rejected records would be rejected again, so
 * they are dropped with a log line rather than retried forever.
 */
class Uploader {
 public:
  void begin(BufferStore *store, const char *ssid, const char *password,
             const char *projectRef, const char *token) {
    store_ = store;
    ssid_ = ssid;
    password_ = password;
    url_ = String("https://") + projectRef +
           ".supabase.co/functions/v1/device-ingest";
    token_ = token;
  }

  /// Non-blocking-ish: returns immediately unless it is time to try again.
  void service() {
    // Not configured (no credentials in NVS, no secrets.h): begin() was
    // never called. Without this a unit with anything buffered crash-loops.
    if (!store_ || store_->pending() == 0) return;
    if (millis() - lastAttempt_ < UPLOAD_RETRY_MS) return;
    lastAttempt_ = millis();

    if (WiFi.status() != WL_CONNECTED && !connect()) return;
    upload();
  }

 private:
  BufferStore *store_ = nullptr;
  // Copies, not borrowed pointers. These now come from NVS-backed Strings
  // in the provisioning store, which outlive nothing in particular.
  String ssid_;
  String password_;
  String token_;
  String url_;
  uint32_t lastAttempt_ = 0;

  bool connect() {
    Serial.printf("[wifi] connecting to %s\n", ssid_.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid_.c_str(), password_.c_str());
    uint32_t until = millis() + 15000;
    while (WiFi.status() != WL_CONNECTED && millis() < until) delay(250);

    if (WiFi.status() != WL_CONNECTED) {
      Serial.println(F("[wifi] not available"));
      WiFi.mode(WIFI_OFF);   // the radio is the biggest current draw
      return false;
    }
    Serial.printf("[wifi] connected, %s\n", WiFi.localIP().toString().c_str());
    return true;
  }

  void upload() {
    static String lines[UPLOAD_BATCH_MAX];
    int n = store_->peek(lines, UPLOAD_BATCH_MAX);
    if (n == 0) return;

    String body = String("{\"firmware_version\":\"") + FIRMWARE_VERSION +
                  "\",\"detections\":[";
    for (int i = 0; i < n; i++) {
      if (i) body += ",";
      body += lines[i];
    }
    body += "]}";

    HTTPClient http;
    http.begin(url_);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-device-uid", deviceUid_);
    http.addHeader("x-device-token", token_);
    http.setTimeout(20000);

    int code = http.POST(body);
    String response = http.getString();
    http.end();

    Serial.printf("[upload] HTTP %d  %s\n", code, response.c_str());

    if (code == 200) {
      // Both accepted and duplicates mean the server has them.
      int accepted = extractInt(response, "\"accepted\":");
      int duplicates = extractInt(response, "\"duplicates\":");
      int done = accepted + duplicates;
      if (done > 0) {
        store_->dropFirst(done);
        Serial.printf("[upload] cleared %d (%d new, %d already known)\n",
                      done, accepted, duplicates);
      }
      // Anything the server rejected it will reject again; drop one so the
      // queue cannot wedge behind a permanently invalid record.
      if (done == 0 && response.indexOf("\"rejected\"") >= 0) {
        Serial.println(F("[upload] all rejected — dropping one to avoid a stuck queue"));
        store_->dropFirst(1);
      }
    } else if (code == 401) {
      Serial.println(F("[upload] token rejected. Re-issue it in the app."));
    } else if (code == 413) {
      Serial.println(F("[upload] batch too large; reduce UPLOAD_BATCH_MAX"));
    }
  }

  static int extractInt(const String &json, const char *key) {
    int at = json.indexOf(key);
    if (at < 0) return 0;
    return json.substring(at + strlen(key)).toInt();
  }

 public:
  String deviceUid_;
};
