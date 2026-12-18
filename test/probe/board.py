"""Watch a real USB gateway batch, or start one explicitly. No node secrets in output."""
import argparse
from collections import Counter
import hashlib
import json
import time
from urllib.request import build_opener, ProxyHandler, Request

parser = argparse.ArgumentParser()
action = parser.add_mutually_exclusive_group()
action.add_argument("--all", action="store_true")
action.add_argument("--name")
parser.add_argument("--count", type=int, help="expected number of probe targets")
args = parser.parse_args()
usb = build_opener(ProxyHandler({}))


def api(route, data=None):
    req = Request("http://192.168.88.1" + route,
                  json.dumps(data).encode() if data else None,
                  {"Content-Type": "application/json"})
    with usb.open(req, timeout=10) as res:
        return json.load(res)


def summary(data):
    counts = Counter()
    for kind, ms in zip(data["types"], data["latency_ms"], strict=True):
        state = "ok" if ms > 0 else {0: "unknown", -1: "timeout", -2: "failed"}[ms]
        counts[kind + "/" + state] += 1
    print(dict(counts))
    # Fingerprint the complete name-to-result mapping to verify restart recovery.
    rows = list(zip(data["nodes"], data["types"], data["latency_ms"], strict=True))
    print("rows", len(rows), "sha256",
          hashlib.sha256(json.dumps(sorted(rows)).encode()).hexdigest())
    print("NVS", data["nvs"], "active_ms", data["active_ms"], "geoip", data.get("geoip"))


if args.all or args.name:
    api("/api/test", {"all": True} if args.all else {"name": args.name})
batch = api("/api/nodes")["test"]
end = time.monotonic() + 30 + 3.1 * (batch["total"] - batch["done"])
while batch["running"]:
    print(batch, flush=True)
    if time.monotonic() > end:
        raise SystemExit("batch deadline exceeded")
    time.sleep(min(15, max(1, batch["total"] - batch["done"])))
    batch = api("/api/nodes")["test"]
print(batch)
result = api("/api/nodes?audit=1")
summary(result)
if args.count is not None and batch["done"] != args.count:
    raise SystemExit("unexpected completed count")
if batch["write_failed"] or batch["max_ms"] > 3000 or batch["done"] != batch["total"]:
    raise SystemExit("probe acceptance failed")
if batch["done"] and not result["nvs"]["latency_v1"]:
    raise SystemExit("cache readback mismatch")
if not result["nvs"].get("geoip_url"):
    raise SystemExit("geoip_url NVS mismatch")
geo = result.get("geoip") or {}
if bool(result["nvs"].get("geoip_blob")) != (geo.get("source") == "littlefs"):
    raise SystemExit("geoip_blob audit mismatch")
