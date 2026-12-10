// Host test for the hop sequence. Build and run:
//   g++ -std=c++17 -O2 -I. -I../../src test_hopseq.cpp ../../src/hopseq.cpp -lcrypto -o t && ./t
#include "hopseq.h"
#include "config.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <cstdlib>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

int main() {
  // SipHash-2-4 reference vector (key 00..0f, message 00..0e)
  uint8_t k[16], m[15];
  for (int i = 0; i < 16; i++) k[i] = i;
  for (int i = 0; i < 15; i++) m[i] = i;
  CHECK(hopseq::siphash24(k, m, 15) == 0xa129ca6149be45e5ULL, "siphash vector");

  uint8_t key[16];
  hopseq::keyFromCall("w6mrr", key);
  hopseq::setKey(key);

  // Each epoch is a permutation; epochs differ.
  uint8_t p0[127], p1[127];
  for (uint32_t e = 0; e < 2000; e++) {
    hopseq::permutation(key, e, p1);
    bool seen[127] = {};
    for (int i = 0; i < 127; i++) { CHECK(p1[i] < 127 && !seen[p1[i]], "epoch %u not a permutation", e); seen[p1[i]] = true; }
    if (e) CHECK(memcmp(p0, p1, 127) != 0, "epoch %u repeats", e);
    memcpy(p0, p1, 127);
  }

  // Dwell: at most 0.4 s on any channel in any 20 s window (T = 120 ms -> 167 slots),
  // counting a full 57-byte packet (105.7 ms on air) for every hit.
  const int W = DWELL_WINDOW_SLOTS;
  const int64_t S = 1000000, base = 13000000000LL;  // realistic slot numbers
  std::vector<uint8_t> ch(S);
  for (int64_t s = 0; s < S; s++) ch[s] = hopseq::channel(base + s);
  int count[127] = {}, worst = 0;
  long total[127] = {};
  for (int64_t s = 0; s < S; s++) {
    count[ch[s]]++; total[ch[s]]++;
    if (s >= W) count[ch[s - W]]--;
    for (int c = 0; c < 127; c++) if (count[c] > worst) worst = count[c];
  }
  CHECK(worst * 1057 <= 4000, "worst dwell %d slots (%d ms) in 20 s", worst, worst * 1057 / 10);
  long mn = S, mx = 0;
  for (int c = 0; c < 127; c++) { if (total[c] < mn) mn = total[c]; if (total[c] > mx) mx = total[c]; }
  CHECK(mx - mn <= 2, "unequal channel use %ld..%ld", mn, mx);

  // Orth mode: nets 0..9 never co-channel, always >= 12 channels apart (circular).
  for (int64_t s = 0; s < 100000; s++) {
    for (int a = 0; a < 10; a++) for (int b = a + 1; b < 10; b++) {
      int d = (hopseq::channel(base + s, a) - hopseq::channel(base + s, b) + 127) % 127;
      if (d > 63) d = 127 - d;
      if (d < 12) { CHECK(false, "nets %d,%d only %d apart", a, b, d); goto done; }
    }
  }
done:
  // Different call signs give different sequences.
  uint8_t key2[16];
  hopseq::keyFromCall("KD2ABC", key2);
  hopseq::permutation(key2, 5, p1);
  hopseq::permutation(key, 5, p0);
  CHECK(memcmp(p0, p1, 127) != 0, "call signs collide");

  // Adaptive hop set: skip 42 channels (the most allowed) and check dwell, equal use,
  // and that allowed channels keep their own slots.
  for (int nskip : {4, 19, 31}) {
    uint8_t mask[16] = {};
    srand(5 + nskip);
    int skipped = 0;
    while (skipped < nskip) { int c = rand() % 127; if (c == 63 || (mask[c >> 3] >> (c & 7)) & 1) continue; mask[c >> 3] |= 1 << (c & 7); skipped++; }
    uint8_t m43[16]; memcpy(m43, mask, 16);
    for (int c = 0; c < 127 && hopseq::skipCount(m43) < 32; c++) if (!((m43[c >> 3] >> (c & 7)) & 1) && c != 63) m43[c >> 3] |= 1 << (c & 7);
    CHECK(!hopseq::setSkip(m43, 0, base), "32 skipped channels must be refused");
    CHECK(hopseq::setSkip(mask, 1, base), "31 skipped refused");
    int cnt[127] = {}, w = 0, kept = 0, mismatch = 0, silent = 0;
    long tot[127] = {};
    std::vector<int16_t> used(S);
    for (int64_t s = 0; s < S; s++) {
      uint8_t c = hopseq::channel(base + s);
      if (s >= W && used[s - W] >= 0) cnt[used[s - W]]--;
      if (!hopseq::txAllowed(base + s)) { silent++; used[s] = -1; continue; }
      used[s] = c;
      if ((mask[c >> 3] >> (c & 7)) & 1) { CHECK(false, "skipped channel %d used", c); break; }
      if (!((mask[ch[s] >> 3] >> (ch[s] & 7)) & 1)) { kept++; if (c != ch[s]) mismatch++; }
      cnt[c]++; tot[c]++;
      if (cnt[c] > w) w = cnt[c];
    }
    CHECK(mismatch == 0, "%d allowed slots moved", mismatch);
    CHECK(w * 1057 <= 4000, "adaptive worst dwell %d slots (%d ms)", w, w * 1057 / 10);
    long a = S, z = 0;
    for (int c = 0; c < 127; c++) if (!((mask[c >> 3] >> (c & 7)) & 1)) { if (tot[c] < a) a = tot[c]; if (tot[c] > z) z = tot[c]; }
    CHECK(z - a <= z / 100 + 3, "adaptive unequal use %ld..%ld", a, z);
    CHECK(silent * 1000LL / S < 10, "%d silent slots", silent);
    printf("adaptive (%d skipped): worst dwell %d ms, use %ld..%ld per 1e6 slots, %d%% of slots unchanged, %d silent\n",
           nskip, w * 1057 / 10, a, z, (int)(100LL * kept / S), silent);
    // Pending mask takes effect at its slot.
    uint8_t none[16] = {};
    hopseq::setSkip(none, 0, base);
    hopseq::setSkip(mask, base + 500, base);
    bool earlyOk = true, lateOk = true;
    int64_t sw = (base + 500 + 126) / 127 * 127 - base;  // next epoch boundary
    int transitionSilent = 0;
    for (int64_t s = 0; s < 1000; s++) {
      uint8_t c = hopseq::channel(base + s);
      bool tx = hopseq::txAllowed(base + s);
      if (s < sw && (c != ch[s] || !tx)) earlyOk = false;
      if (s >= sw && tx && ((mask[c >> 3] >> (c & 7)) & 1)) lateOk = false;
      if (s >= sw && s < sw + 254 && !tx) transitionSilent++;
    }
    CHECK(transitionSilent > 0 && transitionSilent <= 2 * 31, "transition silent %d", transitionSilent);
    CHECK(earlyOk && lateOk, "pending mask switch");
    hopseq::setSkip(none, 0, base + 2000);
  }

  // Orthogonal-mode blocks: no substitutes, any count; blocked slots silent, the rest unchanged.
  {
    uint8_t mask[16] = {};
    for (int c : {10, 11, 40, 90, 91}) mask[c >> 3] |= 1 << (c & 7);
    CHECK(hopseq::setSkip(mask, 0, base, false), "5 blocked without substitutes refused");
    int bad = 0, silentOk = 0;
    for (int64_t s = 254; s < 20000; s++) {
      uint8_t c = hopseq::channel(base + s);
      bool tx = hopseq::txAllowed(base + s);
      bool blocked = (mask[ch[s] >> 3] >> (ch[s] & 7)) & 1;
      if (blocked) { if (tx) bad++; else silentOk++; }
      else if (!tx || c != ch[s]) bad++;
    }
    CHECK(bad == 0 && silentOk > 0, "orth blocks: %d wrong slots", bad);
    uint8_t none[16] = {};
    hopseq::setSkip(none, 0, base);
  }

  printf("worst dwell in 20 s: %d ms; channel use %ld..%ld per 1e6 slots\n", worst * 1057 / 10, mn, mx);
  printf("first 10 channels for W6MRR from slot %lld:", (long long)base);
  for (int i = 0; i < 10; i++) printf(" %d", ch[i]);
  printf("\n%s\n", fails ? "FAILED" : "ALL PASSED");
  return fails ? 1 : 0;
}
