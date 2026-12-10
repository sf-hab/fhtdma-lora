#include "hopseq.h"
#include "config.h"
#include <string.h>
#include <ctype.h>

#ifdef ARDUINO
#include <freertos/FreeRTOS.h>
#include <mbedtls/sha256.h>
#else
#include "sha256_host.h"  // test builds only
#endif

namespace hopseq {

// setKey runs on the main loop (core 1) while channel() runs in the radio task
// (core 0). The new key goes into s_newKey under a lock; channel() picks it up
// and rebuilds its own copy, so a half-written key never gets cached.
#ifdef ARDUINO
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define KEY_LOCK() portENTER_CRITICAL(&s_mux)
#define KEY_UNLOCK() portEXIT_CRITICAL(&s_mux)
#else
#define KEY_LOCK()
#define KEY_UNLOCK()
#endif
static uint8_t s_newKey[16];
static volatile uint32_t s_keyGen = 0;
static uint32_t s_usedGen = 0;
static uint8_t s_key[16];  // channel()'s copy
static uint8_t s_perm[M];
static int64_t s_cachedEpoch = -1;

#define ROTL(x, b) (uint64_t)(((x) << (b)) | ((x) >> (64 - (b))))
#define SIPROUND             \
  do {                       \
    v0 += v1;                \
    v1 = ROTL(v1, 13);       \
    v1 ^= v0;                \
    v0 = ROTL(v0, 32);       \
    v2 += v3;                \
    v3 = ROTL(v3, 16);       \
    v3 ^= v2;                \
    v0 += v3;                \
    v3 = ROTL(v3, 21);       \
    v3 ^= v0;                \
    v2 += v1;                \
    v1 = ROTL(v1, 17);       \
    v1 ^= v2;                \
    v2 = ROTL(v2, 32);       \
  } while (0)

static uint64_t le64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
  return v;
}

uint64_t siphash24(const uint8_t key[16], const uint8_t* in, size_t inlen) {
  uint64_t k0 = le64(key), k1 = le64(key + 8);
  uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
  uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
  uint64_t v2 = 0x6c7967656e657261ULL ^ k0;
  uint64_t v3 = 0x7465646279746573ULL ^ k1;
  const uint8_t* end = in + inlen - (inlen % 8);
  uint64_t b = ((uint64_t)inlen) << 56;
  for (; in != end; in += 8) {
    uint64_t m = le64(in);
    v3 ^= m;
    SIPROUND;
    SIPROUND;
    v0 ^= m;
  }
  switch (inlen & 7) {
    case 7: b |= ((uint64_t)in[6]) << 48; /* fallthrough */
    case 6: b |= ((uint64_t)in[5]) << 40; /* fallthrough */
    case 5: b |= ((uint64_t)in[4]) << 32; /* fallthrough */
    case 4: b |= ((uint64_t)in[3]) << 24; /* fallthrough */
    case 3: b |= ((uint64_t)in[2]) << 16; /* fallthrough */
    case 2: b |= ((uint64_t)in[1]) << 8;  /* fallthrough */
    case 1: b |= ((uint64_t)in[0]); break;
    case 0: break;
  }
  v3 ^= b;
  SIPROUND;
  SIPROUND;
  v0 ^= b;
  v2 ^= 0xff;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  SIPROUND;
  return v0 ^ v1 ^ v2 ^ v3;
}

void permutation(const uint8_t key[16], uint32_t epoch, uint8_t out[M]) {
  for (int i = 0; i < M; i++) out[i] = (uint8_t)i;
  uint8_t msg[8];
  for (int b = 0; b < 4; b++) msg[b] = (uint8_t)(epoch >> (8 * b));
  for (uint32_t i = M - 1; i > 0; i--) {
    for (int b = 0; b < 4; b++) msg[4 + b] = (uint8_t)(i >> (8 * b));
    uint64_t r = siphash24(key, msg, sizeof(msg));
    uint32_t j = (uint32_t)(r % (i + 1));  // bias < 1e-17, negligible
    uint8_t t = out[i];
    out[i] = out[j];
    out[j] = t;
  }
}

