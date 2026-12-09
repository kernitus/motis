"""Serve both Irish real-time feeds on localhost using one dedicated NTA token."""

import sys
from http.client import HTTPException, HTTPSConnection
from http.server import BaseHTTPRequestHandler, HTTPServer
from threading import Thread
from time import monotonic, sleep

INTERVAL = 65
FEEDS = ("/alerts", "/TripUpdates")


def poll(token, snapshots):
    while True:
        for path in FEEDS:
            # Waiting before the first fetch also respects the limit after a restart.
            sleep(INTERVAL)
            connection = HTTPSConnection("api.nationaltransport.ie", timeout=30)
            try:
                connection.request("GET", "/gtfsr/v2" + path, headers={"x-api-key": token})
                response = connection.getresponse()
                if response.status != 200:
                    raise HTTPException(f"HTTP {response.status}")
                body = response.read()
                if not body:
                    raise HTTPException("empty feed")
                snapshots[path] = (monotonic(), body)
                print(f"{path}: received {len(body)} bytes", flush=True)
            except (HTTPException, OSError) as exc:
                print(f"{path}: {exc}", file=sys.stderr, flush=True)
            finally:
                connection.close()


def main():
    token = sys.stdin.readline().strip()
    if not token or not token.isascii() or not token.isalnum():
        sys.exit("Pass one NTA subscription token on standard input.")
    snapshots = {}

    class FeedHandler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path not in FEEDS:
                self.send_error(404)
                return
            snapshot = snapshots.get(self.path)
            if snapshot is None or monotonic() - snapshot[0] > 3 * INTERVAL:
                self.send_error(503, "Waiting for a fresh NTA feed")
                return
            body = snapshot[1]
            self.send_response(200)
            self.send_header("Content-Type", "application/x-protobuf")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with HTTPServer(("127.0.0.1", 18766), FeedHandler) as server:
        Thread(target=poll, args=(token, snapshots), daemon=True).start()
        server.serve_forever()


if __name__ == "__main__":
    main()
