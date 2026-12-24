#include "wg_wstunnel.h"

#include <cstdlib>
#include <cstring>

#include <esp_crt_bundle.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_websocket_client.h>
#include <freertos/task.h>
#include <lwip/dns.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/tcpip.h>
#include <lwip/udp.h>
#include <wireguard.h>
#include <wireguardif.h>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "probe.h"

namespace esphome::wg_wstunnel {

static const char *const TAG = "wg_wstunnel";

static constexpr uint32_t RECONNECT_MS = 10000;
static constexpr uint32_t CONNECT_LIMIT_MS = 30000;
static constexpr int QUEUE_LENGTH = 8;

struct Packet {
  uint16_t len;
  uint8_t data[];
};

static const char *path_name(Path path) {
  return path == Path::WEBSOCKET ? "Cloudflare" : "Direct";
}

static Uplink uplink() {
  esp_netif_t *netif = esp_netif_get_default_netif();
  const char *key = netif == nullptr ? nullptr : esp_netif_get_ifkey(netif);
  if (key == nullptr)
    return Uplink::NONE;
  return strcmp(key, "PPP_DEF") == 0 ? Uplink::LTE : Uplink::OTHER;
}

// One for the whole program, like the library's output hook. Only touched on the lwIP thread or with LwIPLock held.
static Probe probe;

// shortcut: Wireguard keeps its context, and so the current endpoint name, protected. This is the standard way around
// that without a copy of the name that can go stale; drop it once ESPHome has a getter.
using WireguardCtx = wireguard_ctx_t wireguard::Wireguard::*;
WireguardCtx wireguard_ctx();
template<WireguardCtx M> struct ExposeCtx {
  friend WireguardCtx wireguard_ctx() { return M; }
};
template struct ExposeCtx<&wireguard::Wireguard::wg_ctx_>;

// The functions below need the lwIP thread or LwIPLock.

// WireGuard's interface comes and goes with every restart, so look it up each time.
static struct netif *find_netif() {
  struct netif *netif;
  NETIF_FOREACH(netif) {
    if (netif->name[0] == 'w' && netif->name[1] == 'g' && netif->state != nullptr)
      return netif;
  }
  return nullptr;
}

static struct wireguard_peer *find_peer() {
  struct netif *netif = find_netif();
  if (netif == nullptr)
    return nullptr;
  for (auto &peer : static_cast<struct wireguard_device *>(netif->state)->peers) {
    if (peer.valid)
      return &peer;
  }
  return nullptr;
}

static uint32_t own_handshake(const struct wireguard_peer *peer) {
  const auto &session = peer->curr_keypair;
  return Probe::own_handshake(session.valid, session.initiator, session.keypair_millis);
}

// ESPHome's WiFi retries keep clearing lwIP's DNS servers while the board is on LTE, so set them just before a lookup.
// A backup path is only ever used on LTE.
static void set_dns_servers() {
  ip_addr_t server;
  ipaddr_aton("1.1.1.1", &server);
  dns_setserver(0, &server);
  ipaddr_aton("9.9.9.9", &server);
  dns_setserver(1, &server);
}

void WgWstunnel::setup() {
  // Its error for a failed request prints the whole request, with the Access secret and the secret path in it.
  esp_log_level_set("transport_ws", ESP_LOG_NONE);
  this->queue_ = xQueueCreate(QUEUE_LENGTH, sizeof(Packet *));
  if (this->queue_ == nullptr ||
      xTaskCreate([](void *arg) { static_cast<WgWstunnel *>(arg)->run_(); }, "wg_ws", 8192, this, 5, nullptr) !=
          pdPASS) {
    ESP_LOGE(TAG, "Out of memory; only the direct path will work");
    this->mark_failed();
    return;
  }
  this->publish_path_();
}

void WgWstunnel::dump_config() {
  ESP_LOGCONFIG(TAG,
                "WireGuard over WebSocket:\n"
                "  Path: %s",
                path_name(this->path_));
}

void WgWstunnel::publish_path_() {
  if (this->path_sensor_ != nullptr)
    this->path_sensor_->publish_state(path_name(this->path_));
}

void WgWstunnel::update() {
  const bool was_probing = this->failover_.probing();
  const Uplink link = uplink();
  bool handshake;
  bool can_probe = false;
  if (was_probing) {
    LwIPLock lock;
    struct wireguard_peer *peer = find_peer();
    handshake = peer != nullptr && probe.proven(own_handshake(peer));
    // WireGuard has a valid session, so it would not try again by itself. It still waits 5 s between two attempts.
    if (peer != nullptr && !handshake)
      peer->send_handshake = true;
  } else {
    // A handshake counts only once WireGuard has restarted on this path and, on a backup, while the WebSocket is open.
    handshake = !this->restarting_ && this->wg_->get_latest_handshake() > 0 &&
                (this->path_ == Path::DIRECT || this->connected_);
    LwIPLock lock;
    const struct wireguard_peer *peer = find_peer();
    can_probe = peer != nullptr && Probe::can_start(peer->curr_keypair.valid,
                                                    wireguard_sys_now() - peer->curr_keypair.keypair_millis);
  }
  const Path path = this->failover_.update({millis(), link, handshake, this->wg_->is_peer_up(), can_probe});
  if (!was_probing && this->failover_.probing())
    this->start_probe_();
  if (was_probing && !this->failover_.probing())
    this->stop_probe_(link == Uplink::LTE && path == Path::DIRECT);
  if (path != this->path_)
    this->switch_to_(path);
}

// The endpoint's address can change while the backup is in use, and only a restart would look it up again.
static void on_resolved(const char *name, const ip_addr_t *ip, void *arg) {
  struct wireguard_peer *peer = find_peer();
  if (ip != nullptr && peer != nullptr && probe.active)
    peer->connect_ip = *ip;
}

void WgWstunnel::start_probe_() {
  ESP_LOGI(TAG, "Trying the direct path");
  LwIPLock lock;
  struct wireguard_peer *peer = find_peer();
  probe.start(peer == nullptr ? 0 : own_handshake(peer));
  set_dns_servers();
  const char *endpoint = (this->wg_->*wireguard_ctx()).config->endpoint;
  ip_addr_t ip;
  if (dns_gethostbyname(endpoint, &ip, on_resolved, nullptr) == ERR_OK)
    on_resolved(endpoint, &ip, nullptr);
}

void WgWstunnel::stop_probe_(bool direct) {
  {
    LwIPLock lock;  // once for both, or a packet in between would pull the server back to the WebSocket
    probe.stop();
    if (direct)
      wireguardif_set_output_hook(nullptr, nullptr);
    struct wireguard_peer *peer = find_peer();
    if (peer != nullptr)
      peer->send_handshake = direct;  // once more, in case a late packet from the WebSocket pulled the server back
  }
  if (!direct)
    return;
  // The probe's handshake already moved the session over, so nothing has to restart.
  ESP_LOGW(TAG, "Direct path works, leaving %s", path_name(this->path_));
  this->path_ = Path::DIRECT;
  this->wanted_ = false;
  this->publish_path_();
}

void WgWstunnel::switch_to_(Path path) {
  ESP_LOGW(TAG, "Switching from %s to %s", path_name(this->path_), path_name(path));
  this->path_ = path;
  this->wanted_ = path != Path::DIRECT;
  {
    LwIPLock lock;
    wireguardif_set_output_hook(path == Path::DIRECT ? nullptr : &WgWstunnel::output_, this);
  }
  this->publish_path_();

  // A fresh handshake proves the new path. disable() stops the tunnel on a later loop, so start it again after that.
  this->restarting_ = true;
  this->wg_->disable();
  this->set_timeout("restart", 500, [this]() {
    this->wg_->enable();
    // The first update after a stop only notes that the peer is down, the second starts it. Waiting for WireGuard's own
    // 10 s timer to do both would use up most of the 25 s a probe gets.
    this->wg_->update();
    this->wg_->update();
    this->restarting_ = false;
  });
}

err_t WgWstunnel::output_(struct pbuf *q, void *arg) {
  auto *self = static_cast<WgWstunnel *>(arg);
  if (probe.active) {
    struct wireguard_peer *peer = find_peer();
    const uint32_t latest = peer == nullptr ? 0 : own_handshake(peer);
    if (peer != nullptr && probe.use_udp(pbuf_get_at(q, 0), latest)) {
      // Once proven, ip is the address that answered; connect_ip may have been looked up again since.
      const bool proven = probe.proven(latest);
      auto *device = static_cast<struct wireguard_device *>(find_netif()->state);
      return udp_sendto_if(device->udp_pcb, q, proven ? &peer->ip : &peer->connect_ip,
                           proven ? peer->port : peer->connect_port, device->underlying_netif);
    }
  }
  if (!self->connected_)
    return ERR_CONN;
  if (q->tot_len > MAX_PACKET)
    return ERR_VAL;
  auto *packet = static_cast<Packet *>(malloc(sizeof(Packet) + q->tot_len));
  if (packet == nullptr)
    return ERR_MEM;
  packet->len = pbuf_copy_partial(q, packet->data, q->tot_len, 0);
  if (xQueueSend(self->queue_, &packet, 0) != pdTRUE) {
    free(packet);
    return ERR_MEM;
  }
  return ERR_OK;
}

// On the lwIP thread.
static void inject(void *arg) {
  auto *p = static_cast<struct pbuf *>(arg);
  struct netif *netif = find_netif();
  if (netif != nullptr && probe.accept(pbuf_get_at(p, 0)))
    wireguardif_inject(netif, p);
  else
    pbuf_free(p);
}

void WgWstunnel::on_event_(void *arg, esp_event_base_t base, int32_t id, void *event_data) {
  auto *self = static_cast<WgWstunnel *>(arg);
  switch (id) {
    case WEBSOCKET_EVENT_CONNECTED:
      ESP_LOGI(TAG, "Connected");
      self->connected_ = true;
      break;
    case WEBSOCKET_EVENT_ERROR:
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_FINISH:
      self->connected_ = false;
      self->closed_ = true;
      break;
    case WEBSOCKET_EVENT_DATA: {
      auto *data = static_cast<esp_websocket_event_data_t *>(event_data);
      if (!self->rx_.add(data->payload_len, data->payload_offset, reinterpret_cast<const uint8_t *>(data->data_ptr),
                         data->data_len, data->op_code, data->fin))
        break;
      if (!self->wanted_)
        break;
      struct pbuf *p = pbuf_alloc(PBUF_RAW, data->payload_len, PBUF_RAM);  // PBUF_RAM is one piece, as WireGuard needs
      if (p == nullptr)
        break;
      pbuf_take(p, self->rx_.data, data->payload_len);
      if (tcpip_callback(inject, p) != ERR_OK)
        pbuf_free(p);
      break;
    }
    default:
      break;
  }
}

void WgWstunnel::run_() {
  esp_websocket_client_handle_t client = nullptr;
  uint32_t started = 0;
  bool wanted = false;
  while (true) {
    const bool was_wanted = wanted;
    wanted = this->wanted_;
    const uint32_t age = millis() - started;
    const bool dead = !this->connected_ && age >= (this->closed_ ? RECONNECT_MS : CONNECT_LIMIT_MS);
    if (client != nullptr && (!wanted || dead)) {
      esp_websocket_client_destroy(client);  // waits for the client's own task to end
      client = nullptr;
      this->connected_ = false;
    }
    if (client == nullptr && wanted && (!was_wanted || age >= RECONNECT_MS)) {
      {
        LwIPLock lock;
        set_dns_servers();
      }
      esp_websocket_client_config_t config{};
      config.uri = this->uri_;
      config.subprotocol = this->subprotocol_;
      config.headers = this->headers_;
      config.crt_bundle_attach = esp_crt_bundle_attach;
      config.buffer_size = 2048;
      config.task_stack = 8192;
      config.network_timeout_ms = 10000;
      config.disable_auto_reconnect = true;
      // Pings would cost data; WireGuard's keepalive already keeps the connection open.
      config.ping_interval_sec = 3600;
      config.disable_pingpong_discon = true;
      this->closed_ = false;
      started = millis();
      client = esp_websocket_client_init(&config);
      if (client != nullptr) {
        esp_websocket_register_events(client, WEBSOCKET_EVENT_ANY, &WgWstunnel::on_event_, this);
        if (esp_websocket_client_start(client) != ESP_OK)
          this->closed_ = true;
      }
    }

    Packet *packet;
    if (xQueueReceive(this->queue_, &packet, pdMS_TO_TICKS(200)) == pdTRUE) {
      if (client != nullptr && this->connected_)
        esp_websocket_client_send_bin(client, reinterpret_cast<const char *>(packet->data), packet->len,
                                      pdMS_TO_TICKS(5000));
      free(packet);
    }
  }
}

}  // namespace esphome::wg_wstunnel