void keyFromCall(const char* call, uint8_t key[16]) {
  char up[16];
  size_t n = 0;
  for (; call[n] && n < sizeof(up) - 1; n++) up[n] = (char)toupper((unsigned char)call[n]);
  up[n] = 0;
  uint8_t digest[32];
  mbedtls_sha256((const unsigned char*)up, n, digest, 0);
  memcpy(key, digest, 16);
}

void setKey(const uint8_t key[16]) {
  KEY_LOCK();
  memcpy(s_newKey, key, 16);
  s_keyGen = s_keyGen + 1;
  KEY_UNLOCK();
}

// Skip masks: written by the main loop, copied by channel() like the key.
// A mask takes effect at an epoch boundary (fromEpoch).
struct MaskState {
  uint8_t cur[16];
  int64_t curFromEpoch;   // epoch where cur took effect
  uint8_t next[16];
  int64_t nextFromEpoch;  // -1 = nothing pending
  bool curSub, nextSub;   // false: skipped slots stay silent (orthogonal nets)
};
static MaskState s_newMask = {{0}, -1000, {0}, -1, true, true};
static volatile uint32_t s_maskGen = 0;
static uint32_t s_usedMaskGen = 0;
static MaskState s_mask = {{0}, -1000, {0}, -1, true, true};

int skipCount(const uint8_t mask[16]) {
  int n = 0;
  for (int c = 0; c < M; c++) n += (mask[c >> 3] >> (c & 7)) & 1;
  return n;
}

bool setSkip(const uint8_t mask[16], int64_t fromSlot, int64_t nowSlot, bool substitute) {
  uint8_t m[16];
  memcpy(m, mask, 16);
  m[15] &= 0x7F;  // channel 127 doesn't exist
  int x = skipCount(m);
  if (x > MAX_SKIP || (substitute && x && (M - x) % 3)) return false;  // three equal lanes
  int64_t fromEpoch = fromSlot <= 0 ? -1000 : (fromSlot + M - 1) / M;  // next epoch boundary
  int64_t nowEpoch = nowSlot / M;
  KEY_LOCK();
  MaskState& ms = s_newMask;
  if (ms.nextFromEpoch >= 0 && nowEpoch >= ms.nextFromEpoch) {  // pending one is in effect by now
    memcpy(ms.cur, ms.next, 16);
    ms.curSub = ms.nextSub;
    ms.curFromEpoch = ms.nextFromEpoch;
    ms.nextFromEpoch = -1;
  }
  if (fromEpoch <= nowEpoch) {
    memcpy(ms.cur, m, 16);
    ms.curSub = substitute;
    ms.curFromEpoch = fromEpoch;
    ms.nextFromEpoch = -1;
  } else {
    memcpy(ms.next, m, 16);
    ms.nextSub = substitute;
    ms.nextFromEpoch = fromEpoch;
  }
  s_maskGen = s_maskGen + 1;
  KEY_UNLOCK();
  return true;
}

static inline bool bit(const uint8_t* m, int c) { return (m[c >> 3] >> (c & 7)) & 1; }

// Substitute table for one epoch: SUB_NATIVE, a channel, or SUB_NONE (no TX).
static const uint8_t SUB_NATIVE = 0xFE, SUB_NONE = 0xFF;
static uint8_t s_sub[M];
static int64_t s_subEpoch = -1;
static uint32_t s_subGen = 0;
static uint8_t s_permE[5][M];  // permutations of epochs e-2..e+2
static uint8_t s_invE[5][M];   // inverse: position of each channel

