// g++ -std=c++20 -Wall -Werror tests/test_probe.cpp -o /tmp/tp && /tmp/tp
#include "../components/wg_wstunnel/probe.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace esphome::wg_wstunnel;

enum : uint8_t { INITIATION = 1, RESPONSE = 2, COOKIE = 3, DATA = 4 };

int main() {
  // Only a session that outlasts the 25 s, plus the 25 s between keepalives that renew it, can start a probe.
  assert(Probe::can_start(true, 119999) && !Probe::can_start(true, 120000) && !Probe::can_start(true, 165000));
  assert(Probe::can_start(false, 0));  // no session, so nothing to interrupt

  // The server's own handshake can arrive directly although nothing gets out, so it proves nothing.
  assert(Probe::own_handshake(true, true, 5000) == 5000);
  assert(Probe::own_handshake(true, false, 5000) == 0 && Probe::own_handshake(false, true, 5000) == 0);

  Probe p;
  // No probe: everything stays on the WebSocket.
  for (uint8_t type : {INITIATION, RESPONSE, COOKIE, DATA})
    assert(!p.use_udp(type, 1000) && p.accept(type));

  // Probing: only the handshake leaves over UDP, so Home Assistant's traffic does not notice a dead direct path.
  p.start(1000);
  assert(p.use_udp(INITIATION, 1000) && !p.use_udp(DATA, 1000));
  assert(!p.proven(1000));

  // A handshake that arrives over the WebSocket must not make a dead direct path look alive.
  assert(p.accept(DATA) && !p.accept(INITIATION) && !p.accept(RESPONSE) && !p.accept(COOKIE));

  // WireGuard restarted during the probe, so there is no handshake at all.
  assert(!p.proven(0) && !p.use_udp(DATA, 0));

  // A new handshake proves it. The confirming data goes over UDP too, so the server moves over at once.
  assert(p.proven(2000) && p.use_udp(DATA, 2000));

  p.stop();
  assert(!p.proven(2000) && !p.use_udp(INITIATION, 2000) && p.accept(RESPONSE));
  puts("probe ok");
}
