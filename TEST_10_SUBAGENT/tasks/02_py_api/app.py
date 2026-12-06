"""task 02 - tiny JSON API on the stdlib, like a FastAPI/Flask health endpoint."""
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import urlparse, parse_qs

class H(BaseHTTPRequestHandler):
    def _send(self, obj, code=200):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        u = urlparse(self.path)
        if u.path == "/health":
            self._send({"ok": True, "service": "t02-api"})
        elif u.path == "/add":
            q = parse_qs(u.query)
            try:
                a = int(q.get("a", ["0"])[0]); b = int(q.get("b", ["0"])[0])
            except ValueError:
                self._send({"error": "bad ints"}, 400); return
            self._send({"sum": a + b})
        else:
            self._send({"error": "not found"}, 404)

    def log_message(self, *a):
        pass

if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
    HTTPServer(("0.0.0.0", port), H).serve_forever()
