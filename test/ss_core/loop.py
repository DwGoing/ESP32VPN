"""With SS_LOOP_TEST enabled, run ss-server per README and then this script."""
import hashlib
import os
import socket

data = os.urandom(1 << 20)
received = bytearray()
with socket.create_server(("192.168.88.2", 18080)) as server:
    server.settimeout(90)
    connection, peer = server.accept()
    with connection:
        connection.settimeout(15)
        for pos in range(0, len(data), 16384):
            block = data[pos:pos + 16384]
            connection.sendall(block)
            while len(received) < pos + len(block):
                chunk = connection.recv(16384)
                if not chunk:
                    raise EOFError(len(received))
                received.extend(chunk)
print("bytes", len(received), "sent", hashlib.md5(data).hexdigest(),
      "received", hashlib.md5(received).hexdigest())
if received != data:
    raise SystemExit("echo mismatch")
