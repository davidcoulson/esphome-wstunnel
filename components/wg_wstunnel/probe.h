#pragma once
#include <cstdint>

namespace esphome::wg_wstunnel {

// Tries the direct path while the backup carries on. Only the handshake uses UDP until one succeeds, so a dead direct
// path costs the connections inside the tunnel nothing. No ESPHome or ESP-IDF here, so it runs in tests/test_probe.cpp.
struct Probe {
  static constexpr uint8_t INITIATION = 1;  // WireGuard message types
  static constexpr uint8_t DATA = 4;

  bool active{false};
  uint32_t before{0};  // own_handshake() when the probe started

  // The backup cannot renew its session during a probe, and WireGuard drops one after 180 s. It renews it at 120 s.
  static bool can_start(bool valid, uint32_t age_ms) { return !valid || age_ms < 120000; }

  // When the session's handshake finished, in ms, or 0 if this side did not start it. The server's own can arrive
  // although nothing gets out on the direct path; the answer to ours proves both ways.
  static uint32_t own_handshake(bool valid, bool initiator, uint32_t ms) { return valid && initiator ? ms : 0; }

  void start(uint32_t latest) {
    this->active = true;
    this->before = latest;
  }
  void stop() { this->active = false; }

  bool proven(uint32_t latest) const { return this->active && latest != 0 && latest != this->before; }
  bool use_udp(uint8_t type, uint32_t latest) const {
    return this->active && (type == INITIATION || this->proven(latest));
  }
  // Whether a packet from the WebSocket may reach WireGuard. A handshake from there would count as a direct one.
  bool accept(uint8_t type) const { return !this->active || type == DATA; }
};

}  // namespace esphome::wg_wstunnel
