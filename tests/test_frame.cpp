#include "../components/wg_wstunnel/frame.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using esphome::wg_wstunnel::FrameBuffer;
using esphome::wg_wstunnel::MAX_PACKET;

#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("line %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
  } while (0)

int main() {
  uint8_t src[MAX_PACKET + 1];
  for (int i = 0; i <= MAX_PACKET; i++)
    src[i] = i * 7;
  FrameBuffer f;

  // whole frames
  CHECK(f.add(1, 0, src, 1, 2, true));
  CHECK(f.add(MAX_PACKET, 0, src, MAX_PACKET, 2, true));
  CHECK(memcmp(f.data, src, MAX_PACKET) == 0);
  // refused: empty, too long, text, continuation, not final
  CHECK(!f.add(0, 0, src, 0, 2, true));
  CHECK(!f.add(MAX_PACKET + 1, 0, src, MAX_PACKET + 1, 2, true));
  CHECK(!f.add(10, 0, src, 10, 1, true));
  CHECK(!f.add(10, 0, src, 10, 0, true));
  CHECK(!f.add(10, 0, src, 10, 2, false));

  // one frame delivered in three reads
  memset(f.data, 0, sizeof(f.data));
  CHECK(!f.add(148, 0, src, 60, 2, true));
  CHECK(!f.add(148, 60, src + 60, 80, 2, true));
  CHECK(f.add(148, 140, src + 140, 8, 2, true));
  CHECK(memcmp(f.data, src, 148) == 0);

  // a lost piece must not produce a packet, and the next whole frame still works
  CHECK(!f.add(148, 0, src, 60, 2, true));
  CHECK(!f.add(148, 100, src + 100, 48, 2, true));
  CHECK(f.add(20, 0, src, 20, 2, true));
  // a tail without its start, and pieces that overrun their frame
  CHECK(!f.add(100, 60, src, 40, 2, true));
  CHECK(!f.add(100, 0, src, 60, 2, true));
  CHECK(!f.add(100, 60, src, 41, 2, true));
  CHECK(!f.add(100, 0, src, -1, 2, true));
  // a negative offset right after a refused piece, where have is -1 too
  CHECK(!f.add(100, 60, src, 40, 2, true));
  CHECK(!f.add(100, -1, src, 4, 2, true));
  CHECK(f.have == -1);
  printf("frame ok\n");
}
