#pragma once
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Update.h>

/*
 * Firmware update over WiFi, from any browser — no laptop, no USB.
 *
 * Why this exists: a phone or tablet cannot run the ESP32 toolchain, but it
 * can open a web page and pick a file. The unit raises its own access point
 * (same name and password as the setup portal: PathWatch-<last 6 of UID>,
 * password = the full UID), serves an upload page, writes the new image to
 * the spare OTA partition, and reboots into it. The default partition scheme
 * already has two app slots, so nothing about the flash layout changes.
 *
 * How to get here:
 *   - 'u' over USB serial or the BLE terminal, on a unit that is running; or
 *   - press BOOT within 3 s of power-up. This is the RECOVERY path: it runs
 *     before the IMU and GPS init, so a build that hangs or crashes later in
 *     setup() can still be replaced.
 *
 * What it cannot rescue: an image that crashes before that 3 s window (i.e.
 * in a global constructor), or an image built without this file. Only upload
 * builds of main/. Anything else needs USB and esptool.
 *
 * Upload main.ino.bin. NOT main.ino.merged.bin (that one includes the
 * bootloader and partition table and is for flashing at address 0 over USB),
 * and not bootloader.bin or partitions.bin. Those are refused by name.
 *
 * Security: WPA2 with the UID as the key, the same exposure as the setup
 * portal. The AP only exists while someone is deliberately in update mode.
 */
class OtaPortal {
 public:
  /// Blocking. Returns only on timeout; a successful update reboots instead.
  void run(const String &uid, const char *version, uint32_t idleTimeoutMs) {
    apName_  = "PathWatch-" + uid.substring(uid.length() >= 6 ? uid.length() - 6 : 0);
    version_ = version;
    uid_     = uid;
    idleMs_  = idleTimeoutMs;
    http_    = &own_;
    attached_ = false;

    WiFi.persistent(false);
    WiFi.mode(WIFI_AP);
    const bool wpa = uid.length() >= 8;
    const bool up  = wpa ? WiFi.softAP(apName_.c_str(), uid.c_str())
                         : WiFi.softAP(apName_.c_str());
    if (!up) {
      Serial.println(F("[update] could not raise the access point"));
      WiFi.mode(WIFI_OFF);
      return;
    }

    dns_.setErrorReplyCode(DNSReplyCode::NoError);
    dns_.start(53, "*", WiFi.softAPIP());

    http_->on("/", HTTP_GET, [this]() { touch(); sendPage(); });
    http_->on("/update", HTTP_POST,
              [this]() { touch(); finish(); },
              [this]() { touch(); receive(); });
    // Captive-portal probes land here and get bounced to the page, so the
    // tablet's "sign in to network" sheet opens it by itself.
    http_->onNotFound([this]() {
      touch();
      http_->sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/");
      http_->send(302, "text/plain", "");
    });
    http_->begin();

    Serial.println(F("\n=========================================="));
    Serial.println(F("  FIRMWARE UPDATE MODE"));
    Serial.printf ("  Join WiFi : %s\n", apName_.c_str());
    if (wpa) Serial.printf("  Password  : %s   (the device UID)\n", uid.c_str());
    Serial.printf ("  Then open : http://%s/\n", WiFi.softAPIP().toString().c_str());
    Serial.printf ("  Running   : %s (built %s %s)\n", version, __DATE__, __TIME__);
    Serial.println(F("=========================================="));

    touch();
    done_ = false;
    while (!done_ && (int32_t)(deadline_ - millis()) > 0) {
      dns_.processNextRequest();
      http_->handleClient();
      // Yellow and the on-board LED blink together: "update mode".
      const bool on = (millis() / 150) % 2;
      digitalWrite(PIN_LED, on);
      digitalWrite(PIN_LED_YELLOW, on);
      delay(2);
    }
    digitalWrite(PIN_LED, LOW);
    digitalWrite(PIN_LED_YELLOW, LOW);

    if (done_) {
      Serial.println(F("[update] success — rebooting into the new firmware"));
      delay(800);                      // let the success page reach the browser
      ESP.restart();
    }

    http_->stop();
    dns_.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    Serial.println(F("[update] timed out — nothing changed, continuing"));
  }

  /*
   * Mount /update on a server somebody else is running — the WiFi setup
   * portal. On a WiFi build the BOOT button opens that portal instead of
   * run(), and without this the recovery path would be gone: a build that
   * hangs before BLE comes up could only be fixed over USB.
   */
  void attach(WebServer &srv, const String &uid, const char *version) {
    http_ = &srv;
    uid_ = uid;
    version_ = version;
    attached_ = true;
    srv.on("/update", HTTP_GET, [this]() { sendPage(); });
    srv.on("/update", HTTP_POST, [this]() { finish(); }, [this]() { receive(); });
  }

 private:
  WebServer  own_{80};
  WebServer *http_ = &own_;
  bool       attached_ = false;
  DNSServer dns_;
  String    apName_, uid_, error_;
  const char *version_ = "";
  uint32_t  deadline_ = 0, idleMs_ = 0;
  size_t    written_ = 0;
  bool      ok_ = false, done_ = false;

  /// The timeout counts idle time, so a slow upload is never cut off.
  void touch() { deadline_ = millis() + idleMs_; }

  void fail(const String &why) {
    if (ok_) Serial.printf("[update] FAILED: %s\n", why.c_str());
    ok_ = false;
    error_ = why;
    Update.abort();
  }

