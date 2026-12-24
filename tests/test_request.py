"""The request strings the component compiles in must match what ws_probe.py proved against wstunnel."""
import base64
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).parents[1] / "components" / "wg_wstunnel"))
from request import headers, subprotocol, uri

proto = subprotocol("dev", "192.0.2.10", 51820)
version, bearer = proto.split(", ")
assert version == "v1"
assert bearer.startswith("authorization.bearer.")
head, body, sig = bearer.removeprefix("authorization.bearer.").split(".")
assert "=" not in proto and sig
dec = lambda s: json.loads(base64.urlsafe_b64decode(s + "=" * (-len(s) % 4)))
assert dec(head) == {"typ": "JWT", "alg": "HS256"}
token = dec(body)
assert len(token.pop("id")) == 36
assert token == {"p": {"Udp": {"timeout": None}}, "r": "192.0.2.10", "rp": 51820}
assert subprotocol("dev", "192.0.2.10", 51820) == proto  # stable, so a rebuild is not forced
assert uri("a.example", "abc") == "wss://a.example/abc/events"
assert headers("i", "s") == "CF-Access-Client-Id: i\r\nCF-Access-Client-Secret: s\r\n"
print("request ok")
