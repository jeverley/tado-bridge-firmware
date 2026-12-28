#!/usr/bin/env bash
# What the config page makes of the listener's log (test_log_page.js). Needs node.
cd "$(dirname "$0")" || exit 1
command -v node > /dev/null || { echo "test_log_page: node is missing"; exit 1; }
node test_log_page.js
