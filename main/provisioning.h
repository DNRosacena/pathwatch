#pragma once
#include <Preferences.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <functional>

/*
 * SoftAP provisioning portal.
 *
 * Why this exists: the unit needs three things it cannot know at flash time —
 * a WiFi network, its password, and the per-device ingest token issued by
 * register_device(). Putting them in secrets.h means a laptop and a reflash
 * for every change, which is fine for the author and useless for anyone else.
 * It is also the only onboarding route that works from an iPhone, because
 * Safari has no Web Bluetooth.
 *
 * The unit raises its own access point, serves a form over plain HTTP on a
 * network nobody else is on, writes the answers to NVS, and reboots. This is
 * how commercial IoT devices onboard, for the same reasons.
 *
 * What the device still does NOT hold: any user credential. The token proves
 * "I am this device"; the server reads owner_id off the devices row. Losing
 * the unit never exposes an account.
 *
 * SECURITY, stated plainly. The portal is HTTP, not HTTPS — a self-signed
 * cert on a captive portal trains users to click through warnings, which is
 * worse than no cert. The exposure is therefore the few seconds the token
 * crosses the air. Two things narrow it: the AP is WPA2 with a per-device
 * password (the device UID, which is printed on the unit), and the AP is torn
 * down the instant provisioning succeeds.
 */
class Provisioning {
 public:
  /// Reads stored credentials out of NVS. True if all four are present.
  bool load() {
    Preferences p;
    if (!p.begin(NVS_NS, true)) return false;      // read-only
    ssid_  = p.getString("ssid",  "");
    pass_  = p.getString("pass",  "");
    ref_   = p.getString("ref",   "");
    token_ = p.getString("token", "");
    p.end();
    return complete();
  }

  bool complete() const {
    return ssid_.length() && ref_.length() && token_.length();
  }

  const String &ssid()  const { return ssid_;  }
  const String &pass()  const { return pass_;  }
  const String &ref()   const { return ref_;   }
  const String &token() const { return token_; }

  /// Store all four values in NVS (and in memory). Shared by the portal form
  /// and BLE provisioning so both write exactly the same keys.
  void save(const String &ssid, const String &pass, const String &ref,
            const String &token) {
    Preferences p;
    if (p.begin(NVS_NS, false)) {
      p.putString("ssid", ssid);  p.putString("pass",  pass);
      p.putString("ref",  ref);   p.putString("token", token);
      p.end();
    }
    ssid_ = ssid; pass_ = pass; ref_ = ref; token_ = token;
  }

  /// Try to join a network as a station. Leaves WiFi connected on success.
  static bool testJoin(const String &ssid, const String &pass, uint32_t ms) {
    WiFi.begin(ssid.c_str(), pass.c_str());
    const uint32_t until = millis() + ms;
    while (WiFi.status() != WL_CONNECTED && (int32_t)(until - millis()) > 0) delay(250);
    return WiFi.status() == WL_CONNECTED;
  }

  /// Extra routes mounted on the portal's server (the firmware update page).
  std::function<void(WebServer &)> extraRoutes;

  void clear() {
    Preferences p;
    if (p.begin(NVS_NS, false)) { p.clear(); p.end(); }
    ssid_ = pass_ = ref_ = token_ = "";
  }

  /*
   * Blocking. Raises the AP and serves the form until provisioning succeeds
   * or the timeout expires.
   *
   * It must time out rather than wait forever: an unprovisioned unit still
   * works perfectly over BLE, so hanging here would break the path that does
   * not need any of this.
   */
  void runPortal(const String &uid, uint32_t timeoutMs) {
    apName_ = "PathWatch-" + uid.substring(uid.length() >= 6 ? uid.length() - 6 : 0);

    WiFi.persistent(false);
    WiFi.mode(WIFI_AP_STA);            // STA as well, so we can scan and test

    // The UID doubles as the WPA2 key. It is printed on the unit and the app
    // already shows it, so there is nothing extra for the user to remember.
    const bool wpa = uid.length() >= 8;
    const bool up  = wpa ? WiFi.softAP(apName_.c_str(), uid.c_str())
                         : WiFi.softAP(apName_.c_str());
    if (!up) {
      Serial.println(F("[setup] could not raise the access point"));
      return;
    }

    scanNetworks();

    dns_.setErrorReplyCode(DNSReplyCode::NoError);
    dns_.start(53, "*", WiFi.softAPIP());

    http_.on("/",     [this]() { touch(); sendForm(); });
    http_.on("/save", HTTP_POST, [this]() { touch(); handleSave(); });
    if (extraRoutes) extraRoutes(http_);
    // Every captive-portal probe (Apple's hotspot-detect, Android's
    // generate_204) lands here and gets bounced to the form, which is what
    // makes the login sheet pop up by itself.
    http_.onNotFound([this]() {
      touch();
      http_.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/");
      http_.send(302, "text/plain", "");
    });
    http_.begin();

    Serial.println(F("\n=========================================="));
    Serial.println(F("  SETUP MODE"));
    Serial.printf ("  Join WiFi : %s\n", apName_.c_str());
    if (wpa) Serial.printf("  Password  : %s   (the device UID)\n", uid.c_str());
    Serial.printf ("  Then open : http://%s/\n", WiFi.softAPIP().toString().c_str());
    Serial.println(F("=========================================="));

    deadline_ = millis() + timeoutMs;
    done_ = false;
    while (!done_ && (int32_t)(deadline_ - millis()) > 0) {
      dns_.processNextRequest();
      http_.handleClient();
      digitalWrite(PIN_LED, (millis() / 250) % 2);   // fast blink = setup mode
      delay(2);
    }
    digitalWrite(PIN_LED, LOW);

    http_.stop();
    dns_.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);

