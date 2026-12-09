import sys
import unittest
from contextlib import redirect_stderr, redirect_stdout
from http.client import HTTPResponse
from io import BytesIO, StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import Mock, call, patch

import nta_dev_feeds as feeds


class PollComplete(Exception):
    """End the polling loop once the test has observed the fixture requests."""


class FeedTest(unittest.TestCase):
    def test_waits_before_each_request_even_after_failures(self):
        requests = []
        now = 0
        refreshes = iter(range(7))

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
            Mock(status=200, **{"read.return_value": b"vehicle positions"}),
            OSError("connection interrupted"),
            Mock(status=200, **{"read.return_value": b"refreshed alerts"}),
            Mock(status=200, **{"read.return_value": b"refreshed vehicle positions"}),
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
                (65, "GET", "/gtfsr/v2/Vehicles"),
                (130, "GET", "/gtfsr/v2/TripUpdates"),
                (195, "GET", "/gtfsr/v2/alerts"),
                (260, "GET", "/gtfsr/v2/Vehicles"),
                (325, "GET", "/gtfsr/v2/TripUpdates"),
                (390, "GET", "/gtfsr/v2/alerts"),
                (455, "GET", "/gtfsr/v2/Vehicles"),
            ],
        )
        self.assertEqual(
            snapshots,
            {
                "/alerts": (390, b"refreshed alerts"),
                "/TripUpdates": (130, b"trip updates"),
                "/Vehicles": (455, b"refreshed vehicle positions"),
            },
        )

    def test_capture_fetches_each_feed_once_and_exits_without_a_listener(self):
        response_bodies = {
            "Vehicles.pb": b"vehicle positions",
            "TripUpdates.pb": b"trip updates",
            "alerts.pb": b"alerts",
        }
        connection = Mock()
        connection.getresponse.side_effect = [
            Mock(status=200, **{"read.return_value": body})
            for body in response_bodies.values()
        ]
        with (
            TemporaryDirectory() as capture,
            patch.object(sys, "stdin", StringIO("testtoken\n")),
            patch.object(feeds, "sleep") as wait,
            patch.object(feeds, "HTTPSConnection", return_value=connection),
            patch.object(feeds, "HTTPServer") as server,
            redirect_stdout(StringIO()),
        ):
            path = Path(capture) / "snapshots"
            self.assertEqual(feeds.main(["--capture", str(path)]), 0)
            server.assert_not_called()
            self.assertEqual(wait.call_args_list, [call(65), call(65), call(65)])
            self.assertEqual(connection.request.call_count, 3)
            self.assertEqual(
                {file.name: file.read_bytes() for file in path.iterdir()},
                response_bodies,
            )

    def test_incomplete_capture_exits_with_an_error_and_keeps_saved_files(self):
        connection = Mock()
        connection.getresponse.side_effect = [
            Mock(status=200, **{"read.return_value": b"vehicle positions"}),
            Mock(status=429),
            Mock(status=200, **{"read.return_value": b"alerts"}),
        ]
        with (
            TemporaryDirectory() as capture,
            patch.object(sys, "stdin", StringIO("testtoken\n")),
            patch.object(feeds, "sleep"),
            patch.object(feeds, "HTTPSConnection", return_value=connection),
            redirect_stdout(StringIO()),
            redirect_stderr(StringIO()) as errors,
        ):
            path = Path(capture) / "snapshots"
            self.assertEqual(feeds.main(["--capture", str(path)]), 1)
            self.assertEqual(
                {file.name: file.read_bytes() for file in path.iterdir()},
                {"Vehicles.pb": b"vehicle positions", "alerts.pb": b"alerts"},
            )
            self.assertIn("Saved 2 of 3 NTA feeds.", errors.getvalue())

    def test_serves_fresh_bodies_and_rejects_missing_or_expired_feeds(self):
        with (
            patch.object(sys, "stdin", StringIO("testtoken\n")),
            patch.object(feeds, "HTTPServer") as server,
            patch.object(feeds, "Thread") as thread,
        ):
            feeds.main([])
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
        snapshots["/Vehicles"] = (200, b"vehicle positions")
        self.assertEqual(get("/alerts", 270), (200, b"alerts"))
        self.assertEqual(get("/alerts", 271)[0], 503)
        self.assertEqual(get("/Vehicles", 271), (200, b"vehicle positions"))
        self.assertEqual(get("/TripUpdates", 271)[0], 503)
        self.assertEqual(get("/unknown", 271)[0], 404)


if __name__ == "__main__":
    unittest.main()
