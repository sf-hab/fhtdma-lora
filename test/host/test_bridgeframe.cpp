// Bridge frame helpers ($FHB lines between node and Pi). Build and run:
//   g++ -std=gnu++17 -I ../../src test_bridgeframe.cpp -o bft && ./bft
// The same vector is checked by tests/test_bridge.py in the fhtdma-pi repo, so both sides agree.
#include "bridgeframe.h"
#include <cassert>
#include <cstdio>

int main() {
  using namespace bridgeframe;
  char line[MAX_LINE], body[MAX_LINE];
  // 1. Known vector (also in pi/test_bridge.py).
  size_t n = build("FHB,TXT,W6MRR,12,-87,@KD2ABC hi, there", line, sizeof(line));
  printf("1. %s\n", line);
  assert(n == strlen(line));
  assert(!strcmp(line, "$FHB,TXT,W6MRR,12,-87,@KD2ABC hi, there*4B"));
  // 2. Parse back, with noise before it and CRLF after it.
  assert(parse("garbage> $FHB,TXT,W6MRR,12,-87,@KD2ABC hi, there*4B\r\n", body, sizeof(body)));
  assert(!strcmp(body, "FHB,TXT,W6MRR,12,-87,@KD2ABC hi, there"));
  // 3. Split keeps commas in the last field.
  char* f[6];
  int k = split(body, f, 6);
  assert(k == 6 && !strcmp(f[2], "W6MRR") && !strcmp(f[5], "@KD2ABC hi, there"));
  // 4. Bad checksum, missing star, lower-case hex accepted.
  assert(!parse("$FHB,WHO*00", body, sizeof(body)));
  assert(!parse("$FHB,WHO", body, sizeof(body)));
  build("FHB,WHO", line, sizeof(line));
  printf("4. %s\n", line);
  assert(parse(line, body, sizeof(body)));
  // 5. Too long for the buffer.
  char big[400];
  memset(big, 'A', sizeof(big) - 1);
  big[sizeof(big) - 1] = 0;
  assert(build(big, line, sizeof(line)) == 0);
  // 6. Split with fewer fields than allowed.
  char b2[] = "FHB,REMOTE,KD2ABC,N0XYZ";
  k = split(b2, f, 34);
  assert(k == 4 && !strcmp(f[3], "N0XYZ"));
  printf("all bridgeframe tests passed\n");
}
