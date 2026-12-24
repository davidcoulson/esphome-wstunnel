"""The fixed strings of the WebSocket request that opens a wstunnel UDP tunnel. No ESPHome imports, so tests can use it."""

import base64
import json
import uuid


def _b64(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def subprotocol(device: str, host: str, port: int) -> str:
    body = {
        "id": str(uuid.uuid5(uuid.NAMESPACE_DNS, device)),
        "p": {"Udp": {"timeout": None}},
        "r": host,
        "rp": port,
    }
    # wstunnel does not check the signature; its secret path and Cloudflare Access guard the tunnel.
    token = ".".join(
        (
            _b64(b'{"typ":"JWT","alg":"HS256"}'),
            _b64(json.dumps(body, separators=(",", ":")).encode()),
            _b64(b"x"),
        )
    )
    return f"v1, authorization.bearer.{token}"


def uri(host: str, path_prefix: str) -> str:
    return f"wss://{host}/{path_prefix}/events"


def headers(client_id: str, client_secret: str) -> str:
    return f"CF-Access-Client-Id: {client_id}\r\nCF-Access-Client-Secret: {client_secret}\r\n"
