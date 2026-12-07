#!/usr/bin/env python3
import json
import socket
import sys

HOST = "127.0.0.1"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 6000
PREF = "xpinstall.signatures.required"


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
    size = int(digits[:-1])
    data = b""
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("connection closed mid-packet")
        data += chunk
    return json.loads(data)


def recv_until(sock, predicate, limit=12):
    for _ in range(limit):
        packet = recv(sock)
        print("RECV", json.dumps(packet, ensure_ascii=False), flush=True)
        if predicate(packet):
            return packet
    raise RuntimeError("no matching packet")


sock = socket.create_connection((HOST, PORT), timeout=120)
try:
    print("GREETING", json.dumps(recv(sock), ensure_ascii=False), flush=True)
    send(sock, {"to": "root", "type": "getRoot"})
    root = recv_until(sock, lambda p: "preferenceActor" in p or "error" in p)
    if "error" in root:
        raise RuntimeError(json.dumps(root, ensure_ascii=False))
    actor = root["preferenceActor"]
    print("ACTOR", actor, flush=True)

    send(sock, {"to": actor, "type": "getBoolPref", "value": PREF})
    before = recv_until(sock, lambda p: "value" in p or "error" in p)
    print("BEFORE", json.dumps(before, ensure_ascii=False), flush=True)
    if "error" in before:
        raise RuntimeError(json.dumps(before, ensure_ascii=False))

    send(sock, {"to": actor, "type": "setBoolPref", "name": PREF, "value": False})
    result = recv(sock)
    print("SET_RESULT", json.dumps(result, ensure_ascii=False), flush=True)

    send(sock, {"to": actor, "type": "getBoolPref", "value": PREF})
    after = recv_until(sock, lambda p: "value" in p or "error" in p)
    print("AFTER", json.dumps(after, ensure_ascii=False), flush=True)
finally:
    sock.close()
