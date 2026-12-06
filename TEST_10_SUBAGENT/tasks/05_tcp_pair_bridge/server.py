"""task 05 - TCP service on the bridge network (contains no nameserver lookups)."""
import socket, sys

port = int(sys.argv[1]) if len(sys.argv) > 1 else 9000
s = socket.socket()
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("0.0.0.0", port))
s.listen(4)
print("listening", port, flush=True)
while True:
    c, _ = s.accept()
    data = c.recv(256).decode(errors="replace").strip()
    c.sendall(("echo:" + data).encode())
    c.close()
