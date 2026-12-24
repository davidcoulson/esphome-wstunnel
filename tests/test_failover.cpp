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
    const Path before = p;
    const bool was_probing = f.probing();
    p = f.update({start + t, uplink, hs, up});
    if (was_probing && uplink == Uplink::LTE && p == Path::DIRECT) return;  // proven: carries on without a restart
    if (p != before) hs = up = false;  // any other switch restarts WireGuard
    else if (f.probing() != was_probing) hs = was_probing && up;  // hs is about the direct path during a probe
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
  m.run(1000); assert(m.p == Path::WEBSOCKET && m.f.probing());
  if (direct_works) {
    m.run(5000); assert(m.p == Path::WEBSOCKET); m.hs = true;
    m.run(1000); assert(m.p == Path::DIRECT && !m.f.probing());
    m.run(3600000); assert(m.p == Path::DIRECT);
  } else {
    m.run(24000); assert(m.p == Path::WEBSOCKET && m.f.probing());
    m.run(1000); assert(m.p == Path::WEBSOCKET && !m.f.probing());
    // The backup's session was never touched, so it needs no new handshake. The 30 min starts again.
    m.run(1799000); assert(m.p == Path::WEBSOCKET && !m.f.probing());
    m.run(1000); assert(m.p == Path::WEBSOCKET && m.f.probing());
  }
}

// peer_up can still read true from the old session right after a switch; only a new handshake proves the path.
static void stale_peer_up_is_not_success() {
  Failover f;
  uint32_t t = 0;
  f.update({t, Uplink::LTE, false, false});
  assert(f.update({t += 180000, Uplink::LTE, false, false}) == Path::WEBSOCKET);
  f.update({t += 1000, Uplink::LTE, true, true});
  assert(f.update({t += 1800000, Uplink::LTE, true, true, false}) == Path::WEBSOCKET && !f.probing());  // waits
  assert(f.update({t += 1000, Uplink::LTE, true, true, true}) == Path::WEBSOCKET && f.probing());
  assert(f.update({t += 1000, Uplink::LTE, false, true}) == Path::WEBSOCKET && f.probing());
  assert(f.update({t += 24000, Uplink::LTE, false, true}) == Path::WEBSOCKET && !f.probing());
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

static void lost_lte_ends_a_probe(uint32_t s) {
  Sim m(s);
  m.to(180000); m.up = m.hs = true; m.run(1800000);
  assert(m.f.probing());
  // The session keeps ageing without LTE, and only the backup can renew it if direct is dead.
  m.run(10000); m.uplink = Uplink::NONE; m.run(1000);
  assert(m.p == Path::WEBSOCKET && !m.f.probing());
  m.run(60000); m.uplink = Uplink::LTE;
  m.run(1799000); assert(m.p == Path::WEBSOCKET && !m.f.probing());  // the 30 min starts again
  m.run(1000); assert(m.f.probing());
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

// WiFi that keeps coming back for a moment must not keep restarting the 180 s, or the backup is never used.
static void short_wifi_keeps_the_clock(uint32_t s) {
  Sim m(s);
  m.run(100000);
  m.uplink = Uplink::OTHER; m.run(20000); assert(m.p == Path::DIRECT);
  m.uplink = Uplink::LTE;
  m.run(79000); assert(m.p == Path::DIRECT);
  m.run(1000); assert(m.p == Path::WEBSOCKET);
}

static void short_wifi_returns_to_backup(uint32_t s) {
  for (bool probing : {false, true}) {
    Sim m(s);
    m.to(180000); m.up = m.hs = true;
    m.run(probing ? 1805000 : 60000); assert(m.f.probing() == probing);
    m.uplink = Uplink::OTHER; m.run(1000); assert(m.p == Path::DIRECT && !m.f.probing());
    m.run(200000);
    m.uplink = Uplink::NONE; m.run(10000); assert(m.p == Path::DIRECT);  // WiFi gone, LTE not yet the route
    m.uplink = Uplink::LTE; m.run(1000); assert(m.p == Path::WEBSOCKET);
    m.run(100000); assert(m.p == Path::WEBSOCKET);  // time to reconnect
  }
}

// WiFi restarts WireGuard, so direct that worked on LTE gets the full 180 s again, not the 60 s for a lost tunnel.
static void short_wifi_after_working_direct(uint32_t s) {
  Sim m(s);
  m.to(10000); m.up = m.hs = true; m.run(60000);
  m.uplink = Uplink::OTHER; m.run(20000);
  m.uplink = Uplink::LTE; m.up = m.hs = false;
  m.run(170000); assert(m.p == Path::DIRECT);
}

// The first check back on LTE can still see the handshake made over WiFi. It says nothing about LTE.
static void wifi_handshake_does_not_count_on_lte(uint32_t s) {
  Sim m(s);
  m.to(180000); m.run(110000);  // the backup has failed for 110 of its 120 s
  m.uplink = Uplink::OTHER; m.run(1000); m.up = m.hs = true; m.run(19000);
  m.uplink = Uplink::LTE; m.run(9000); assert(m.p == Path::WEBSOCKET);
  m.run(2000); assert(m.p == Path::DIRECT);
}

static void short_wifi_sessions_do_not_add_up(uint32_t s) {
  Sim m(s);
  m.to(180000); m.up = m.hs = true; m.run(60000);
  m.uplink = Uplink::OTHER; m.run(200000);
  m.uplink = Uplink::NONE; m.run(3600000);
  m.uplink = Uplink::OTHER; m.run(110000);
  m.uplink = Uplink::LTE; m.run(1000); assert(m.p == Path::WEBSOCKET);
}

static void long_outage_does_not_use_up_the_retry(uint32_t s) {
  Sim m(s);
  m.to(180000); m.up = m.hs = true; m.run(60000);
  m.uplink = Uplink::NONE; m.run(3600000);
  m.uplink = Uplink::LTE; m.run(10000);
  assert(m.p == Path::WEBSOCKET && !m.f.probing());
}

static void healthy_direct_stays() {
  Sim m(0);
  m.up = m.hs = true;
  m.to(7200000); assert(m.p == Path::DIRECT && !m.f.probing());
}

int main() {
  for (uint32_t s : {0u, 0xFFFFFFFFu - 200000u, 0xFFFFFFFFu - 1900000u}) {  // the last two cross the 32-bit wrap
    cycle(s); working_direct_fails(s); probe(s, true); probe(s, false); drop_on_backup(s);
    lost_lte_holds(s); lost_lte_ends_a_probe(s); wifi_wins(s);
    short_wifi_keeps_the_clock(s); short_wifi_returns_to_backup(s); short_wifi_after_working_direct(s);
    long_outage_does_not_use_up_the_retry(s); wifi_handshake_does_not_count_on_lte(s);
    short_wifi_sessions_do_not_add_up(s);
  }
  stale_peer_up_is_not_success();
  healthy_direct_stays();
  puts("failover ok");
}
