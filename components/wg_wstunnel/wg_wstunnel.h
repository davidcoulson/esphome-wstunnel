#pragma once
#include <atomic>

#include <esp_event.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <lwip/err.h>

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/wireguard/wireguard.h"
#include "esphome/core/component.h"
#include "failover.h"
#include "frame.h"

struct pbuf;

namespace esphome::wg_wstunnel {

// Carries WireGuard's packets over a WebSocket to a wstunnel server while the direct UDP path is down.
//
// Threads: update() runs on the main loop and only decides. run_() owns the WebSocket client from creation to
// destruction. output_() runs on the lwIP thread, which must never wait for a WebSocket send (that send needs lwIP).
class WgWstunnel final : public PollingComponent {
 public:
  void setup() override;
  void update() override;
  void dump_config() override;

  void set_wireguard(wireguard::Wireguard *wg) { this->wg_ = wg; }
  void set_uri(const char *uri) { this->uri_ = uri; }
  void set_subprotocol(const char *subprotocol) { this->subprotocol_ = subprotocol; }
  void set_headers(const char *headers) { this->headers_ = headers; }
  void set_path_sensor(text_sensor::TextSensor *sensor) { this->path_sensor_ = sensor; }

 protected:
  void switch_to_(Path path);
  void publish_path_();
  void run_();
  static err_t output_(struct pbuf *q, void *arg);
  static void on_event_(void *arg, esp_event_base_t base, int32_t id, void *event_data);

  wireguard::Wireguard *wg_{nullptr};
  text_sensor::TextSensor *path_sensor_{nullptr};
  const char *uri_{nullptr};
  const char *subprotocol_{nullptr};
  const char *headers_{nullptr};

  Failover failover_;
  Path path_{Path::DIRECT};
  bool restarting_{false};

  QueueHandle_t queue_{nullptr};
  std::atomic<bool> wanted_{false};         // whether run_() should keep the WebSocket open
  std::atomic<bool> tunnel_active_{false};  // false on DIRECT, also while a probe keeps the WebSocket open
  std::atomic<bool> connected_{false};
  std::atomic<bool> closed_{false};
  FrameBuffer rx_;  // only touched by the WebSocket client's task
};

}  // namespace esphome::wg_wstunnel
