# esphome-wstunnel

An ESPHome external component that gives WireGuard a backup path over LTE. When direct UDP to your WireGuard server stops
working, it carries the same WireGuard packets inside a WebSocket (TCP 443), through a Cloudflare Tunnel, to a
[wstunnel](https://github.com/erebe/wstunnel) server at home.

```
normal:  ESP32 ── LTE ── UDP ─────────────────────────────────────► WireGuard server
backup:  ESP32 ── LTE ── wss ──► Cloudflare ──► cloudflared ──► wstunnel ──► WireGuard server
```

WireGuard still encrypts everything end to end. Cloudflare and wstunnel only see WireGuard packets.

## Status

Early. It runs on one board, a LilyGo ESP32-S3 with a SIM7670G modem, on ESPHome 2026.12.2 with ESP-IDF.

- Tested on that board over LTE: switching to the backup when the direct port is wrong, and returning to direct UDP.
- Not tested: a network that really blocks UDP, other boards, other modems.
- `example.yaml` compiles on ESPHome 2026.12.3, but that exact file has not been run on hardware.

## What it needs

- An ESP32 using ESPHome's `modem` and `wireguard` components. The backup is only used while the modem is the default
  route. On WiFi or Ethernet the component stays on the direct path.
- ESPHome 2026.12.3 or newer for the setup in [example.yaml](example.yaml).
- A patched WireGuard library, set under `esp32: framework: components:` as in the example. Since 2026.12.3, ESPHome ignores a
  replacement set under `esphome: libraries:` on ESP32. The changes are proposed upstream:
  [#21](https://github.com/esphome-libs/wireguard/pull/21),
  [#23](https://github.com/esphome-libs/wireguard/pull/23),
  [#24](https://github.com/esphome-libs/wireguard/pull/24) and
  [#25](https://github.com/esphome-libs/wireguard/pull/25). It does not build without the functions from #24.
- A Cloudflare Tunnel, with a Cloudflare Access service token on the hostname.
- wstunnel, on a machine that `cloudflared` and the WireGuard server can both reach.

## Server setup

1. Copy `server/` to the wstunnel machine. Put your copy of `restrictions.yaml.example` at `config/restrictions.yaml`, with a
   long random path in place of `SECRET` and your WireGuard server's address and port. Letters, digits, `.`, `_` and `-` only.
2. Set `LISTEN` in `.env` and start it with `docker compose up -d`.
3. Add a public hostname to your Cloudflare Tunnel that points to `http://<LISTEN>:8080`.
4. Protect that hostname with a Cloudflare Access application that has a Service Auth policy for one service token.

wstunnel does not check the token the client sends it. The Access policy, the secret path and `restrictions.yaml` are what
keep others out, so set up all three.

## Options

| Option | Meaning |
|---|---|
| `host` | The Cloudflare hostname |
| `path_prefix` | The secret path from `restrictions.yaml` |
| `access_client_id`, `access_client_secret` | The Access service token |
| `target_host`, `target_port` | The WireGuard server's IPv4 address and port, as wstunnel reaches it |
| `path` | Optional text sensor: `Direct` or `Cloudflare` |

## When it switches

The times are constants in [failover.h](components/wg_wstunnel/failover.h).

- To the backup: 3 minutes on LTE without a handshake, or, for a tunnel that was working, 1 minute after WireGuard reports the
  peer down (that is about 3 minutes after the last handshake).
- Back to direct: every 30 minutes it spends 25 seconds trying a handshake over direct UDP, and moves over if one succeeds.
  Everything else keeps using the backup meanwhile, so connections inside the tunnel stay open either way.
- If the backup gets no handshake for 2 minutes, it goes back to trying direct.
- WiFi or Ethernet: direct at once. If it lasts less than 5 minutes, LTE carries on where it was, backup included; after that
  it starts from scratch.

## Good to know

- Before each backup connection it sets the DNS servers to 1.1.1.1 and 9.9.9.9.
- It turns off the `transport_ws` log tag, because that tag's error message prints the whole request, secrets included.
- The secrets are stored in the firmware in plain text, like other ESPHome secrets.
- If you set `reboot_timeout` on `wireguard`, `api` or `modem`, leave enough time for the switch.

## Tests

```sh
g++ -std=c++20 -Wall -Werror tests/test_failover.cpp -o /tmp/tf && /tmp/tf
g++ -std=c++20 -Wall -Werror tests/test_probe.cpp -o /tmp/tp && /tmp/tp
g++ -std=c++20 -Wall -Werror tests/test_frame.cpp -o /tmp/tr && /tmp/tr
python3 tests/test_request.py
```

`tests/ws_probe.py` is a small wstunnel client. Use it against a UDP echo server to check your server setup.