    if (done_) {
      Serial.println(F("[setup] provisioned — restarting"));
      delay(600);
      ESP.restart();
    }
    Serial.println(F("[setup] timed out — continuing on BLE only"));
  }

 private:
  static constexpr const char *NVS_NS = "pw-net";

  WebServer  http_{80};
  DNSServer  dns_;
  String     apName_, ssid_, pass_, ref_, token_, scanOpts_, lastError_;
  uint32_t   deadline_ = 0;
  bool       done_ = false;

  /// Keep the portal alive as long as somebody is actually using it.
  void touch() { deadline_ = millis() + 180000; }

  void scanNetworks() {
    const int n = WiFi.scanNetworks();
    scanOpts_ = "";
    for (int i = 0; i < n && i < 20; i++) {
      String s = WiFi.SSID(i);
      if (!s.length()) continue;
      scanOpts_ += "<option value=\"" + esc(s) + "\">";
    }
    WiFi.scanDelete();
  }

  static String esc(const String &in) {
    String out;
    for (size_t i = 0; i < in.length(); i++) {
      const char c = in[i];
      if      (c == '&')  out += "&amp;";
      else if (c == '<')  out += "&lt;";
      else if (c == '>')  out += "&gt;";
      else if (c == '"')  out += "&quot;";
      else                out += c;
    }
    return out;
  }

  void sendForm() {
    String p =
      F("<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>PathWatch setup</title><style>"
        "body{font:16px system-ui;background:#151619;color:#e8eaed;margin:0;padding:24px}"
        "h1{font-size:19px;margin:0 0 4px}p{color:#9aa0a6;font-size:13px;margin:0 0 20px}"
        "label{display:block;margin:14px 0 5px;font-size:13px;color:#c3c7cc}"
        "input{width:100%;box-sizing:border-box;padding:12px;border-radius:10px;"
        "border:1px solid #3a3f47;background:#1e2024;color:#e8eaed;font-size:16px}"
        "button{width:100%;margin-top:22px;padding:14px;border:0;border-radius:10px;"
        "background:#3b6ef6;color:#fff;font-size:16px;font-weight:600}"
        ".e{background:#3a1d1d;border:1px solid #6b2b2b;padding:11px;border-radius:10px;"
        "font-size:13px;margin-bottom:16px}</style>"
        "<h1>PathWatch setup</h1><p>Credentials stay on this device.</p>");
    if (lastError_.length()) p += "<div class=e>" + esc(lastError_) + "</div>";
    p += F("<form method=post action=/save>"
           "<label>WiFi network</label><input name=ssid list=nets autocapitalize=off required>"
           "<datalist id=nets>");
    p += scanOpts_;
    p += F("</datalist>"
           "<label>WiFi password</label><input name=pass type=password autocapitalize=off>"
           "<label>Supabase project ref</label>"
           "<input name=ref autocapitalize=off autocorrect=off required>"
           "<label>Ingest token</label>"
           "<input name=token autocapitalize=off autocorrect=off required "
           "placeholder='shown once in the app'>"
           "<button>Save and connect</button></form>"
           "<p style='margin-top:26px;text-align:center'>"
           "<a href=/update style='color:#8ab4f8'>Firmware update</a></p>");
    http_.send(200, "text/html", p);
  }

  void handleSave() {
    const String ssid  = http_.arg("ssid");
    const String pass  = http_.arg("pass");
    const String ref   = http_.arg("ref");
    const String token = http_.arg("token");

    if (!ssid.length() || !ref.length() || !token.length()) {
      lastError_ = "Network, project ref and token are all required.";
      sendForm();
      return;
    }

    // Written BEFORE the connection test. Testing in AP_STA mode can force
    // the access point onto the station's channel, which drops the phone
    // mid-request. If that happens the answers are already safe; the user
    // rejoins and the page tells them what went wrong.
    save(ssid, pass, ref, token);

    Serial.printf("[setup] testing %s\n", ssid.c_str());
    if (!testJoin(ssid, pass, 15000)) {
      lastError_ = "Saved, but could not join \"" + ssid +
                   "\". Check the password, or that it is 2.4 GHz — the ESP32 "
                   "cannot see 5 GHz networks.";
      Serial.println(F("[setup] test failed"));
      WiFi.disconnect();
      sendForm();
      return;
    }

    Serial.printf("[setup] connected, %s\n", WiFi.localIP().toString().c_str());
    http_.send(200, "text/html",
      F("<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<style>body{font:16px system-ui;background:#151619;color:#e8eaed;padding:40px 24px}"
        "h1{font-size:19px}p{color:#9aa0a6;font-size:14px}</style>"
        "<h1>Connected</h1><p>PathWatch is restarting. This network will "
        "disappear in a moment — that is the unit joining your WiFi.</p>"));
    http_.client().flush();
    done_ = true;
  }
};
