// g++ -std=c++20 -Wall -Werror tests/test_failover.cpp -o /tmp/tf && /tmp/tf
#include "../components/wg_wstunnel/failover.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace esphome::wg_wstunnel;

struct Sim {
  Failover f;
  uint32_t start, t = 0;  // t = ms since start
  Uplink uplink = Uplink::LTE;
  bool up = false, hs = false;
  Path p = Path::DIRECT;
  explicit Sim(uint32_t s) : start(s) { step(); }
  void step() {
    Path before = p;
    p = f.update({start + t, uplink, hs, up});
    if (p != before) hs = up = false;  // a switch restarts WireGuard
  }
  void to(uint32_t ms) {
    while (t < ms) { t += 1000; step(); }
  }
  void run(uint32_t ms) { to(t + ms); }
};

static void cycle(uint32_t s) {
  Sim m(s);
  m.to(179000); assert(m.p == Path::DIRECT);
  m.to(180000); assert(m.p == Path::WEBSOCKET);
  m.to(299000); assert(m.p == Path::WEBSOCKET);
  m.to(300000); assert(m.p == Path::DIRECT && !m.f.probing());
  m.to(479000); assert(m.p == Path::DIRECT);  // a fresh 180 s, so attempts stay limited
  m.to(480000); assert(m.p == Path::WEBSOCKET);
}

// peer_up only turns false 180 s after the last handshake, so a tunnel that has worked gets a short grace on top.
static void working_direct_fails(uint32_t s) {
  Sim m(s);
  m.to(10000); m.up = m.hs = true;
  m.to(600000); m.up = false;
  m.run(59000); assert(m.p == Path::DIRECT);
  m.run(1000); assert(m.p == Path::WEBSOCKET);
}

static void probe(uint32_t s, bool direct_works) {
  Sim m(s);
  m.to(180000); assert(m.p == Path::WEBSOCKET);
  m.up = m.hs = true;
  m.run(1799000); assert(m.p == Path::WEBSOCKET);
  m.run(1000); assert(m.p == Path::DIRECT && m.f.probing());
  if (direct_works) {
    m.run(5000); m.up = m.hs = true;
    m.run(1000); assert(m.p == Path::DIRECT && !m.f.probing());
    m.run(3600000); assert(m.p == Path::DIRECT);
  } else {
    m.run(24000); assert(m.p == Path::DIRECT && m.f.probing());
    m.run(1000); assert(m.p == Path::WEBSOCKET && !m.f.probing());
    m.up = m.hs = true;
    m.run(1799000); assert(m.p == Path::WEBSOCKET);  // the 30 min starts again
    m.run(1000); assert(m.p == Path::DIRECT);
  }
}

// peer_up can still read true from the old session right after a switch; only a new handshake proves the path.
static void stale_peer_up_is_not_success() {
  Failover f;
  uint32_t t = 0;
  f.update({t, Uplink::LTE, false, false});
  assert(f.update({t += 180000, Uplink::LTE, false, false}) == Path::WEBSOCKET);
  f.update({t += 1000, Uplink::LTE, true, true});
  assert(f.update({t += 1800000, Uplink::LTE, true, true}) == Path::DIRECT);
  assert(f.update({t += 1000, Uplink::LTE, false, true}) == Path::DIRECT && f.probing());
  assert(f.update({t += 24000, Uplink::LTE, false, true}) == Path::WEBSOCKET);
}

static void drop_on_backup(uint32_t s) {
  Sim m(s);
  m.to(180000); m.up = m.hs = true;
  m.to(600000); m.up = false;
  m.run(30000); m.up = true; m.run(1000);  // a short drop that recovers does not count
  assert(m.p == Path::WEBSOCKET);
  m.up = false;
  m.run(119000); assert(m.p == Path::WEBSOCKET);
  m.run(1000); assert(m.p == Path::DIRECT);
}

// LTE drops while WiFi is down leave the board with no uplink. That says nothing about either path: hold everything.
static void lost_lte_holds(uint32_t s) {
  Sim m(s);
  for (int i = 0; i < 3; i++) {  // drops every minute must not restart the 180 s
    m.run(i < 2 ? 60000 : 59000);
    assert(m.p == Path::DIRECT);
    m.uplink = Uplink::NONE; m.run(300000); m.uplink = Uplink::LTE;
    assert(m.p == Path::DIRECT);
  }
  m.run(1000); assert(m.p == Path::WEBSOCKET);
  m.up = m.hs = true; m.run(60000);
  m.uplink = Uplink::NONE; m.up = false; m.run(600000);
  assert(m.p == Path::WEBSOCKET);  // a drop does not cost a working backup its place
  m.uplink = Uplink::LTE; m.run(119000); assert(m.p == Path::WEBSOCKET);
  m.up = true; m.run(1000); assert(m.p == Path::WEBSOCKET);
}

static void lost_lte_holds_a_probe(uint32_t s) {
  Sim m(s);
  m.to(180000); m.up = m.hs = true; m.run(1800000);
  assert(m.f.probing());
  m.run(20000); m.uplink = Uplink::NONE; m.run(60000);
  assert(m.p == Path::DIRECT && m.f.probing());
  m.uplink = Uplink::LTE; m.run(4000); assert(m.f.probing());
  m.run(1000); assert(m.p == Path::WEBSOCKET);
}

static void wifi_wins(uint32_t s) {
  for (uint32_t at : {180000u, 300000u}) {
    Sim m(s);
    m.to(at); m.uplink = Uplink::OTHER; m.run(1000);
    assert(m.p == Path::DIRECT && !m.f.probing());
    m.run(900000); assert(m.p == Path::DIRECT);
    m.uplink = Uplink::LTE;
    m.run(179000); assert(m.p == Path::DIRECT);
    m.run(1000); assert(m.p == Path::WEBSOCKET);
  }
}

static void healthy_direct_stays() {
  Sim m(0);
  m.up = m.hs = true;
  m.to(7200000); assert(m.p == Path::DIRECT && !m.f.probing());
}

int main() {
  for (uint32_t s : {0u, 0xFFFFFFFFu - 200000u, 0xFFFFFFFFu - 1900000u}) {  // the last two cross the 32-bit wrap
    cycle(s); working_direct_fails(s); probe(s, true); probe(s, false); drop_on_backup(s);
    lost_lte_holds(s); lost_lte_holds_a_probe(s); wifi_wins(s);
  }
  stale_peer_up_is_not_success();
  healthy_direct_stays();
  puts("failover ok");
}
