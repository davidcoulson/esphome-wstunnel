#pragma once
#include <cstdint>

namespace esphome::wg_wstunnel {

enum class Path : uint8_t { DIRECT, WEBSOCKET };
enum class Uplink : uint8_t { NONE, LTE, OTHER };

struct FailoverInput {
  uint32_t now_ms;
  Uplink uplink;
  bool handshake_since_switch;  // peer_up can still be true from the previous path, so it is not enough alone
  bool peer_up;
};

// Picks the path. No ESPHome or ESP-IDF here, so it runs in tests/test_failover.cpp.
class Failover {
 public:
  static constexpr uint32_t DIRECT_GRACE_MS = 180000;
  static constexpr uint32_t DIRECT_LOST_MS = 60000;  // on top of the 180 s peer_up stays true after a handshake
  static constexpr uint32_t BACKUP_TRY_MS = 120000;  // Cloudflare can take over a minute to notice a dead uplink
  static constexpr uint32_t DIRECT_RETRY_MS = 1800000;
  static constexpr uint32_t DIRECT_PROBE_MS = 25000;

  Path update(const FailoverInput &in) {
    const uint32_t now = in.now_ms;
    const uint32_t elapsed = now - this->last_update_;
    this->last_update_ = now;
    if (this->started_ && in.uplink == Uplink::NONE) {
      // With no uplink neither path can be judged, so stop the clocks.
      this->entered_ += elapsed;
      this->last_good_ += elapsed;
      return this->path_;
    }
    if (!this->started_ || in.uplink != Uplink::LTE) {
      this->started_ = true;
      this->probing_ = false;
      this->enter_(Path::DIRECT, now);
      return this->path_;
    }
    const bool good = in.peer_up && in.handshake_since_switch;
    if (good) {
      this->last_good_ = now;
      this->worked_ = true;
    }
    const uint32_t bad_for = now - this->last_good_;

    if (this->probing_) {
      if (good) {
        this->probing_ = false;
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
    } else if (now - this->backup_since_ >= DIRECT_RETRY_MS) {
      this->probing_ = true;
      this->enter_(Path::DIRECT, now);
    }
    return this->path_;
  }

  bool probing() const { return this->probing_; }

 protected:
  void enter_(Path p, uint32_t now) {
    this->path_ = p;
    this->worked_ = false;
    this->entered_ = this->last_good_ = now;
  }

  Path path_{Path::DIRECT};
  bool started_{false};
  bool probing_{false};
  bool worked_{false};  // since entering this path
  uint32_t last_update_{0};
  uint32_t entered_{0};
  uint32_t last_good_{0};
  uint32_t backup_since_{0};
};

}  // namespace esphome::wg_wstunnel
