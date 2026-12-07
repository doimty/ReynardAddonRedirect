#!/usr/bin/env python3
import json
import socket
import sys
import time

HOST = "127.0.0.1"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 6000
PREF = "xpinstall.signatures.required"
MAX_PACKET = 16 * 1024 * 1024


def send(sock, obj):
    payload = json.dumps(obj, separators=(",", ":")).encode()
    sock.sendall(str(len(payload)).encode("ascii") + b":" + payload)


def recv(sock):
    digits = b""
    while not digits.endswith(b":"):
        chunk = sock.recv(1)
        if not chunk:
            raise ConnectionError("connection closed by Reynard")
        digits += chunk
        if len(digits) > 12:
            raise ValueError("invalid packet length")
    size = int(digits[:-1])
    if size < 0 or size > MAX_PACKET:
        raise ValueError("packet too large: %d" % size)
    data = b""
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("connection closed mid-packet")
        data += chunk
    return json.loads(data)


def recv_until(sock, predicate, limit=12):
    packets = []
    for _ in range(limit):
        packet = recv(sock)
        packets.append(packet)
        print("RECV", json.dumps(packet, ensure_ascii=False), flush=True)
        if predicate(packet):
            return packet, packets
    raise RuntimeError("no matching packet")


sock = None
for attempt in range(30):
    try:
        sock = socket.create_connection((HOST, PORT), timeout=120)
        break
    except OSError as exc:
        print("WAIT", attempt, exc, flush=True)
        time.sleep(2)
if sock is None:
    sys.exit("PORT_UNREACHABLE")

try:
    print("CONNECTED", flush=True)
    greeting = recv(sock)
    print("GREETING", json.dumps(greeting, ensure_ascii=False), flush=True)

    send(sock, {"to": "root", "type": "getRoot"})
    root, _ = recv_until(
        sock,
        lambda p: "preferenceActor" in p or "error" in p or p.get("from") == "root",
    )
    if "error" in root:
        sys.exit("GETROOT_ERROR " + json.dumps(root, ensure_ascii=False))
    pref_actor = root.get("preferenceActor")
    print("PREFERENCE_ACTOR", pref_actor, flush=True)
    if not pref_actor:
        sys.exit("NO_PREFERENCE_ACTOR")

    send(sock, {"to": pref_actor, "type": "getBoolPref", "name": PREF})
    by_name, _ = recv_until(
        sock,
        lambda p: "value" in p or "error" in p,
    )
    print("GET_BY_NAME", json.dumps(by_name, ensure_ascii=False), flush=True)

    if "error" in by_name:
        send(sock, {"to": pref_actor, "type": "getBoolPref", "value": PREF})
        by_value, _ = recv_until(
            sock,
            lambda p: "value" in p or "error" in p,
        )
        print("GET_BY_VALUE", json.dumps(by_value, ensure_ascii=False), flush=True)
finally:
    try:
        sock.close()
    except Exception:
        pass
