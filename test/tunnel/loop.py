"""TLS peer for the host stream test. The certificate only exists in the test tempdir."""
import hashlib
import os
import socket
import ssl
import struct
import subprocess
import sys
import threading

binary = sys.argv[1]
pem = binary + ".pem"
subprocess.run(["openssl", "req", "-newkey", "rsa:2048", "-nodes", "-x509",
                "-subj", "/CN=localhost", "-days", "1", "-keyout", pem, "-out", pem + ".crt"],
               check=True, stderr=subprocess.DEVNULL)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.maximum_version = ssl.TLSVersion.TLSv1_2
ctx.load_cert_chain(pem + ".crt", pem)
with socket.socket() as listener:
    listener.bind(("127.0.0.1", 0))
    listener.listen()
    os.environ["ANYTLS_PORT"] = str(listener.getsockname()[1])

    def serve():
        def accept_untrusted():
            conn, _ = listener.accept()
            conn.settimeout(6)
            try:
                with ctx.wrap_socket(conn, server_side=True):
                    raise AssertionError("untrusted TLS unexpectedly succeeded")
            except ssl.SSLError:
                pass

        def accept_anytls(expect_reused):
            conn, _ = listener.accept()
            conn.settimeout(6)
            with ctx.wrap_socket(conn, server_side=True) as tls, tls.makefile("rb") as reader:
                assert tls.session_reused == expect_reused, f"session_reused={tls.session_reused}"
                assert reader.read(32) == hashlib.sha256(b"abc").digest()
                reader.read(int.from_bytes(reader.read(2), "big"))
                for cmd, sid, body in [(4, 0, None), (1, 1, b""),
                                       (2, 1, bytes.fromhex("017f0000010050")), (2, 1, b"ping")]:
                    while True:
                        c, s, size = struct.unpack("!BIH", reader.read(7))
                        data = reader.read(size)
                        if c:
                            break
                    assert (c, s) == (cmd, sid)
                    assert body is None or data == body
                tls.sendall(struct.pack("!BIH", 7, 1, 0) + struct.pack("!BIH", 2, 1, 4) + b"pong")

        accept_untrusted()
        accept_anytls(False)
        accept_anytls(True)
        accept_untrusted()

    err = []
    def run_server():
        try:
            serve()
        except BaseException as exc:
            err.append(exc)

    t = threading.Thread(target=run_server, daemon=True)
    t.start()
    rc = subprocess.run([binary], timeout=20).returncode
    t.join(timeout=5)
    if err:
        raise err[0]
    sys.exit(rc)