  /// Called once per chunk while the file streams in.
  void receive() {
    HTTPUpload &u = http_->upload();

    if (u.status == UPLOAD_FILE_START) {
      ok_ = true;
      error_ = "";
      written_ = 0;
      String name = u.filename;
      name.toLowerCase();
      Serial.printf("[update] receiving %s\n", u.filename.c_str());
      if (!name.endsWith(".bin")) {
        fail("That is not a .bin file.");
      } else if (name.indexOf("merged") >= 0 || name.indexOf("bootloader") >= 0 ||
                 name.indexOf("partitions") >= 0) {
        fail("Wrong file: upload main.ino.bin, not " + u.filename + ".");
      } else {
        // A previous upload that the browser dropped mid-way (tablet left
        // the network, page closed) never reaches END or ABORTED, so Update
        // still thinks it is running and begin() refuses with "No Error".
        if (Update.isRunning()) Update.abort();
        if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
          fail(String("Could not start: ") + Update.errorString() +
               " (free heap " + ESP.getFreeHeap() + " B). Re-enter update mode and retry.");
        }
      }
    } else if (u.status == UPLOAD_FILE_WRITE) {
      if (ok_ && Update.write(u.buf, u.currentSize) != u.currentSize) {
        fail(String("Write failed: ") + Update.errorString());
      }
      written_ = u.totalSize;
    } else if (u.status == UPLOAD_FILE_END) {
      // end(true) checks the image and only then marks it bootable. Until
      // this line the running firmware is untouched.
      if (ok_ && !Update.end(true)) {
        fail(String("Image rejected: ") + Update.errorString());
      }
      written_ = u.totalSize;
    } else if (u.status == UPLOAD_FILE_ABORTED) {
      fail("Upload interrupted. Nothing was changed; try again.");
    }
  }

  /// Called after the whole request has been received.
  void finish() {
    if (ok_ && !Update.hasError() && written_ > 0) {
      Serial.printf("[update] wrote %u bytes\n", (unsigned)written_);
      sendShell(F("<h1>Updated</h1><p>PathWatch is restarting into the new "
                  "firmware. This network will disappear for a moment.</p>"
                  "<p>Check the version over BLE with <b>s</b>, or re-enter "
                  "update mode to see it here.</p>"), 200);
      http_->client().flush();
      done_ = true;
      if (attached_) {             // nobody else's loop will restart us
        Serial.println(F("[update] success — rebooting into the new firmware"));
        delay(800);
        ESP.restart();
      }
    } else {
      if (!error_.length()) error_ = "No file received.";
      sendPage(500);
    }
  }

  static String esc(const String &in) {
    String out;
    for (size_t i = 0; i < in.length(); i++) {
      const char c = in[i];
      if      (c == '&') out += "&amp;";
      else if (c == '<') out += "&lt;";
      else if (c == '>') out += "&gt;";
      else if (c == '"') out += "&quot;";
      else               out += c;
    }
    return out;
  }

  void sendShell(const String &body, int code) {
    String p =
      F("<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>PathWatch update</title><style>"
        "body{font:16px system-ui;background:#151619;color:#e8eaed;margin:0;padding:24px}"
        "h1{font-size:19px;margin:0 0 4px}p{color:#9aa0a6;font-size:14px}"
        ".k{color:#c3c7cc;font-size:13px;margin:2px 0}"
        "input{width:100%;margin:18px 0 4px;color:#e8eaed}"
        "button{width:100%;margin-top:16px;padding:14px;border:0;border-radius:10px;"
        "background:#3b6ef6;color:#fff;font-size:16px;font-weight:600}"
        "button:disabled{background:#3a3f47}"
        "progress{width:100%;height:14px;margin-top:16px}"
        ".e{background:#3a1d1d;border:1px solid #6b2b2b;padding:11px;border-radius:10px;"
        "font-size:13px;margin:14px 0}</style>");
    p += body;
    http_->send(code, "text/html", p);
  }

  void sendPage(int code = 200) {
    String b = F("<h1>PathWatch firmware update</h1>");
    b += "<p class=k>Running: <b>" + esc(version_) + "</b>, built " __DATE__ " " __TIME__ "</p>";
    b += "<p class=k>Device: " + esc(uid_) + "</p>";
    if (error_.length()) b += "<div class=e>" + esc(error_) + "</div>";
    b += F("<form id=f method=post action=/update enctype=multipart/form-data>"
           "<input type=file name=fw accept=.bin required>"
           "<p>Pick <b>main.ino.bin</b>. Not the merged, bootloader or partitions file.</p>"
           "<button id=b>Upload and install</button>"
           "<progress id=g max=100 value=0 hidden></progress>"
           "<p id=s></p></form>"
           // XHR rather than a plain submit, purely for the progress bar. The
           // form still works without JavaScript.
           "<script>"
           "f.onsubmit=e=>{e.preventDefault();b.disabled=1;g.hidden=0;"
           "s.textContent='Uploading... keep this page open.';"
           "const x=new XMLHttpRequest();x.open('POST','/update');"
           "x.upload.onprogress=v=>{if(v.lengthComputable)g.value=v.loaded*100/v.total};"
           "x.onload=()=>{document.open();document.write(x.responseText);document.close()};"
           "x.onerror=()=>{s.textContent='Connection lost. If it said 100%, the unit may "
           "already be rebooting.';b.disabled=0};"
           "x.send(new FormData(f))}"
           "</script>");
    sendShell(b, code);
  }
};
