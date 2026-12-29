#!/usr/bin/env python3
"""Local echo server for the nt_http native net test (test_http_native_net).

Run:  python tests/tools/http_echo_server.py [port]   (default 8124)
Then: build/tests/<preset>/test_http_native_net

Endpoints: POST /echo (byte-exact echo + request headers reflected into
X-Echo-* response headers), GET /hello, /status404, /slow (5 s stall),
/slowbody (headers then stall), /gzip, /truncated, /empty, /loop,
/r301hello + /hello301 (redirect probes), /drip (one byte every 180 ms),
/latebody (half the body, a 1 s gap, the rest), /gzipdrip (gzip header
dripped before any decoded byte), /stored (PUT keeps a body, GET returns it),
and /peer (a short hold, then the number of the TCP connection it arrived on,
so a test can tell a reused connection from a new one). tests/browser/serve.mjs serves the same /status404, /slow and
/drip and a narrower POST /echo (Content-Type and X-NT-Test reflected); the
rest are native-only.
"""
import gzip
import itertools
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Server(ThreadingHTTPServer):
    # A burst of NT_HTTP_MAX_REQUESTS connects arrives at once; a backlog smaller
    # than the burst answers the rest with RST on Windows
    request_queue_size = 64


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    # Numbers every accepted connection; next() on a count is atomic under the GIL
    _connections = itertools.count(1)
    _stored = b""

    def setup(self):
        super().setup()
        self.connection_number = next(Handler._connections)

    def log_message(self, *args):
        pass

    def _reply(self, status, body, headers=()):
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _redirect(self, status, location):
        # Drain the request body first — an unread body corrupts the reused connection
        n = int(self.headers.get("Content-Length", "0"))
        if n > 0:
            self.rfile.read(n)
        self.send_response(status)
        self.send_header("Location", location)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def _echo(self):
        n = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(n)
        self._reply(
            200,
            body,
            [
                ("Content-Type", "application/octet-stream"),
                ("X-Echo-Content-Type", self.headers.get("Content-Type", "")),
                ("X-Echo-Content-Length", self.headers.get("Content-Length", "")),
                ("X-Echo-X-Nt-Test", self.headers.get("X-NT-Test", "")),
                ("X-Echo-Accept-Encoding", self.headers.get("Accept-Encoding", "")),
            ],
        )

    def do_PUT(self):
        if self.path == "/echo":
            self._echo()
        elif self.path == "/stored":
            Handler._stored = self.rfile.read(int(self.headers.get("Content-Length", "0")))
            self._reply(200, b"")
        elif self.path == "/r301hello":
            self._redirect(301, "/hello301")
        else:
            self._reply(404, b"")

    def do_GET(self):
        if self.path == "/hello":
            self._reply(200, b"hello-neotolis", [("Content-Type", "text/plain"), ("X-NT-Server", "echo")])
        elif self.path == "/stored":
            self._reply(200, Handler._stored)
        elif self.path == "/status404":
            self._reply(404, b"missing")
        elif self.path == "/slow":
            time.sleep(5)
            self._reply(200, b"ok")
        elif self.path == "/peer":
            # Long enough that a burst's requests overlap and each needs its own connection
            time.sleep(0.3)
            self._reply(200, str(self.connection_number).encode())
        elif self.path == "/hello301":
            # Lands here only when a redirected POST correctly became a GET
            self._reply(200, b"hello-neotolis")
        elif self.path == "/gzip":
            body = gzip.compress(b"gzip-payload-neotolis" * 8)
            self._reply(200, body, [("Content-Type", "text/plain"), ("Content-Encoding", "gzip")])
        elif self.path == "/truncated":
            # Content-Length 100, 7 bytes, close: transport truncation must FAIL
            self.send_response(200)
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"partial")
            self.wfile.flush()
            self.close_connection = True
        elif self.path == "/empty":
            self._reply(200, b"")
        elif self.path == "/loop":
            self._redirect(302, "/loop")
        elif self.path == "/slowbody":
            # Headers + partial body, then stall: a timeout here must FAIL with status 200
            self.send_response(200)
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"partial")
            self.wfile.flush()
            time.sleep(5)
        elif self.path == "/drip":
            self.send_response(200)
            self.send_header("Content-Length", "6")
            self.end_headers()
            for byte in b"abcdef":
                self.wfile.write(bytes([byte]))
                self.wfile.flush()
                time.sleep(0.18)
        elif self.path == "/latebody":
            self.send_response(200)
            self.send_header("Content-Length", "6")
            self.end_headers()
            self.wfile.write(b"abc")
            self.wfile.flush()
            time.sleep(1.0)
            self.wfile.write(b"def")
            self.wfile.flush()
        elif self.path == "/gzipdrip":
            body = gzip.compress(b"gzip-payload-neotolis" * 8)
            self.send_response(200)
            self.send_header("Content-Encoding", "gzip")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            for at in range(0, 10, 2):
                self.wfile.write(body[at : at + 2])
                self.wfile.flush()
                time.sleep(0.18)
            self.wfile.write(body[10:])
            self.wfile.flush()
        else:
            self._reply(404, b"")

    def do_POST(self):
        if self.path == "/echo":
            self._echo()
        elif self.path == "/r301hello":
            self._redirect(301, "/hello301")
        else:
            self._reply(404, b"")


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8124
    server = Server(("127.0.0.1", port), Handler)
    # PORT= line first: run_http_net_test.py parses it (port 0 -> OS-assigned)
    print(f"PORT={server.server_address[1]}", flush=True)
    print(f"nt_http echo server: http://127.0.0.1:{server.server_address[1]}/", flush=True)
    server.serve_forever()
