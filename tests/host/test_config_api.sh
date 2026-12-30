#!/usr/bin/env bash
# The integrations' requests (docs/integration-api.md) as curl makes them, with its own HTTP Digest, to
# the config page over a made-up home (config_serve.c), and the page itself.   ./test_config_api.sh <config_serve>
set -u
command -v curl > /dev/null || { echo "test_config_api: curl is missing"; exit 1; }
fail=0 port=$((20000 + $$ % 20000)) dir=$(mktemp -d)
bad() { echo "FAIL test_config_api.sh: $*"; fail=1; }
mkfifo "$dir/in"
"$1" "$port" < "$dir/in" > "$dir/out" & pid=$!
exec 9> "$dir/in"
trap 'kill $pid 2> /dev/null; rm -rf "$dir"' EXIT
at=http://127.0.0.1:$port
for _ in $(seq 100); do grep -q http "$dir/out" && break; sleep 0.1; done
ask() { curl -s --noproxy '*' -m 20 "$@"; }
page() { ask -H "X-Config-Key: $lock" "$@"; }
api() { ask --digest -u "api:$key" -H "X-Bridge-Api: 1" -w '%{http_code}' "$@"; }
ask --compressed "$at/" | cmp - ../../bridge/config/config.html || bad "the page"
lock=$(ask -X POST -H "X-Config-Key: none" "$at/api/unlock" | sed -n 's/.*"key":"\([0-9a-f]*\)".*/\1/p')
echo >&9
for _ in $(seq 50); do page "$at/api/unlock" | grep -q unlocked && break; sleep 0.1; done
made() { page --data-binary "$1" "$at/api/change"; }
key=$(made access_new | sed -n 's/.*"key":"\([0-9a-f]\{32\}\)".*/\1/p')
[ ${#key} = 32 ] || bad "no key"
case $(api "$at/api/v1/zones") in '{"zones":[{"id":'*'}'?200) ;; *) bad "the zones" ;; esac
case $(api "$at/api/v1/bridge") in '{"api":1,'*'}'?200) ;; *) bad "the bridge" ;; esac
[ "$(api "$at/api/v1/zones/99")" = $'{"error":"not_found"}\n404' ] || bad "no such zone"
[ "$(api -X PATCH -d '{}' "$at/api/v1/zones/1" | tail -c 3)" = 405 ] || bad "a change"
tag=$(api -D - -o /dev/null "$at/api/v1/bridge" | sed -n 's/^ETag: \(.*\)\r$/\1/p')
[ "$(api -H "If-None-Match: $tag" "$at/api/v1/bridge")" = 304 ] || bad "the same again"
[ "$(key=${key%?}x api "$at/api/v1/zones" | tail -c 3)" = 401 ] || bad "a wrong key"
[ "$(ask -u "api:$key" -H "X-Bridge-Api: 1" -w '%{http_code}' "$at/api/v1/zones")" = 401 ] || bad "a key that is sent"
[ "$(ask --digest -u "api:$key" -w '%{http_code}' "$at/api/v1/zones")" = 403 ] || bad "without the header"
[ "$(made access_remove)" = '{"result":"ok"}' ] || bad "removed"
[ "$(api "$at/api/v1/zones")" = 403 ] || bad "after it was removed"
[ $fail = 0 ] && echo "test_config_api.sh: curl reads the bridge"
exit $fail
