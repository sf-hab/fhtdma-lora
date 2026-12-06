#include "bridge.h"
#include "bridgeframe.h"
#include "config.h"
#include "msg.h"
#include "net.h"
#include "settings.h"
#include "app.h"
#include "terminal.h"

namespace bridge {

static char s_remote[MAX_REMOTE][9];
static int s_remoteCount = 0;
static uint32_t s_lastHelloMs = 0;
static bool s_wasOn = false;
static uint32_t s_rxFrames = 0, s_badFrames = 0, s_txFrames = 0, s_sends = 0;

bool enabled() { return g_settings.bridge; }

static void emit(const char* body) {
  char line[bridgeframe::MAX_LINE + 8];
  if (!bridgeframe::build(body, line, sizeof(line))) return;
  Serial.print("\r\n");
  Serial.print(line);
  Serial.print("\r\n");
  s_txFrames++;
}

static void sendHelloDir() {
  char b[bridgeframe::MAX_LINE];
  snprintf(b, sizeof(b), "FHB,HELLO,%s,%s,%s,%s", FW_VERSION, g_settings.name, g_settings.call, bandName(g_settings.band));
  emit(b);
  struct Ctx { char* b; size_t l; } c = {b, 0};
  c.l = (size_t)snprintf(b, sizeof(b), "FHB,DIR");
  net::forEachName(
      [](const char* n, void* p) {
        Ctx* c = (Ctx*)p;
        if (c->l + strlen(n) + 2 < bridgeframe::MAX_LINE - 8) c->l += (size_t)snprintf(c->b + c->l, bridgeframe::MAX_LINE - c->l, ",%s", n);
      },
      &c);
  emit(b);
  s_lastHelloMs = millis();
}

// Text with the done hook: report acknowledgements of SENDs from the Pi.
static void onDone(uint32_t tag, int heard, const char* heardList) {
  if (!enabled()) return;
  char b[bridgeframe::MAX_LINE];
  snprintf(b, sizeof(b), "FHB,DONE,%lu,%d%s%s", (unsigned long)tag, heard, heardList[0] ? "," : "", heardList);
  emit(b);
}

void begin() {
  msg::setDoneHook(onDone);
  msg::setProxyHook(isRemote);
}

void loop() {
  bool on = enabled();
  if (on && (!s_wasOn || millis() - s_lastHelloMs > 30000)) sendHelloDir();
  if (!on && s_wasOn) s_remoteCount = 0;
  s_wasOn = on;
}

bool isRemote(const char* call) {
  if (!enabled()) return false;
  for (int i = 0; i < s_remoteCount; i++)
    if (!strcasecmp(s_remote[i], call)) return true;
  return false;
}

void onLine(const char* line) {
  if (!enabled()) return;
  char body[bridgeframe::MAX_LINE];
  if (!bridgeframe::parse(line, body, sizeof(body))) {
    s_badFrames++;
    return;
  }
  s_rxFrames++;
  char* f[MAX_REMOTE + 2];
  // SEND keeps its text (with commas) in the last field.
  if (!strncmp(body, "FHB,SEND,", 9)) {
    int n = bridgeframe::split(body, f, 4);
    if (n < 4) return;
    uint32_t id = (uint32_t)strtoul(f[2], nullptr, 10);
    char text[MSG_TEXT_MAX + 1];
    strlcpy(text, f[3], sizeof(text));
    const char* why = "";
    char b[bridgeframe::MAX_LINE];
    if (!id) why = "bad id";
    else if (!text[0]) why = "empty text";
    else if (!app::canSend(why)) {
    } else if (msg::send(text, why, id)) {
      s_sends++;
      snprintf(b, sizeof(b), "FHB,SENT,%lu,OK", (unsigned long)id);
      emit(b);
      terminal::printAsync("[bridge] %s", text);
      return;
    }
    snprintf(b, sizeof(b), "FHB,SENT,%lu,ERR,%s", (unsigned long)id, why);
    emit(b);
    return;
  }
  int n = bridgeframe::split(body, f, MAX_REMOTE + 2);
  if (n >= 2 && !strcmp(f[1], "REMOTE")) {
    s_remoteCount = 0;
    for (int i = 2; i < n && s_remoteCount < MAX_REMOTE; i++)
      if (f[i][0]) strlcpy(s_remote[s_remoteCount++], f[i], sizeof(s_remote[0]));
  } else if (n >= 2 && !strcmp(f[1], "WHO")) {
    sendHelloDir();
  }
}

void onText(const char* from, uint16_t seq, float rssi, const char* text) {
  if (!enabled()) return;
  char b[bridgeframe::MAX_LINE];
  snprintf(b, sizeof(b), "FHB,TXT,%s,%u,%.0f,%s", from, seq, rssi, text);
  emit(b);
}

void onPos(const char* call, double lat, double lon, double altM, float rssi, float snr) {
  if (!enabled()) return;
  char b[bridgeframe::MAX_LINE];
  snprintf(b, sizeof(b), "FHB,POS,%s,%.6f,%.6f,%.0f,%.0f,%.1f", call, lat, lon, altM, rssi, snr);
  emit(b);
}

void printStatus(Print& out) {
  if (!enabled()) return;
  out.printf("Bridge:    on, frames in %lu (bad %lu), out %lu, texts sent for the Pi %lu, remote calls %d\r\n",
             (unsigned long)s_rxFrames, (unsigned long)s_badFrames, (unsigned long)s_txFrames, (unsigned long)s_sends,
             s_remoteCount);
}

}  // namespace bridge
