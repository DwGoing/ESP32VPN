"""Real-board USB test. Temporarily selects nodes and exits, preserving empty rules."""
import argparse
import hashlib
import json
from pathlib import Path
from statistics import median
import subprocess
import tempfile
from urllib.request import ProxyHandler, Request, build_opener

BOARD = "192.168.88.1"
DOWNLOAD = "https://speed.cloudflare.com/__down?bytes=4194304"
HASH = "7563843dc61195c0c2991aa93be05ca667d1c819ce6745746668795895be8f1c"
USB = build_opener(ProxyHandler({}))


def api(path="/api/nodes?audit=1", name=None):
    body = json.dumps({"name": name}).encode() if name is not None else None
    req = Request(f"http://{BOARD}{path}", body, {"Content-Type": "application/json"})
    with USB.open(req, timeout=15) as reply:
        return json.load(reply)


def transfer(scheme, url, output):
    result = subprocess.run([
        "curl", "-q", "--noproxy", "", "--max-time", "90", "-sS",
        "-x", f"{scheme}://{BOARD}:1080", "-o", str(output),
        "-w", "%{http_code} %{size_download} %{speed_download} %{time_total} %{time_starttransfer}", url
    ], capture_output=True, text=True)
    print(scheme, result.stdout, f"rc={result.returncode}", result.stderr.strip(), flush=True)
    if result.returncode:
        return None
    code, size, speed, _, _ = result.stdout.split()
    if url != DOWNLOAD:
        return code == "204"
    if (code == "200" and int(size) == 4194304
            and hashlib.sha256(output.read_bytes()).hexdigest() == HASH):
        return float(speed)
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nodes", nargs="+", help="full node names")
    parser.add_argument("--rounds", type=int, default=3, help="downloads per node and egress")
    parser.add_argument("--egress", choices=("host", "wifi"), help="default: test both")
    args = parser.parse_args()
    if args.rounds < 1:
        parser.error("--rounds must be positive")
    names = args.nodes
    paths = (args.egress,) if args.egress else ("host", "wifi")
    initial = api()
    if (not initial["sta"] or not initial["usb"] or initial["rules"] or initial["test"]["running"]
            or not initial["selected"] or initial["egress"] not in ("host", "wifi")
            or not all(name in initial["nodes"] for name in names)):
        raise SystemExit("Require idle board, both links, empty rules and valid node selections")
    failed = False
    with tempfile.TemporaryDirectory() as temp:
        out = Path(temp) / "sample"
        try:
            for name in names:
                api("/api/select", name)
                for path in paths:
                    api("/api/egress", path)
                    s = api()
                    if (s["selected"] != name or s["egress"] != path or s["rules"]
                            or not s["nvs"]["egress"] or not s["nvs"]["node"]):
                        raise SystemExit("Selection readback failed")
                    print(name, path, "scheme HTTP bytes B/s total_s first_byte_s rc", flush=True)
                    for scheme in ("http", "socks5h"):
                        if not transfer(scheme, "https://www.gstatic.com/generate_204", out):
                            failed = True
                    rates = [transfer("socks5h", DOWNLOAD, out) for _ in range(args.rounds)]
                    print(f"Completed {len(rates) - rates.count(None)}/{args.rounds}", flush=True)
                    if None in rates:
                        failed = True
                        print("Incomplete downloads", rates)
                    else:
                        print(f"Median {median(rates) * 8 / 1e6:.3f} Mbps", flush=True)
        finally:
            try:
                api("/api/egress", initial["egress"])
            finally:
                api("/api/select", initial["selected"])
            restored = api()
            if any(restored[k] != initial[k] for k in ("selected", "egress", "rules")):
                raise SystemExit("Restore failed")
    if failed:
        raise SystemExit("One or more transfers failed")


if __name__ == "__main__":
    main()
