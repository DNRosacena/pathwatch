#pragma once
/*
 * Copy this file to `secrets.h` and fill it in. `secrets.h` is yours alone —
 * do not commit it and do not paste its contents into a chat or an issue.
 *
 *   cp secrets_example.h secrets.h
 *
 * OPTIONAL. Normally credentials come from the setup portal and live in NVS;
 * this file is a fallback for a bench unit you reflash constantly. The BLE
 * path needs none of this at all: it authenticates as you, through the phone.
 */

// Your WiFi network — the one the unit will find when it gets home.
static const char *WIFI_SSID     = "your-network";
static const char *WIFI_PASSWORD = "your-password";

// Supabase project ref, e.g. "abcdefghijklmnop" from
// https://<ref>.supabase.co
static const char *SUPABASE_REF = "your-project-ref";

/*
 * Per-device ingest token.
 *
 * Issue it in the app: Device -> Issue WiFi ingest token. It is shown exactly
 * once, because the database stores only its SHA-256. Lose it and you rotate;
 * there is no recovery, which is the entire point of storing a hash.
 *
 * Note what is NOT here: the Supabase anon key. The firmware never holds it.
 */
static const char *DEVICE_TOKEN = "paste-the-token-shown-in-the-app";
