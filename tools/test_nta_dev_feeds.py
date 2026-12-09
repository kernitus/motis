import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from http.client import HTTPResponse
from io import BytesIO, StringIO
from unittest.mock import Mock, patch

import nta_dev_feeds as feeds


class PollComplete(Exception):
    """End the polling loop once the test has observed the fixture requests."""


class FeedTest(unittest.TestCase):
    def test_waits_before_each_request_even_after_failures(self):
        requests = []
        now = 0
        refreshes = iter(range(5))

        def advance_clock(seconds):
            nonlocal now
            if next(refreshes, None) is None:
                raise PollComplete
            now += seconds

        connection = Mock()
        connection.request.side_effect = lambda method, path, headers: requests.append(
            (now, method, path)
        )
        connection.getresponse.side_effect = [
            Mock(status=429),
            Mock(status=200, **{"read.return_value": b"trip updates"}),
            Mock(status=200, **{"read.return_value": b"alerts"}),
            OSError("connection interrupted"),
            Mock(status=200, **{"read.return_value": b"refreshed alerts"}),
        ]
        snapshots = {}
        with (
            patch.object(feeds, "sleep", side_effect=advance_clock),
            patch.object(feeds, "monotonic", side_effect=lambda: now),
            patch.object(feeds, "HTTPSConnection", return_value=connection),
            redirect_stderr(StringIO()),
            redirect_stdout(StringIO()),
            self.assertRaises(PollComplete),
        ):
            feeds.poll("testtoken", snapshots)

        self.assertEqual(
            requests,
            [
                (65, "GET", "/gtfsr/v2/alerts"),
                (130, "GET", "/gtfsr/v2/TripUpdates"),
                (195, "GET", "/gtfsr/v2/alerts"),
                (260, "GET", "/gtfsr/v2/TripUpdates"),
                (325, "GET", "/gtfsr/v2/alerts"),
            ],
        )
        self.assertEqual(
            snapshots,
            {
                "/alerts": (325, b"refreshed alerts"),
                "/TripUpdates": (130, b"trip updates"),
            },
        )

    def test_serves_fresh_bodies_and_rejects_missing_or_expired_feeds(self):
        with (
            patch.object(sys, "stdin", StringIO("testtoken\n")),
            patch.object(feeds, "HTTPServer") as server,
            patch.object(feeds, "Thread") as thread,
        ):
            feeds.main()
        handler = server.call_args.args[1]
        snapshots = thread.call_args.kwargs["args"][1]

        def get(path, now):
            client = Mock()
            client.makefile.return_value = BytesIO(
                f"GET {path} HTTP/1.0\r\n\r\n".encode()
            )
            with (
                patch.object(feeds, "monotonic", return_value=now),
                redirect_stderr(StringIO()),
            ):
                handler(client, ("127.0.0.1", 1), server)
            raw_response = b"".join(
                call.args[0] for call in client.sendall.call_args_list
            )
            response = HTTPResponse(
                Mock(**{"makefile.return_value": BytesIO(raw_response)})
            )
            response.begin()
            return response.status, response.read()

        self.assertEqual(get("/alerts", 10)[0], 503)
        snapshots["/alerts"] = (10, b"alerts")
        self.assertEqual(get("/alerts", 205), (200, b"alerts"))
        self.assertEqual(get("/alerts", 206)[0], 503)
        self.assertEqual(get("/TripUpdates", 206)[0], 503)
        self.assertEqual(get("/unknown", 206)[0], 404)


if __name__ == "__main__":
    unittest.main()
