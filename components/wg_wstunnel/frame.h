#pragma once
#include <cstdint>
#include <cstring>

namespace esphome::wg_wstunnel {

static constexpr int MAX_PACKET = 1500;

// One UDP datagram is one binary WebSocket frame, but the client library may deliver a frame in several reads.
struct FrameBuffer {
  uint8_t data[MAX_PACKET];
  int have{0};

  // True when data holds a whole packet of payload_len bytes. Anything unexpected is dropped; WireGuard copes with loss.
  bool add(int payload_len, int offset, const uint8_t *src, int len, uint8_t opcode, bool fin) {
    if (offset == 0)
      this->have = 0;
    const bool ok = fin && opcode == 2 && payload_len > 0 && payload_len <= MAX_PACKET && len > 0 &&
                    offset >= 0 && offset == this->have && len <= payload_len - offset;
    if (!ok) {
      this->have = -1;  // no offset matches until the next frame starts at 0
      return false;
    }
    memcpy(this->data + offset, src, len);
    this->have += len;
    return this->have == payload_len;
  }
};

}  // namespace esphome::wg_wstunnel
