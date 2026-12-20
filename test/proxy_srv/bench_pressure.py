"""Run on the USB host with STA online and www.baidu.com routed DIRECT."""
from contextlib import ExitStack
import socket
import time


PROXY = ("192.168.88.1", 1080)


def main():
    # Keep the original four workers busy without sending a handshake.
    with ExitStack() as stack:
        def connect():
            return stack.enter_context(socket.create_connection(PROXY, timeout=5))

        for _ in range(4):
            connect()
        client = connect()
        start = time.monotonic()
        client.sendall(b"CONNECT www.baidu.com:443 HTTP/1.1\r\nHost: www.baidu.com:443\r\n\r\n")
        with client.makefile("rb") as reply:
            status = reply.readline(256)
        elapsed = time.monotonic() - start
        print(f"source={client.getsockname()[1]} {elapsed:.3f}s {status!r}")
        if not status.startswith(b"HTTP/1.1 200 "):
            raise SystemExit("Expected CONNECT 200 while all four preconnects are open")


if __name__ == "__main__":
    main()
