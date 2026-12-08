#pragma once
// Event log kept in flash (NVS namespace "evlog"), so it survives the power cycle that
// usually comes first when the eyes go missing. Added 2026-12-07 after a Wi-Fi drop that
// left nothing to read: /status counters reset on power-up and serial output goes nowhere.
//
// 32 entries, newest replaces oldest. Logs boots (with the reset reason), Wi-Fi up (RSSI,
// channel, AP), Wi-Fi down (reason), our Wi-Fi retries, and OTA restarts. Repeats of the
// same down reason, and the retries, within one outage collapse into one entry with a
// count, so a long outage can't flush the log. GET /log returns it as JSON.
#include <Arduino.h>

enum EvType : uint8_t { EV_BOOT = 1, EV_UP = 2, EV_DOWN = 3, EV_RETRY = 4, EV_OTA = 5 };

void evBegin();  // setup(), early: loads the log, counts this boot, logs EV_BOOT, saves
// Safe from any task (the Wi-Fi event handler runs in its own). code: reset reason (BOOT),
// RSSI (UP), wifi_err_reason_t (DOWN). extra: channel (UP). bssid: UP only.
void evLog(EvType t, int16_t code, int16_t extra = 0, const uint8_t *bssid = nullptr);
void evHandle();   // loop(): stamps clock time once NTP has it, saves when changed
void evSaveNow();  // before a deliberate restart (OTA)
String evJson();
