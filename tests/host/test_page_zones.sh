#!/usr/bin/env bash
# What the config page makes of zones and devices (test_page_zones.js). Needs node.
cd "$(dirname "$0")" || exit 1
command -v node > /dev/null || { echo "test_page_zones: node is missing"; exit 1; }
node test_page_zones.js
