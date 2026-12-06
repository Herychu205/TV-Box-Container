"""task 05 - client that reaches the peer by container name (via /etc/hosts)."""
import socket, sys

host = sys.argv[1]
port = int(sys.argv[2])
s = socket.create_connection((host, port), timeout=5)
s.sendall(b"ping-from-client")
print(s.recv(256).decode())