// Rules (see hopseq.h): skipped slots of epoch e go to allowed channels of
// lane e mod 3 (lane = index in the allowed list mod 3), each at most once per
// epoch, so a channel gets at most one extra slot in any three epochs, and
// only where no 20 s window around the slot already holds 3 of its own
// slots. The first two epochs after a mask change get no substitutes at all
// (those slots stay silent), so masks never mix inside a window.
static void buildSub(int64_t e) {
  const uint8_t* mask;
  int64_t since;
  bool subst;
  if (s_mask.nextFromEpoch >= 0 && e >= s_mask.nextFromEpoch) {
    mask = s_mask.next;
    since = e - s_mask.nextFromEpoch;
    subst = s_mask.nextSub;
  } else {
    mask = s_mask.cur;
    since = e - s_mask.curFromEpoch;
    subst = s_mask.curSub;
  }
  int x = skipCount(mask);
  for (int k = 0; k < 5; k++) {
    int64_t ek = e - 2 + k;
    permutation(s_key, (uint32_t)(ek < 0 ? 0 : ek), s_permE[k]);
    for (int i = 0; i < M; i++) s_invE[k][s_permE[k][i]] = (uint8_t)i;
  }
  memcpy(s_perm, s_permE[2], M);
  s_cachedEpoch = e;
  for (int i = 0; i < M; i++) s_sub[i] = bit(mask, s_perm[i]) ? SUB_NONE : SUB_NATIVE;
  if (x == 0 || since < 2 || !subst) return;
  // Eligible channels: allowed, lane e mod 3.
  uint8_t elig[M];
  int ne = 0, idx = 0;
  for (int c = 0; c < M; c++) {
    if (bit(mask, c)) continue;
    if (idx % 3 == (int)(e % 3)) elig[ne++] = (uint8_t)c;
    idx++;
  }
  if (!ne) return;
  bool used[M] = {};
  int start = (int)(((e / 3) * x) % ne);
  int j = 0;
  for (int i = 0; i < M; i++) {
    if (s_sub[i] != SUB_NONE) continue;
    int64_t p = e * M + i;
    for (int t = 0; t < ne; t++) {
      uint8_t c = elig[(start + j + t) % ne];
      if (used[c]) continue;
      // Own slots of c in epochs e-2..e+2 (absolute, ascending).
      int64_t n[5];
      for (int k = 0; k < 5; k++) n[k] = (e - 2 + k) * M + s_invE[k][c];
      bool ok = true;
      for (int k = 0; k + 2 < 5 && ok; k++) {
        int64_t lo = n[k] < p ? n[k] : p, hi = n[k + 2] > p ? n[k + 2] : p;
        if (hi - lo < DWELL_WINDOW_SLOTS) ok = false;  // a 20 s window would hold 4
      }
      if (!ok) continue;
      used[c] = true;
      s_sub[i] = c;
      break;
    }
    j++;
  }
}

static uint32_t s_subKeyGen = 0;

static void refresh(int64_t epoch) {
  if (s_keyGen != s_usedGen) {
    KEY_LOCK();
    memcpy(s_key, s_newKey, 16);
    s_usedGen = s_keyGen;
    KEY_UNLOCK();
    s_cachedEpoch = -1;
  }
  if (s_maskGen != s_usedMaskGen) {
    KEY_LOCK();
    s_mask = s_newMask;
    s_usedMaskGen = s_maskGen;
    KEY_UNLOCK();
  }
  if (epoch != s_subEpoch || s_subGen != s_usedMaskGen || s_subKeyGen != s_usedGen) {
    buildSub(epoch);
    s_subEpoch = epoch;
    s_subGen = s_usedMaskGen;
    s_subKeyGen = s_usedGen;
  }
}

uint8_t channel(int64_t slot, uint8_t net) {
  if (slot < 0) slot = 0;
  refresh(slot / M);
  uint8_t base = s_perm[slot % M];
  uint8_t sub = s_sub[slot % M];
  if (sub < M) base = sub;
  return (uint8_t)((base + NET_SPACING * net) % M);
}

bool txAllowed(int64_t slot) {
  if (slot < 0) slot = 0;
  refresh(slot / M);
  return s_sub[slot % M] != SUB_NONE;
}

}  // namespace hopseq
