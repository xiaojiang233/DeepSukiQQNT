#!/usr/bin/env python3
"""Serve fixed qsign HTTP fixtures for local client tests."""

import argparse
import json
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, HTTPServer
from string import hexdigits


MAX_REQUEST_BYTES = 64 * 1024
FIXTURE_RESPONSE = {
    "fixture": "mock-sign",
    "value": {"sign": "0102", "token": "", "extra": "0304"},
}


class MockSignHandler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:
        if self.path != "/sign":
            self.send_json(HTTPStatus.NOT_FOUND, {"error": "unknown fixture route"})
            return

        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid Content-Length"})
            return
        if not 0 < length <= MAX_REQUEST_BYTES:
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid fixture body size"})
            return

        try:
            request = json.loads(self.rfile.read(length))
        except (ValueError, RecursionError):
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "invalid fixture JSON"})
            return

        if not isinstance(request, dict) or request.get("uin", "0") != "0":
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "fixture requires UIN=0"})
            return

        cmd = request.get("cmd")
        seq = request.get("seq")
        src = request.get("src")
        if not isinstance(cmd, str) or not cmd or type(seq) is not int:
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "expected cmd and integer seq"})
            return
        if not isinstance(src, str) or len(src) % 2 or any(char not in hexdigits for char in src):
            self.send_json(HTTPStatus.BAD_REQUEST, {"error": "expected hex src"})
            return

        self.send_json(HTTPStatus.OK, FIXTURE_RESPONSE)

    def send_json(self, status: HTTPStatus, payload: dict) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, format: str, *args: object) -> None:
        # Fixture inputs and outputs stay off stdout and stderr.
        pass


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--port", type=int, default=8765,
        help="loopback port (default: 8765; 0 selects a free port)",
    )
    args = parser.parse_args()
    if not 0 <= args.port <= 65535:
        parser.error("--port must be between 0 and 65535")

    with HTTPServer(("127.0.0.1", args.port), MockSignHandler) as server:
        print(f"Mock sign fixture: http://127.0.0.1:{server.server_port}/sign", flush=True)
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
