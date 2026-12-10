// Host test for text ACK/retry (msg.cpp). Build and run from this folder:
//   g++ -std=gnu++17 -I sim -I ../../include -I ../../src test_msg.cpp ../../src/msg.cpp ../../src/packet.cpp -o msgt && ./msgt
#include "Arduino.h"
#include "../../src/settings.h"
#include "../../src/msg.h"
#include "../../src/net.h"
#include "../../src/radio.h"
#include "../../src/app.h"
#include "../../src/terminal.h"
#include "../../src/packet.h"
#include <string>
#include <vector>

Settings g_settings;
EspClass ESP;
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
long random(long a, long b) { return a + rand() % (b - a); }
uint8_t netTag() { return 0x42; }
static uint16_t g_seq = 100;
namespace app { uint16_t nextSeq() { return g_seq++; } }
namespace apc { int8_t nowDbm() { return 7; } }
namespace voice { bool activeRecently() { return false; } }
namespace net {
uint8_t myAddr() { return 3; }
uint16_t currentN() { return 8; }
static int g_more = -1;
void noteMoreToSend(uint8_t, int left) { g_more = left; }
const char* nodeLabel(uint8_t a) { static char b[4][12]; static int k; char* s = b[k++ & 3]; snprintf(s, 12, "N%u", a); return s; }
}
static std::vector<std::vector<uint8_t>> g_sent;
static bool g_queueFull = false;
namespace radio {
bool send(const uint8_t* d, size_t l, int) { if (g_queueFull) return false; g_sent.emplace_back(d, d + l); return true; }
bool hopping() { return true; }
int txQueueSpace() { return g_queueFull ? 0 : 8; }
}
static std::vector<std::string> g_out;
namespace terminal {
void printAsync(const char* f, ...) { char b[300]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); g_out.push_back(b); printf("  > %s\n", b); }
}
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Radio "transmits" the last queued packet: calls the TX hook.
static uint16_t airLast() {
  auto& p = g_sent.back();
  uint16_t seq = p[4] | (p[5] << 8);
  msg::onTxStart(p[0] & 0x3F, seq, p[3]);
  return seq;
}
static void run(uint32_t ms) { for (uint32_t t = 0; t < ms; t += 10) { g_ms += 10; msg::loop(); } }
static void ack(uint8_t from, uint8_t orig, uint16_t seq) { uint8_t p[3] = {orig, (uint8_t)seq, (uint8_t)(seq >> 8)}; msg::onAck(from, p, 3); }
static char g_rx[256];
static bool rxText(uint8_t src, uint16_t seq, const char* t, uint8_t flags = 0) {
  return msg::onText(src, seq, flags, (const uint8_t*)t, strlen(t), g_rx, sizeof g_rx);
}
static bool outHas(const char* s) { for (auto& o : g_out) if (o.find(s) != std::string::npos) return true; return false; }

