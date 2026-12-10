#include "msg.h"
#include "app.h"
#include "apc.h"
#include "voice.h"
#include "config.h"
#include "net.h"
#include "packet.h"
#include "radio.h"
#include "settings.h"
#include "terminal.h"

namespace msg {

static_assert(MAX_FRAGS * PKT_TEXT_MAX >= MSG_TEXT_MAX && MAX_FRAGS <= 8, "fragment count");

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// ---- Sender side ----------------------------------------------------------

struct Pending {
  bool used;
  bool directed;
  uint16_t seq;
  uint8_t tries;       // transmissions queued so far
  uint32_t sentMs;     // when the latest copy went on the air (0 = still queued)
  uint32_t queuedMs;   // when the latest copy was queued
  uint8_t heard[32];   // bitmap of addresses that acknowledged
  uint8_t heardCount;
  char to[9];          // directed: the call sign after '@'
  uint8_t frags;       // fragments (1 = a plain single-packet text)
  char text[MSG_TEXT_MAX + 1];
  uint32_t tag;        // bridge SEND id (0 = typed here)
};
static Pending s_pend[MAX_PENDING];

static void (*s_doneHook)(uint32_t, int, const char*) = nullptr;
static bool (*s_proxyHook)(const char*) = nullptr;
void setDoneHook(void (*fn)(uint32_t, int, const char*)) { s_doneHook = fn; }
void setProxyHook(bool (*fn)(const char*)) { s_proxyHook = fn; }

static uint8_t fragCount(size_t len) { return len <= PKT_TEXT_MAX ? 1 : (uint8_t)((len + PKT_TEXT_MAX - 1) / PKT_TEXT_MAX); }

// Queues every fragment of the text (all or none).
static bool queueText(Pending& m) {
  size_t total = strlen(m.text);
  if (radio::txQueueSpace() < m.frags) return false;
  portENTER_CRITICAL(&s_mux);
  uint32_t prevSent = m.sentMs;
  m.sentMs = 0;  // set again by onTxStart when the last fragment goes on the air
  portEXIT_CRITICAL(&s_mux);
  for (uint8_t i = 0; i < m.frags; i++) {
    size_t off = (size_t)i * PKT_TEXT_MAX;
    size_t n = total - off < PKT_TEXT_MAX ? total - off : PKT_TEXT_MAX;
    uint8_t flags = m.frags > 1 ? (uint8_t)((i << 4) | m.frags) : 0;
    uint8_t buf[PKT_MAX_LEN];
    PktHeader h = {PKT_TEXT, netTag(), net::myAddr(), flags, m.seq};
    size_t len = pktEncode(h, (const uint8_t*)m.text + off, n, buf, sizeof(buf));
    if (!len || !radio::send(buf, len)) {
      if (i == 0) {
        portENTER_CRITICAL(&s_mux);
        m.sentMs = prevSent;  // radio queue full: the caller tries again later
        portEXIT_CRITICAL(&s_mux);
        return false;
      }
      break;  // partly queued (should not happen after the space check): the retry covers it
    }
  }
  m.queuedMs = millis();
  m.tries++;
  // Long text: ask the manager for the free positions of the coming frames.
  if (m.frags > 1) net::noteMoreToSend(net::myAddr(), m.frags - 1);
  return true;
}

// "@CALL rest": copies CALL (up to 8 chars) into to. Returns false if the
// text is not directed.
static bool parseTo(const char* text, char* to, size_t toMax) {
  if (text[0] != '@') return false;
  size_t i = 1;
  while (text[i] && text[i] != ' ' && text[i] != ',' && text[i] != ':' && i - 1 < toMax - 1) {
    to[i - 1] = text[i];
    i++;
  }
  to[i - 1] = 0;
  return i > 1;
}

bool send(const char* text, const char*& why, uint32_t tag) {
  why = "";
  int slot = -1;
  for (int i = 0; i < MAX_PENDING; i++)
    if (!s_pend[i].used) {
      slot = i;
      break;
    }
  if (slot < 0) {
    why = "still waiting for acknowledgements, try again in a moment";
    return false;
  }
  Pending& m = s_pend[slot];
  memset(&m, 0, sizeof(m));
  strlcpy(m.text, text, sizeof(m.text));
  m.frags = fragCount(strlen(m.text));
  m.directed = parseTo(m.text, m.to, sizeof(m.to));
  m.seq = app::nextSeq();
  m.tag = tag;
  if (!queueText(m)) {
    why = "send queue full, try again";
    return false;
  }
  m.used = true;
  return true;
}

void onTxStart(uint8_t type, uint16_t seq, uint8_t flags) {
  if (type != PKT_TEXT) return;
  uint8_t cnt = flags & 0x0F, idx = flags >> 4;
  if (cnt > 1 && idx != cnt - 1) return;  // the wait starts with the last fragment
  uint32_t now = millis();
  portENTER_CRITICAL(&s_mux);
  for (int i = 0; i < MAX_PENDING; i++)
    if (s_pend[i].used && s_pend[i].seq == seq && s_pend[i].sentMs == 0) s_pend[i].sentMs = now ? now : 1;
  portEXIT_CRITICAL(&s_mux);
}

// How long to wait for ACKs after the text went on the air: every node gets
// its own slot within one frame; allow two frames plus some slack.
static uint32_t ackWaitMs() {
  if (!radio::hopping()) return 2500;
  return (2u * net::currentN() + 4u) * (SLOT_US / 1000);
}

static void finish(Pending& m) {
  char line[160];
  int l;
  if (m.directed) {
    if (m.heardCount)
      l = snprintf(line, sizeof(line), "[delivered to %s", m.to);
    else
      l = snprintf(line, sizeof(line), "[not acknowledged by %s", m.to);
  } else if (m.heardCount) {
    l = snprintf(line, sizeof(line), "[heard by %u:", m.heardCount);
    int shown = 0;
    for (int a = 0; a < 256 && l < (int)sizeof(line) - 16; a++)
      if (m.heard[a >> 3] & (1 << (a & 7))) {
        l += snprintf(line + l, sizeof(line) - l, "%s %s", shown ? "," : "", net::nodeLabel((uint8_t)a));
        shown++;
      }
    if (shown < m.heardCount) l += snprintf(line + l, sizeof(line) - l, " ...");
  } else {
    l = snprintf(line, sizeof(line), "[not acknowledged");
  }
  if (l < (int)sizeof(line) - 30)
    snprintf(line + l, sizeof(line) - l, m.tries > 1 ? " after %u tries]" : "]", m.tries);
  char shortText[16];
  strlcpy(shortText, m.text, sizeof(shortText));
  terminal::printAsync("%s \"%s%s\"", line, shortText, strlen(m.text) >= sizeof(shortText) ? "..." : "");
  if (m.tag && s_doneHook) {
    char list[120];
    int k = 0;
    list[0] = 0;
    if (m.directed) {
      if (m.heardCount) strlcpy(list, m.to, sizeof(list));
    } else {
      for (int a = 0; a < 256 && k < (int)sizeof(list) - 12; a++)
        if (m.heard[a >> 3] & (1 << (a & 7))) k += snprintf(list + k, sizeof(list) - k, "%s%s", k ? "," : "", net::nodeLabel((uint8_t)a));
    }
    s_doneHook(m.tag, m.heardCount, list);
  }
  m.used = false;
}

void onAck(uint8_t src, const uint8_t* p, size_t plen) {
  uint8_t me = net::myAddr();
  if (me == ADDR_NONE || src == ADDR_NONE) return;
  for (size_t o = 0; o + 3 <= plen; o += 3) {
    if (p[o] != me) continue;
    uint16_t seq = (uint16_t)(p[o + 1] | (p[o + 2] << 8));
    for (int i = 0; i < MAX_PENDING; i++) {
      Pending& m = s_pend[i];
      if (!m.used || m.seq != seq) continue;
      if (!(m.heard[src >> 3] & (1 << (src & 7)))) {
        m.heard[src >> 3] |= (uint8_t)(1 << (src & 7));
        m.heardCount++;
      }
      // Directed: only the addressee acknowledges, so one ACK is delivery.
      if (m.directed) finish(m);
    }
  }
}

// ---- Receiver side --------------------------------------------------------

struct Seen {
  uint8_t src;
  uint16_t seq;
  uint32_t ms;
  bool acked;  // we acknowledge it (broadcast, or directed to us)
};
static const int SEEN_MAX = 32;
static const uint32_t SEEN_KEEP_MS = 120000;
static Seen s_seen[SEEN_MAX];
static int s_seenNext = 0;

static uint8_t s_ack[ACK_MAX_ENTRIES * 3];
static int s_ackCount = 0;
static uint32_t s_ackFirstMs = 0;
static uint32_t s_ackJitterMs = 0;

static void queueAck(uint8_t src, uint16_t seq) {
  portENTER_CRITICAL(&s_mux);
  bool have = false;
  for (int i = 0; i < s_ackCount; i++)
    if (s_ack[i * 3] == src && s_ack[i * 3 + 1] == (uint8_t)seq && s_ack[i * 3 + 2] == (uint8_t)(seq >> 8)) have = true;
  if (!have) {
    if (s_ackCount == ACK_MAX_ENTRIES) {  // drop the oldest
      memmove(s_ack, s_ack + 3, (ACK_MAX_ENTRIES - 1) * 3);
      s_ackCount--;
    }
    if (s_ackCount == 0) {
      s_ackFirstMs = millis();
      s_ackJitterMs = 30 + (uint32_t)random(0, 400);
    }
    s_ack[s_ackCount * 3] = src;
    s_ack[s_ackCount * 3 + 1] = (uint8_t)seq;
    s_ack[s_ackCount * 3 + 2] = (uint8_t)(seq >> 8);
    s_ackCount++;
  }
  portEXIT_CRITICAL(&s_mux);
}

static bool callIsMe(const char* to) { return strcasecmp(to, g_settings.name) == 0; }

bool forSomeoneElse(const char* text) {
  char to[9];
  return parseTo(text, to, sizeof(to)) && !callIsMe(to) && strcasecmp(to, "ALL") != 0;
}

// Long texts being put back together.
struct Partial {
  bool used;
  uint8_t src;
  uint16_t seq;
  uint8_t count;
  uint8_t got;               // bitmap of fragments received
  uint8_t len[MAX_FRAGS];
  uint32_t ms;               // last fragment heard
  char data[MAX_FRAGS * PKT_TEXT_MAX];
};
static Partial s_part[4];
static const uint32_t PART_KEEP_MS = 90000;

static Seen* seenBefore(uint8_t src, uint16_t seq, uint32_t now) {
  for (int i = 0; i < SEEN_MAX; i++) {
    Seen& s = s_seen[i];
    if (s.ms && s.src == src && s.seq == seq && now - s.ms < SEEN_KEEP_MS) {
      s.ms = now ? now : 1;
      return &s;
    }
  }
  return nullptr;
}

static void markSeen(uint8_t src, uint16_t seq, uint32_t now, bool acked) {
  s_seen[s_seenNext] = {src, seq, now ? now : 1, acked};
  s_seenNext = (s_seenNext + 1) % SEEN_MAX;
}

static void clean(char* t) {
  for (; *t; t++)
    if (*t < 32 || *t > 126) *t = '?';
}

bool onText(uint8_t src, uint16_t seq, uint8_t flags, const uint8_t* p, size_t plen, char* out, size_t outMax) {
  uint32_t now = millis();
  if (plen > PKT_TEXT_MAX) plen = PKT_TEXT_MAX;
  uint8_t cnt = flags & 0x0F, idx = flags >> 4;
  if (cnt <= 1) {  // single-packet text
    size_t k = plen < outMax - 1 ? plen : outMax - 1;
    memcpy(out, p, k);
    out[k] = 0;
  } else {
    if (cnt > MAX_FRAGS || idx >= cnt) return false;
    if (Seen* s = seenBefore(src, seq, now)) {
      // A resend of a long text already shown: ACK again at its last fragment.
      if (idx == cnt - 1 && s->acked) queueAck(src, seq);
      return false;
    }
    Partial* pa = nullptr;
    for (auto& x : s_part)
      if (x.used && x.src == src && x.seq == seq && x.count == cnt) pa = &x;
    if (!pa) {
      Partial* oldest = &s_part[0];
      for (auto& x : s_part) {
        if (!x.used || now - x.ms > PART_KEEP_MS) {
          oldest = &x;
          break;
        }
        if ((int32_t)(x.ms - oldest->ms) < 0) oldest = &x;
      }
      pa = oldest;
      memset(pa, 0, sizeof(*pa));
      pa->used = true;
      pa->src = src;
      pa->seq = seq;
      pa->count = cnt;
    }
    pa->ms = now ? now : 1;
    memcpy(pa->data + (size_t)idx * PKT_TEXT_MAX, p, plen);
    pa->len[idx] = (uint8_t)plen;
    pa->got |= (uint8_t)(1 << idx);
    if (pa->got != (uint8_t)((1 << cnt) - 1)) return false;  // still waiting for fragments
    size_t o = 0;
    for (int i = 0; i < cnt && o < outMax - 1; i++) {
      size_t k = pa->len[i];
      if (o + k > outMax - 1) k = outMax - 1 - o;
      memcpy(out + o, pa->data + (size_t)i * PKT_TEXT_MAX, k);
      o += k;
    }
    out[o] = 0;
    pa->used = false;
  }
  clean(out);
  char to[9];
  bool directed = parseTo(out, to, sizeof(to));
  bool ack = !directed || callIsMe(to) || (s_proxyHook && s_proxyHook(to));
  if (ack) queueAck(src, seq);
  if (seenBefore(src, seq, now)) return false;  // a resend of a text already shown
  markSeen(src, seq, now, ack);
  return true;
}

size_t takeAck(uint8_t* buf, size_t max) {
  portENTER_CRITICAL(&s_mux);
  size_t n = (size_t)s_ackCount * 3;
  if (n > max) n = max - max % 3;
  if (n) {
    memcpy(buf, s_ack, n);
    int left = s_ackCount - (int)(n / 3);
    memmove(s_ack, s_ack + n, (size_t)left * 3);
    s_ackCount = left;
  }
  portEXIT_CRITICAL(&s_mux);
  return n;
}

void loop() {
  uint32_t now = millis();
  // Unslotted (hop off on a ham band): no own slot, send ACKs after a short
  // random delay so several receivers don't all answer at once.
  if (!radio::hopping() && s_ackCount && now - s_ackFirstMs >= s_ackJitterMs) {
    uint8_t pl[ACK_MAX_ENTRIES * 3 + 1];
    size_t n = takeAck(pl, ACK_MAX_ENTRIES * 3);
    if (n) {
      pl[n++] = apc::enc(apc::nowDbm());
      uint8_t buf[PKT_MAX_LEN];
      PktHeader h = {PKT_ACK, netTag(), net::myAddr(), 0, 0};
      size_t len = pktEncode(h, pl, n, buf, sizeof(buf));
      if (len) radio::send(buf, len);
    }
  }
  for (int i = 0; i < MAX_PENDING; i++) {
    Pending& m = s_pend[i];
    if (!m.used) continue;
    portENTER_CRITICAL(&s_mux);
    uint32_t sent = m.sentMs;
    portEXIT_CRITICAL(&s_mux);
    if (sent == 0) {
      // Never went out (radio blocked, net lost): give up after a while.
      if (now - m.queuedMs > 60000) {
        terminal::printAsync("[not sent: radio did not transmit it] \"%s\"", m.text);
        m.used = false;
      }
      continue;
    }
    // While someone talks, ACKs only get out in the window slots: keep waiting
    // instead of counting it as a miss.
    if (voice::activeRecently()) {
      portENTER_CRITICAL(&s_mux);
      if (m.sentMs) m.sentMs = now ? now : 1;
      portEXIT_CRITICAL(&s_mux);
      continue;
    }
    if (now - sent < ackWaitMs()) continue;
    if (m.heardCount == 0 && m.tries <= g_settings.textRetries) {
      queueText(m);  // if the radio queue is full, it is tried again next loop
      continue;
    }
    finish(m);
  }
}

int pendingCount() {
  int n = 0;
  for (int i = 0; i < MAX_PENDING; i++) n += s_pend[i].used;
  return n;
}

void printStatus(Print& out) {
  out.printf("Text:      %d waiting for ACK, retries %u, %d ACKs to send\r\n", pendingCount(), g_settings.textRetries,
             s_ackCount);
}

}  // namespace msg
