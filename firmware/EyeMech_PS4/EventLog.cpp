#include "EventLog.h"
#include <Preferences.h>
#include <time.h>

namespace {
const char *NS = "evlog";
const uint16_t VER = 1;  // bump when Entry changes: an old blob is then ignored
const int N = 32;
const time_t CLOCK_OK = 1700000000;  // time() below this = SNTP hasn't set the clock

struct Entry {
  uint32_t epoch;   // UTC seconds, 0 = clock not known (yet)
  uint32_t upS;     // seconds since that boot
  uint32_t lastS;   // seconds since boot of the last repeat (count > 1)
  uint16_t boot;    // boot number
  uint16_t count;   // 1 + collapsed repeats
  int16_t code, extra;
  uint8_t type;
  uint8_t bssid[6];
  uint8_t pad;
};

struct Store {
  uint16_t ver;
  uint16_t boot;  // this boot's number
  uint8_t head;   // next slot to write
  uint8_t n;      // entries held, up to N
  uint8_t pad[2];
  Entry e[N];
} st;

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
bool dirtyNew = false, dirtyCount = false;  // a new entry / only a repeat count moved
unsigned long lastSave = 0;
bool stamped = false;  // this boot's entries have their clock time

Entry &at(int i) { return st.e[(st.head - 1 - i + N) % N]; }  // 0 = newest

void save() {
  Store copy;
  taskENTER_CRITICAL(&mux);
  copy = st;
  dirtyNew = dirtyCount = false;
  taskEXIT_CRITICAL(&mux);
  Preferences p;
  if (p.begin(NS, false)) {
    p.putBytes("log", &copy, sizeof copy);
    p.end();
  }
  lastSave = millis();
}
}  // namespace

void evBegin() {
  Preferences p;
  bool ok = false;
  if (p.begin(NS, true)) {
    ok = p.getBytesLength("log") == sizeof st && p.getBytes("log", &st, sizeof st) == sizeof st && st.ver == VER;
    p.end();
  }
  if (!ok) memset(&st, 0, sizeof st);
  st.ver = VER;
  st.boot++;
  evLog(EV_BOOT, (int16_t)esp_reset_reason());
  save();
}

void evLog(EvType t, int16_t code, int16_t extra, const uint8_t *bssid) {
  time_t now = time(nullptr);
  uint32_t up = millis() / 1000;
  taskENTER_CRITICAL(&mux);
  // Within one outage (back to the last UP or BOOT of this boot), a repeat of the same
  // down reason, or another retry, bumps the earlier entry instead of adding one.
  if (t == EV_DOWN || t == EV_RETRY) {
    for (int i = 0; i < st.n; i++) {
      Entry &e = at(i);
      if (e.boot != st.boot || e.type == EV_UP || e.type == EV_BOOT) break;
      if (e.type == t && (t == EV_RETRY || e.code == code)) {
        if (e.count < 65535) e.count++;
        e.lastS = up;
        dirtyCount = true;
        taskEXIT_CRITICAL(&mux);
        return;
      }
    }
  }
  Entry &e = st.e[st.head];
  memset(&e, 0, sizeof e);
  e.epoch = now >= CLOCK_OK ? (uint32_t)now : 0;
  e.upS = e.lastS = up;
  e.boot = st.boot;
  e.count = 1;
  e.code = code;
  e.extra = extra;
  e.type = t;
  if (bssid) memcpy(e.bssid, bssid, 6);
  st.head = (st.head + 1) % N;
  if (st.n < N) st.n++;
  dirtyNew = true;
  taskEXIT_CRITICAL(&mux);
}

void evHandle() {
  // Once SNTP has the clock, back-date this boot's entries that were logged before it.
  if (!stamped) {
    time_t now = time(nullptr);
    if (now >= CLOCK_OK) {
      uint32_t up = millis() / 1000;
      taskENTER_CRITICAL(&mux);
      for (int i = 0; i < st.n; i++) {
        Entry &e = at(i);
        if (e.boot != st.boot) break;
        if (!e.epoch) e.epoch = (uint32_t)now - (up - e.upS);
      }
      dirtyNew = true;
      taskEXIT_CRITICAL(&mux);
      stamped = true;
    }
  }
  // A new entry is saved within 5 s; a repeat count only within 60 s (flash wear in a
  // long outage, where the retries bump a count every minute).
  unsigned long since = millis() - lastSave;
  if ((dirtyNew && since >= 5000) || (dirtyCount && since >= 60000)) save();
}

void evSaveNow() {
  if (dirtyNew || dirtyCount) save();
}

String evJson() {
  Store copy;
  taskENTER_CRITICAL(&mux);
  copy = st;
  taskEXIT_CRITICAL(&mux);
  time_t now = time(nullptr);
  String s;
  s.reserve(80 + copy.n * 110);
  s += "{\"boot\":" + String(copy.boot) + ",\"upS\":" + String(millis() / 1000) +
       ",\"epoch\":" + String(now >= CLOCK_OK ? (uint32_t)now : 0) + ",\"events\":[";
  for (int i = 0; i < copy.n; i++) {  // newest first
    const Entry &e = copy.e[(copy.head - 1 - i + N) % N];
    char b[160];
    snprintf(b, sizeof b,
             "%s{\"t\":%u,\"boot\":%u,\"upS\":%lu,\"lastS\":%lu,\"epoch\":%lu,\"n\":%u,\"code\":%d,\"extra\":%d,"
             "\"bssid\":\"%02X:%02X:%02X:%02X:%02X:%02X\"}",
             i ? "," : "", e.type, e.boot, (unsigned long)e.upS, (unsigned long)e.lastS, (unsigned long)e.epoch,
             e.count, e.code, e.extra, e.bssid[0], e.bssid[1], e.bssid[2], e.bssid[3], e.bssid[4], e.bssid[5]);
    s += b;
  }
  s += "]}";
  return s;
}
