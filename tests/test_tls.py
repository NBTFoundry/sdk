# SPDX-License-Identifier: MPL-2.0
"""nbt::app::TlsClient against OpenSSL (Python's ssl module) over TCP: the
TLS 1.2 handshake with a client certificate the server checks, then lines
echoed both ways (tests/tls_peer.cpp)."""
import os
import socket
import ssl
import subprocess
import threading
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data", "tls")
BUILD = os.environ.get("NBT_SDK_BUILD_DIR", os.path.join(HERE, "..", "build"))
PEER = os.path.join(BUILD, "sdk-tls-peer")


def serve(context, listener, seen):
    conn, _ = listener.accept()
    try:
        with context.wrap_socket(conn, server_side=True) as tls:
            seen["version"] = tls.version()
            seen["peer"] = tls.getpeercert(binary_form=True)
            buf = b""
            while True:
                data = tls.recv(4096)
                if not data:
                    break
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    tls.sendall(b"echo " + line + b"\n")
    except (ssl.SSLError, OSError) as e:
        seen["error"] = str(e)


@unittest.skipUnless(os.path.exists(PEER), "sdk-tls-peer not built")
class TlsInteropTest(unittest.TestCase):
    def run_peer(self, server, client_cert, require):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(os.path.join(DATA, server + ".pem"), os.path.join(DATA, server + ".key"))
        if require:
            context.verify_mode = ssl.CERT_REQUIRED
            context.load_verify_locations(os.path.join(DATA, "client.pem"))
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        seen = {}
        thread = threading.Thread(target=serve, args=(context, listener, seen))
        thread.start()
        args = [PEER, str(listener.getsockname()[1])]
        if client_cert:
            args += [os.path.join(DATA, "client.pem"), os.path.join(DATA, "client.key")]
        else:
            args += ["-", "-"]
        out = subprocess.run(args + ["one", "two"], capture_output=True, text=True, timeout=20)
        thread.join(10)
        listener.close()
        return out, seen

    def test_client_certificate_checked_by_openssl(self):
        out, seen = self.run_peer("server-rsa", True, True)
        self.assertEqual(out.returncode, 0, out.stderr)
        lines = out.stdout.splitlines()
        self.assertTrue(lines[0].startswith("TLS-ECDHE-RSA-"), lines[0])
        self.assertEqual(lines[1:], ["echo one", "echo two"])
        self.assertEqual(seen.get("version"), "TLSv1.2")
        with open(os.path.join(DATA, "client.pem")) as f:
            self.assertEqual(seen.get("peer"), ssl.PEM_cert_to_DER_cert(f.read()))

    def test_ecdsa_server_without_client_certificate(self):
        out, seen = self.run_peer("server-ec", False, False)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertTrue(out.stdout.startswith("TLS-ECDHE-ECDSA-"), out.stdout)
        self.assertEqual(seen.get("version"), "TLSv1.2")

    def test_server_refusing_a_missing_certificate_ends_the_handshake(self):
        out, seen = self.run_peer("server-rsa", False, True)
        self.assertNotEqual(out.returncode, 0)
        self.assertIn("error", seen)


if __name__ == "__main__":
    unittest.main()
