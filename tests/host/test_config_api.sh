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
change() { api -X "$1" -H "Content-Type: application/json" -d "$3" "$at/api/v1/$2"; }
[ "$(change PATCH zones/1 '{"name":"By curl"}')" = 204 ] || bad "a change"
api "$at/api/v1/zones/1" | grep -q '"name":"By curl"' || bad "what was changed"
[ "$(change PATCH zones/1 '{"name":"By curl"')" = $'{"error":"not_json"}\n400' ] || bad "no JSON"
[ "$(change POST zones/1 '{}')" = $'{"error":"not_allowed"}\n405' ] || bad "a method"
[ "$(change POST key '')" = $'{"error":"needs_button"}\n403' ] || bad "another key"
long=$(printf '%09000d' 0)
[ "$(change PATCH zones/1 "$long")" = $'{"error":"too_long"}\n413' ] || bad "a long one"
api -T - -X PATCH "$at/api/v1/zones/1" <<< '{}' | grep -q 'no_length"}$' || bad "of no length"
days='"mon","tue","wed","thu","fri","sat","sun"'
week='{"ends":"next","week":[{"days":['$days'],"blocks":[{"from":"00:00","on":true,"target":2050},{"from":"22:30","on":false}]}]}'
put() { for _ in $(seq 20); do got=$(change PUT zones/1/schedule "$1"); [ "${got: -3}" != 503 ] && break; sleep 0.1; done; echo "$got"; }
[ "$(put "$week")" = $'{"error":"no_time_zone"}\n409' ] || bad "a week with no time zone"
[ "$(change PATCH bridge '{"time_zone":"GMT0BST,M3.5.0/1,M10.5.0"}')" = 204 ] || bad "a time zone"
[ "$(put "$week")" = 204 ] || bad "a week: $(put "$week")"
read_week() { for _ in $(seq 20); do got=$(ask --digest -u "api:$key" -H "X-Bridge-Api: 1" "$at/api/v1/zones/1/schedule"); [[ $got != *busy* ]] && break; sleep 0.1; done; echo "$got"; }
had=$(read_week)
[[ $had == *'"from":"22:30","on":false'* ]] || bad "the week it has: $had"
[ "$(put "$had")" = 204 ] && [ "$(read_week)" = "$had" ] || bad "a week as it was read"
tag=$(api -D - -o /dev/null "$at/api/v1/bridge" | sed -n 's/^ETag: \(.*\)\r$/\1/p')
[ "$(api -H "If-None-Match: $tag" "$at/api/v1/bridge")" = 304 ] || bad "the same again"
[ "$(key=${key%?}x api "$at/api/v1/zones" | tail -c 3)" = 401 ] || bad "a wrong key"
[ "$(ask -u "api:$key" -H "X-Bridge-Api: 1" -w '%{http_code}' "$at/api/v1/zones")" = 401 ] || bad "a key that is sent"
[ "$(ask --digest -u "api:$key" -w '%{http_code}' "$at/api/v1/zones")" = 403 ] || bad "without the header"
[ "$(made access_remove)" = '{"result":"ok"}' ] || bad "removed"
[ "$(api "$at/api/v1/zones")" = 403 ] || bad "after it was removed"
[ $fail = 0 ] && echo "test_config_api.sh: curl reads and changes the bridge"
exit $fail
