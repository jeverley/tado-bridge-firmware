#!/bin/sh
# The config page as a browser gets it: config.html with defaults.json in it, on standard output.
set -eu
cd "$(dirname "$0")"
[ -s defaults.json ] && [ "$(grep -cx 'const DEFAULTS =' config.html)" = 1 ] || { echo "config_html.sh: no defaults.json, or no place for it in config.html" >&2; exit 1; }
exec sed '/^const DEFAULTS =$/r defaults.json' config.html
