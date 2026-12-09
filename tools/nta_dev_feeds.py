"""Serve or capture Irish real-time feeds using one dedicated NTA token."""

import sys
from argparse import ArgumentParser
from http.client import HTTPException, HTTPSConnection
from http.server import BaseHTTPRequestHandler, HTTPServer
from itertools import cycle
from pathlib import Path
from threading import Thread
from time import monotonic, sleep

INTERVAL = 65
FEEDS = ("/Vehicles", "/TripUpdates", "/alerts")
MAX_SNAPSHOT_AGE = (len(FEEDS) + 1) * INTERVAL


def fetch_feeds(token, paths):
    for path in paths:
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
        except (HTTPException, OSError) as exc:
            print(f"{path}: {exc}", file=sys.stderr, flush=True)
            continue
        finally:
            connection.close()
        print(f"{path}: received {len(body)} bytes", flush=True)
        yield path, body


def poll(token, snapshots):
    for path, body in fetch_feeds(token, cycle(FEEDS)):
        snapshots[path] = (monotonic(), body)


def capture(token, directory):
    saved = 0
    try:
        directory.mkdir(parents=True)
        for path, body in fetch_feeds(token, FEEDS):
            # The completed filename lets a local replay detect arrival.
            destination = directory / f"{path[1:]}.pb"
            partial = destination.with_suffix(".tmp")
            partial.write_bytes(body)
            partial.replace(destination)
            saved += 1
    except OSError as exc:
        print(f"Could not save NTA capture: {exc}", file=sys.stderr)
        return 1
    if saved != len(FEEDS):
        print(f"Saved {saved} of {len(FEEDS)} NTA feeds.", file=sys.stderr)
        return 1
    return 0


def main(argv=None):
    parser = ArgumentParser(description=__doc__)
    parser.add_argument(
        "--capture",
        type=Path,
        metavar="DIRECTORY",
        help="request each feed once and save the original protobufs in a new directory",
    )
    args = parser.parse_args(argv)
    token = sys.stdin.readline().strip()
    if not token or not token.isascii() or not token.isalnum():
        sys.exit("Pass one NTA subscription token on standard input.")
    if args.capture:
        return capture(token, args.capture)
    snapshots = {}

    class FeedHandler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path not in FEEDS:
                self.send_error(404)
                return
            snapshot = snapshots.get(self.path)
            if snapshot is None or monotonic() - snapshot[0] > MAX_SNAPSHOT_AGE:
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
    sys.exit(main())