int main() {
  g_settings.textRetries = 2;
  strcpy(g_settings.name, "W6MRR");
  const char* why;
  uint32_t wait = (2 * 8 + 4) * (SLOT_US / 1000);

  printf("1. broadcast heard by two nodes, no retry\n");
  CHECK(msg::send("hello all", why), "send");
  CHECK(g_sent.size() == 1, "queued once");
  uint16_t s1 = airLast();
  ack(5, 3, s1); ack(7, 3, s1); ack(7, 3, s1); ack(9, 4, s1);  // dup, and one for another node
  run(wait + 50);
  CHECK(g_sent.size() == 1, "no retry, sent %zu", g_sent.size());
  CHECK(outHas("[heard by 2: N5, N7]"), "result line");
  CHECK(msg::pendingCount() == 0, "freed");

  printf("2. broadcast nobody hears: 1 + 2 retries, same seq\n");
  g_out.clear(); g_sent.clear();
  msg::send("anyone?", why);
  uint16_t s2 = airLast();
  run(wait + 50); CHECK(g_sent.size() == 2, "retry 1"); CHECK(airLast() == s2, "same seq");
  run(wait + 50); CHECK(g_sent.size() == 3, "retry 2"); airLast();
  run(wait + 50); CHECK(g_sent.size() == 3, "no 3rd retry");
  CHECK(outHas("[not acknowledged after 3 tries]"), "fail line");

  printf("3. timer only starts when the text goes on air\n");
  g_out.clear(); g_sent.clear();
  msg::send("slow", why);
  run(5000);  // still queued (busy slots)
  CHECK(g_sent.size() == 1, "no retry before TX");
  uint16_t s3 = airLast();
  run(500); ack(6, 3, s3);
  run(wait);
  CHECK(outHas("[heard by 1: N6]"), "heard after late TX");

  printf("4. directed: delivered on the addressee's ACK\n");
  g_out.clear(); g_sent.clear();
  msg::send("@KD2ABC meet at 5", why);
  uint16_t s4 = airLast();
  run(wait + 50); CHECK(g_sent.size() == 2, "retried"); airLast();
  run(300); ack(12, 3, s4); run(10);
  CHECK(outHas("[delivered to KD2ABC after 2 tries]"), "delivered");
  CHECK(msg::pendingCount() == 0, "freed");

  printf("5. receiver: dedupe, ack each copy, directed filter\n");
  g_out.clear(); g_sent.clear();
  CHECK(rxText(5, 900, "hi") == true, "new shown");
  CHECK(rxText(5, 900, "hi") == false, "dup hidden");
  CHECK(rxText(6, 900, "hi") == true, "other src shown");
  CHECK(rxText(5, 901, "@kd2abc x") == true, "directed to other shown");
  CHECK(rxText(5, 902, "@w6mrr x") == true, "directed to me shown");
  uint8_t buf[64];
  size_t n = msg::takeAck(buf, sizeof buf);
  CHECK(n == 9, "3 entries (dup merged, other-directed not acked), got %zu", n);
  CHECK(buf[0] == 5 && (buf[1] | buf[2] << 8) == 900, "entry 0");
  CHECK(buf[3] == 6, "entry 1");
  CHECK(buf[6] == 5 && (buf[7] | buf[8] << 8) == 902, "entry 2");
  CHECK(msg::takeAck(buf, sizeof buf) == 0, "drained");
  CHECK(rxText(5, 900, "hi") == false, "retry still hidden");
  CHECK(msg::takeAck(buf, sizeof buf) == 3, "but acked again");

  printf("6. ACK overflow keeps newest 13, takeAck honours max\n");
  for (int i = 0; i < 20; i++) rxText(8, 2000 + i, "x");
  n = msg::takeAck(buf, 30);
  CHECK(n == 30, "10 entries fit in 30 bytes, got %zu", n);
  CHECK((buf[1] | buf[2] << 8) == 2007, "oldest kept = 2007");
  CHECK(msg::takeAck(buf, sizeof buf) == 9, "3 left");

  printf("7. pending limit and full radio queue\n");
  g_sent.clear();
  for (int i = 0; i < 4; i++) CHECK(msg::send("q", why), "send %d", i);
  CHECK(!msg::send("q", why), "5th refused");
  run(61000);
  CHECK(outHas("[not sent: radio did not transmit it]"), "gave up on untransmitted");
  CHECK(msg::pendingCount() == 0, "freed");
  g_queueFull = true;
  CHECK(!msg::send("q", why), "queue full refused");
  CHECK(msg::pendingCount() == 0, "not tracked");
  g_queueFull = false;
  msg::send("q", why); airLast(); g_queueFull = true;
  run(wait + 200); CHECK(msg::pendingCount() == 1, "waiting to requeue");
  g_queueFull = false; run(20);
  CHECK(g_sent.size() == 6, "requeued once queue frees, sent %zu", g_sent.size());

  printf("8. long text: fragments, grant request, ACK once, timer at last fragment\n");
  g_out.clear(); g_sent.clear(); g_queueFull = false;
  char longT[201];
  for (int i = 0; i < 200; i++) longT[i] = 'A' + i % 26;
  longT[200] = 0;
  CHECK(msg::send(longT, why), "long send");
  CHECK(g_sent.size() == 5, "5 fragments, got %zu", g_sent.size());
  CHECK(net::g_more == 4, "asked for grant (4 more), got %d", net::g_more);
  CHECK(g_sent[0][3] == 0x05 && g_sent[4][3] == 0x45, "flags %02X %02X", g_sent[0][3], g_sent[4][3]);
  CHECK(g_sent[4].size() == 6 + 200 - 4 * 42, "last fragment length %zu", g_sent[4].size());
  uint16_t s8 = g_sent[0][4] | g_sent[0][5] << 8;
  for (auto& p : g_sent) CHECK((p[4] | p[5] << 8) == s8, "same seq on every fragment");
  // Fragments 0-3 on air, not the last: no retry however long it waits.
  for (int i = 0; i < 4; i++) msg::onTxStart(PKT_TEXT, s8, g_sent[i][3]);
  run(wait * 3);
  CHECK(g_sent.size() == 5, "no retry before the last fragment, sent %zu", g_sent.size());
  msg::onTxStart(PKT_TEXT, s8, g_sent[4][3]);
  run(wait + 50);
  CHECK(g_sent.size() == 10, "all 5 resent after no ACK, sent %zu", g_sent.size());
  msg::onTxStart(PKT_TEXT, s8, g_sent[9][3]);
  ack(5, 3, s8); run(wait + 50);
  CHECK(outHas("[heard by 1: N5 after 2 tries]"), "long text result");
  g_queueFull = true;
  CHECK(!msg::send(longT, why), "no room for 5 fragments: refused whole");
  g_queueFull = false;

  printf("9. receiver: reassembly out of order, missing fragment, resend\n");
  msg::takeAck(buf, sizeof buf);
  const char* f[3] = {"@W6MRR first part of a long message ok....", "second part of the long message, 42 chars.", "end"};
  CHECK(!rxText(9, 500, f[2], 0x23), "frag 2 alone: not complete");
  CHECK(!rxText(9, 500, f[0], 0x03), "frag 0: not complete");
  CHECK(msg::takeAck(buf, sizeof buf) == 0, "no ACK before complete");
  CHECK(rxText(9, 500, f[1], 0x13), "complete");
  CHECK(strlen(g_rx) == 42 + 42 + 3 && !strncmp(g_rx, f[0], 42) && !strcmp(g_rx + 84, "end"), "reassembled: %s", g_rx);
  CHECK(msg::takeAck(buf, sizeof buf) == 3, "one ACK for the whole text");
  CHECK(!rxText(9, 500, f[0], 0x03) && !rxText(9, 500, f[1], 0x13), "resend not shown");
  CHECK(msg::takeAck(buf, sizeof buf) == 0, "no ACK for resent middle fragments");
  CHECK(!rxText(9, 500, f[2], 0x23), "resend last not shown");
  CHECK(msg::takeAck(buf, sizeof buf) == 3, "ACK again at the resent last fragment");
  CHECK(!rxText(9, 501, "@K6ATV a", 0x02) && rxText(9, 501, "bc", 0x12), "directed to other: shown");
  CHECK(msg::takeAck(buf, sizeof buf) == 0, "directed to other: no ACK");
  CHECK(!rxText(9, 502, "x", 0x99), "bad flags ignored");

  printf("10. bridge hooks: proxy ACK for remote calls, done report for tagged texts\n");
  msg::takeAck(buf, sizeof buf);
  msg::setProxyHook([](const char* c) { return !strcasecmp(c, "KD2ABC"); });
  CHECK(rxText(9, 600, "@kd2abc hi", 0), "remote: shown");
  CHECK(msg::takeAck(buf, sizeof buf) == 3, "remote call: we ACK for it");
  CHECK(rxText(9, 601, "@N0XYZ hi", 0) && msg::takeAck(buf, sizeof buf) == 0, "other call: no ACK");
  msg::setProxyHook(nullptr);
  static uint32_t s_tag;
  static int s_heard;
  static char s_list[64];
  msg::setDoneHook([](uint32_t t, int h, const char* l) { s_tag = t; s_heard = h; strlcpy(s_list, l, sizeof s_list); });
  g_sent.clear();
  CHECK(msg::send("@K6ATV from the Pi", why, 77), "tagged send");
  uint16_t s10 = airLast();
  run(300); ack(12, 3, s10); run(10);
  CHECK(s_tag == 77 && s_heard == 1 && !strcmp(s_list, "K6ATV"), "done hook: tag %u heard %d list %s", s_tag, s_heard, s_list);

  printf(fails ? "%d FAILED\n" : "all msg tests passed\n", fails);
  return fails ? 1 : 0;
}
