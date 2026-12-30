#!/usr/bin/env python3
"""Shows a bridge's zones, and again whenever something changes (docs/integration-api.md).

    read-home.py <the bridge's IPv4 address> [seconds between two looks, 0 for one look]

The key comes from the environment, BRIDGE_API_KEY, or is asked for. Needs the package "requests"
(2.34.2 was tried).
"""
import getpass
import os
import sys
import time

import requests


def zone_line(z):
    parts = [z["name"].ljust(20)]
    parts.append(f"{z['temp'] / 100:.1f} C" if "temp" in z else "no reading")
    if "on" in z:
        parts.append(f"set to {z['target'] / 100:.1f} C" if z["on"] else "off")
    if "scheduled" in z:
        parts.append("on schedule" if z["follows"] else "by hand")
    if "demand" in z:
        parts.append(f"demand {z['demand']} %")
    if z["reach"] == "quiet":
        parts.append("no contact")
    return ", ".join(parts)


def main():
    address = sys.argv[1]
    every = float(sys.argv[2]) if len(sys.argv) > 2 else 0
    key = os.environ.get("BRIDGE_API_KEY") or getpass.getpass("Key: ")
    bridge = requests.Session()
    bridge.auth = requests.auth.HTTPDigestAuth("api", key)
    bridge.headers["X-Bridge-Api"] = "1"
    had = {}
    while True:
        answer = bridge.get(f"http://{address}/api/v1/zones", headers=had, timeout=20)
        if answer.status_code in (401, 403):
            sys.exit("The bridge refused the key.")
        answer.raise_for_status()
        if answer.status_code != 304:  # 304: nothing changed
            had = {"If-None-Match": answer.headers["ETag"]}
            for z in answer.json()["zones"]:
                print(zone_line(z))
        if not every:
            return
        time.sleep(every)


main()
