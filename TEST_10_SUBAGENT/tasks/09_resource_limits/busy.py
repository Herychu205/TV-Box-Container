"""task 09 - a service that must survive a tight cgroup budget."""
import http.server, socketserver, sys

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"ok")
    def log_message(self, *a):
        pass

port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
with socketserver.TCPServer(("0.0.0.0", port), H) as s:
    s.serve_forever()
