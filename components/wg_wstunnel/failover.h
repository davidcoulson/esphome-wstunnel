#pragma once
#include <cstdint>

namespace esphome::wg_wstunnel {

enum class Path : uint8_t { DIRECT, WEBSOCKET };
enum class Uplink : uint8_t { NONE, LTE, OTHER };

struct FailoverInput {
  uint32_t now_ms;
  Uplink uplink;
  // peer_up can still be true from the previous path, so it is not enough alone. While probing: a direct handshake.
  bool handshake_since_switch;
  bool peer_up;
  bool can_probe{true};
};

// Picks the path. No ESPHome or ESP-IDF here, so it runs in tests/test_failover.cpp.
class Failover {
 public:
  static constexpr uint32_t DIRECT_GRACE_MS = 180000;
  static constexpr uint32_t DIRECT_LOST_MS = 60000;  // on top of the 180 s peer_up stays true after a handshake
  static constexpr uint32_t BACKUP_TRY_MS = 120000;  // Cloudflare can take over a minute to notice a dead uplink
  static constexpr uint32_t DIRECT_RETRY_MS = 1800000;
  static constexpr uint32_t DIRECT_PROBE_MS = 25000;
  static constexpr uint32_t OTHER_SETTLE_MS = 300000;  // WiFi that lasts this long makes LTE start from scratch

  Path update(const FailoverInput &in) {
    const uint32_t now = in.now_ms;
    const uint32_t elapsed = now - this->last_update_;
    this->last_update_ = now;
    if (!this->started_) {
      this->started_ = true;
      this->enter_(Path::DIRECT, now);
      return this->path_;
    }
    if (in.uplink != Uplink::LTE) {
      // Neither path can be judged over LTE now, so stop the clocks.
      this->entered_ += elapsed;
      this->last_good_ += elapsed;
      this->backup_since_ += elapsed;
      if (this->probing_) {
        this->probing_ = false;
        this->backup_since_ = now;
        this->enter_(Path::WEBSOCKET, now);
      }
      if (in.uplink == Uplink::OTHER)
        this->on_other_(now, elapsed);
      else
        this->other_ms_ = 0;
      return this->other_ ? Path::DIRECT : this->path_;
    }
    const bool good = in.peer_up && in.handshake_since_switch && !this->other_;  // not the handshake made over WiFi
    this->other_ = false;
    if (good) {
      this->last_good_ = now;
      this->worked_ = true;
    }
    const uint32_t bad_for = now - this->last_good_;

    if (this->probing_) {
      if (good) {
        this->probing_ = false;
        this->enter_(Path::DIRECT, now);
      } else if (now - this->entered_ >= DIRECT_PROBE_MS) {
        this->probing_ = false;
        this->backup_since_ = now;
        this->enter_(Path::WEBSOCKET, now);
      }
    } else if (this->path_ == Path::DIRECT) {
      if (bad_for >= (this->worked_ ? DIRECT_LOST_MS : DIRECT_GRACE_MS)) {
        this->backup_since_ = now;
        this->enter_(Path::WEBSOCKET, now);
      }
    } else if (bad_for >= BACKUP_TRY_MS) {
      this->enter_(Path::DIRECT, now);
    } else if (now - this->backup_since_ >= DIRECT_RETRY_MS && in.can_probe) {
      this->probing_ = true;
      this->entered_ = now;
    }
    return this->path_;
  }

  // The path stays WEBSOCKET meanwhile.
  bool probing() const { return this->probing_; }

 protected:
  // Direct at once, but path_ keeps what LTE goes back to: WiFi that comes and goes must not keep undoing the failover.
  void on_other_(uint32_t now, uint32_t elapsed) {
    if (!this->other_) {
      this->other_ = true;
      this->other_ms_ = 0;
      this->worked_ = false;  // WireGuard restarts, so its peer_up no longer adds 180 s
    } else if (this->other_ms_ < OTHER_SETTLE_MS) {
      this->other_ms_ += elapsed;
    }
    if (this->other_ms_ >= OTHER_SETTLE_MS)
      this->enter_(Path::DIRECT, now);
  }

  void enter_(Path p, uint32_t now) {
    this->path_ = p;
    this->worked_ = false;
    this->entered_ = this->last_good_ = now;
  }

  Path path_{Path::DIRECT};
  bool started_{false};
  bool probing_{false};
  bool worked_{false};  // since entering this path
  bool other_{false};   // since leaving LTE for another uplink
  uint32_t other_ms_{0};
  uint32_t last_update_{0};
  uint32_t entered_{0};
  uint32_t last_good_{0};
  uint32_t backup_since_{0};
};

}  // namespace esphome::wg_wstunnel
