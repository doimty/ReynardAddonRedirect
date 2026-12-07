#!/usr/bin/env python3
import json
import socket
import sys

HOST = "127.0.0.1"
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 6000


def send(sock, obj):
    payload = json.dumps(obj, separators=(",", ":")).encode()
    sock.sendall(str(len(payload)).encode() + b":" + payload)


def recv(sock):
    digits = b""
    while not digits.endswith(b":"):
        c = sock.recv(1)
        if not c:
            raise ConnectionError("closed")
        digits += c
    size = int(digits[:-1])
    data = b""
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("closed mid-packet")
        data += chunk
    return json.loads(data)


def call(sock, obj, predicate=None):
    print("SEND", json.dumps(obj), flush=True)
    send(sock, obj)
    for _ in range(12):
        packet = recv(sock)
        print("RECV", json.dumps(packet, ensure_ascii=False), flush=True)
        if predicate is None or predicate(packet):
            return packet
    raise RuntimeError("no response")


sock = socket.create_connection((HOST, PORT), timeout=45)
try:
    print("GREETING", json.dumps(recv(sock)), flush=True)
    call(sock, {"to": "root", "type": "getRoot"}, lambda p: p.get("from") == "root")
    processes = call(sock, {"to": "root", "type": "listProcesses"}, lambda p: "processes" in p or "error" in p)
    if "error" in processes:
        sys.exit(1)
    parent = next((p for p in processes.get("processes", []) if p.get("isParent") or p.get("isProcessRoot") or p.get("id") == 0), None)
    print("PARENT", json.dumps(parent), flush=True)
    if not parent:
        sys.exit("NO_PARENT_PROCESS")
    actor = parent.get("actor")
    target = call(sock, {"to": actor, "type": "getTarget"}, lambda p: "consoleActor" in p.get("process", {}) or "error" in p)
    console = target.get("process", {}).get("consoleActor")
    print("CONSOLE", console, flush=True)
    if not console:
        sys.exit("NO_CONSOLE_ACTOR")
    expression = "JSON.stringify({MOZ_REQUIRE_SIGNING: ChromeUtils.importESModule('resource://gre/modules/AppConstants.sys.mjs').AppConstants.MOZ_REQUIRE_SIGNING, REQUIRE_SIGNING: ChromeUtils.importESModule('resource://gre/modules/addons/AddonSettings.sys.mjs').AddonSettings.REQUIRE_SIGNING})"
    call(sock, {"to": console, "type": "evaluateJSAsync", "text": expression}, lambda p: "result" in p or "error" in p or "exception" in p)
finally:
    sock.close()
