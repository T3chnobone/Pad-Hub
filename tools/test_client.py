"""Pad Hub example client: connects, publishes a lobby/scores/menu, prints what the hub sends.

    python test_client.py            # talk to the hub on the default port
    python test_client.py --port N   # another port

Any language that can open a TCP socket to 127.0.0.1 and write one JSON
object per line can do the same; see README.md for every command.
"""
import json
import socket
import sys
import time

port = 27935
if "--port" in sys.argv:
    port = int(sys.argv[sys.argv.index("--port") + 1])

sock = socket.create_connection(("127.0.0.1", port), timeout=5)
f = sock.makefile("rwb")


def send(obj):
    f.write((json.dumps(obj) + "\n").encode("utf-8"))
    f.flush()


def recv():
    line = f.readline()
    if not line:
        raise SystemExit("hub closed the connection")
    return json.loads(line)


send({"cmd": "hello", "app": "Test client"})
welcome = recv()
print("welcome:", welcome)
state = recv()
pads = state["pads"]
print(f"{len(pads)} pad(s):")
for p in pads:
    print(f"  {p['pad']}: {p['type_name']} ({p['name']}) xinput={p['xinput']} led={p['led']} battery={p['battery']}")

# Put the first pad in the lobby as player 1, publish scores and the menu owner.
lobby = []
if pads:
    lobby.append({"pad": pads[0]["pad"], "player": 1, "profile": "Bond", "team": "MI6"})
lobby.append({"xinput": 4, "player": 2, "profile": "Natalya", "team": "Janus"})  # matched only if a pad is in XInput slot 4
send({"cmd": "lobby", "pads": lobby})
send({"cmd": "scores", "mode": "Team Deathmatch", "teams": [{"name": "MI6", "score": 12}, {"name": "Janus", "score": 9}]})
send({"cmd": "menu", "player": 1})
send({"cmd": "set", "key": "test.map", "value": "ge_archives"})
send({"cmd": "ping"})

deadline = time.time() + 2
last = None
while time.time() < deadline:
    msg = recv()
    if msg.get("type") == "pong":
        break
    last = msg
if last:
    print("lobby:", json.dumps(last["lobby"]))
    print("scores:", json.dumps(last["scores"]))
    print("menu:", json.dumps(last["menu"]))
    print("values:", json.dumps(last["values"]))
    print("apps:", json.dumps(last["apps"]))
    for p in last["pads"]:
        print(f"  {p['pad']} lobby={json.dumps(p['lobby'])} menu={p['menu']}")

if "--stay" in sys.argv:
    print("staying connected; Ctrl+C to leave")
    while True:
        print(recv())
sock.close()
