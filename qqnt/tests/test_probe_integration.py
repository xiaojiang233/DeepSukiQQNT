"""Loopback-only integration checks for the probe's network and shutdown paths."""

import json
import socket
import subprocess
import sys
import threading
import unittest


PROBE = sys.argv.pop(1)


def recv_until(conn, delimiter, limit=65536):
    data = bytearray()
    while delimiter not in data:
        chunk = conn.recv(4096)
        if not chunk:
            raise AssertionError("connection closed before complete request")
        data.extend(chunk)
        if len(data) > limit:
            raise AssertionError("request exceeded fixture limit")
    return bytes(data)


def recv_exact(conn, size):
    data = bytearray()
    while len(data) < size:
        chunk = conn.recv(size - len(data))
        if not chunk:
            raise AssertionError("connection closed before complete frame")
        data.extend(chunk)
    return bytes(data)


def recv_frame(conn):
    prefix = recv_exact(conn, 4)
    size = int.from_bytes(prefix, "big")
    if size < 4 or size > 1024 * 1024:
        raise AssertionError("invalid frame size")
    return prefix + recv_exact(conn, size - 4)


class LoopbackServer:
    def __init__(self, handler):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.socket.bind(("127.0.0.1", 0))
        self.socket.listen(1)
        self.socket.settimeout(8)
        self.port = self.socket.getsockname()[1]
        self.handler = handler
        self.error = None
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        try:
            with self.socket.accept()[0] as conn:
                conn.settimeout(8)
                self.handler(conn)
        except Exception as error:  # surfaced in the test thread
            self.error = error
        finally:
            self.socket.close()

    def finish(self):
        self.thread.join(10)
        if self.thread.is_alive():
            raise AssertionError("loopback fixture did not finish")
        if self.error is not None:
            raise self.error


def connect_request(conn):
    request = recv_until(conn, b"\r\n\r\n")
    if not request.startswith(b"CONNECT msf.invalid:8080 HTTP/1.1\r\n"):
        raise AssertionError("proxy did not receive the expected CONNECT authority")


def start_probe(proxy, *args):
    return subprocess.run(
        [PROBE, "--host", "msf.invalid", "--port", "8080", "--proxy",
         f"127.0.0.1:{proxy.port}", "--wait", "1", *args],
        text=True, capture_output=True, timeout=12,
    )


class ProbeIntegrationTests(unittest.TestCase):
    def test_direct_connection_resolves_localhost(self):
        def server_handler(conn):
            recv_frame(conn)
            conn.sendall(b"\x00\x00\x00\x08abcd")

        server = LoopbackServer(server_handler)
        result = subprocess.run(
            [PROBE, "--direct", "--host", "localhost", "--port", str(server.port),
             "--heartbeat-only", "--wait", "1"],
            text=True, capture_output=True, timeout=12,
        )
        server.finish()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("msf link ready", result.stdout)
        self.assertIn("frame 8B (not decodable", result.stdout)

    def test_connection_failure_reports_endpoint_and_routing_hint(self):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as reserved:
            reserved.bind(("127.0.0.1", 0))
            port = reserved.getsockname()[1]
            result = subprocess.run(
                [PROBE, "--direct", "--host", "127.0.0.1", "--port", str(port),
                 "--heartbeat-only", "--wait", "1"],
                text=True, capture_output=True, timeout=12,
            )
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(f"connect failed to 127.0.0.1:{port}", result.stdout)
        self.assertIn("check proxy routing and firewall", result.stdout)

    def test_proxy_hostname_is_resolved_before_connect(self):
        def proxy_handler(conn):
            connect_request(conn)
            conn.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            recv_frame(conn)
            conn.sendall(b"\x00\x00\x00\x08abcd")

        proxy = LoopbackServer(proxy_handler)
        result = subprocess.run(
            [PROBE, "--host", "msf.invalid", "--port", "8080", "--proxy",
             f"localhost:{proxy.port}", "--heartbeat-only", "--wait", "1"],
            text=True, capture_output=True, timeout=12,
        )
        proxy.finish()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("msf link ready", result.stdout)

    def test_connects_to_proxy_and_handles_fragmented_response(self):
        def proxy_handler(conn):
            connect_request(conn)
            conn.sendall(b"HTTP/1.1 20")
            conn.sendall(b"0 Connection established\r\n\r\n")
            recv_frame(conn)
            conn.sendall(b"\x00\x00\x00\x08abcd")

        proxy = LoopbackServer(proxy_handler)
        result = start_probe(proxy, "--heartbeat-only")
        proxy.finish()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("msf link ready", result.stdout)
        self.assertIn("frame 8B (not decodable", result.stdout)
        self.assertIn("[probe] done", result.stdout)

    def test_rejects_non_200_proxy_status_and_exits_cleanly(self):
        def proxy_handler(conn):
            connect_request(conn)
            conn.sendall(b"HTTP/1.1 2000 Invalid\r\n\r\n")

        proxy = LoopbackServer(proxy_handler)
        result = start_probe(proxy, "--heartbeat-only")
        proxy.finish()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("proxy CONNECT rejected", result.stdout)

    def test_pending_sign_request_can_be_cancelled_on_timeout(self):
        def proxy_handler(conn):
            connect_request(conn)
            conn.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            while conn.recv(4096):
                pass

        def sign_handler(conn):
            request = recv_until(conn, b"\r\n\r\n")
            if not request.startswith(b"POST /sign HTTP/1.1\r\n"):
                raise AssertionError("unexpected signing request")
            # Deliberately never reply. The probe must close the connection.
            while conn.recv(4096):
                pass

        proxy = LoopbackServer(proxy_handler)
        sign = LoopbackServer(sign_handler)
        result = start_probe(proxy, "--qr-only", "--sign-wait", "1", "--sign-url",
                             f"http://127.0.0.1:{sign.port}/sign")
        proxy.finish()
        sign.finish()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("qsign timeout", result.stderr)

    def test_completed_sign_request_and_invalid_reply_exit_cleanly(self):
        def proxy_handler(conn):
            connect_request(conn)
            conn.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            recv_frame(conn)
            conn.sendall(b"\x00\x00\x00\x08abcd")
            while conn.recv(4096):
                pass

        def sign_handler(conn):
            recv_until(conn, b"\r\n\r\n")
            body = json.dumps({"value": {"extra": "5a"}}).encode()
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: " +
                         str(len(body)).encode() + b"\r\n\r\n" + body)
            while conn.recv(4096):
                pass

        proxy = LoopbackServer(proxy_handler)
        sign = LoopbackServer(sign_handler)
        result = start_probe(proxy, "--qr-only", "--sign-wait", "3", "--sign-url",
                             f"http://localhost:{sign.port}/sign")
        proxy.finish()
        sign.finish()
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("signature sign=0B token=0B extra=1B", result.stdout)
        self.assertIn("frame 8B (not decodable)", result.stdout)
        self.assertIn("no QR URL received", result.stdout)


if __name__ == "__main__":
    unittest.main()
