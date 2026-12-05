#!/bin/sh
# End-to-end test: upnp-browser-cli discover / renderer commands against
# the python mock MediaServer and mock MediaRenderer (ADR-018, #27).
# Everything stays on 127.0.0.1; SSDP is answered unicast by the mock.
#
# Usage: run_renderer_cli_e2e.sh <cli> <mock_upnp_server.py> <mock_upnp_renderer.py>

set -eu

CLI="$1"
MOCK_SERVER="$2"
MOCK_RENDERER="$3"
SERVER_PORT="${E2E_CLI_SERVER_PORT:-18297}"
RENDERER_PORT="${E2E_CLI_RENDERER_PORT:-18496}"
SSDP_PORT="${E2E_CLI_SSDP_PORT:-18495}"
REJECT_PORT="${E2E_CLI_REJECT_PORT:-18494}"
SERVER="http://127.0.0.1:${SERVER_PORT}/rootDesc.xml"
RENDERER="http://127.0.0.1:${RENDERER_PORT}/description.xml"

fail() { echo "FAIL: $1" >&2; exit 1; }
json_get() { python3 -c "import json,sys; d=json.load(sys.stdin); print(eval('d' + sys.argv[1]))" "$1"; }

python3 "$MOCK_SERVER" "$SERVER_PORT" 2>/dev/null &
SERVER_PID=$!
python3 "$MOCK_RENDERER" --port "$RENDERER_PORT" --ssdp-port "$SSDP_PORT" \
    --transition-delay 0.2 --track-seconds 30 2>/dev/null &
RENDERER_PID=$!
# Rejects every query that info/status tolerate (Codex review on #34).
python3 "$MOCK_RENDERER" --port "$REJECT_PORT" --reject GetProtocolInfo \
    --reject GetCurrentTransportActions --reject GetVolume --reject GetMute 2>/dev/null &
REJECT_PID=$!
REJECTING="http://127.0.0.1:${REJECT_PORT}/description.xml"
trap 'kill "$SERVER_PID" "$RENDERER_PID" "$REJECT_PID" 2>/dev/null || true' EXIT

for url in "$SERVER" "$RENDERER" "$REJECTING"; do
    i=0
    until python3 -c "import urllib.request; urllib.request.urlopen('$url', timeout=1)" 2>/dev/null; do
        i=$((i + 1))
        [ "$i" -ge 50 ] && fail "mock did not start: $url"
        sleep 0.1
    done
done

echo "--- discover over loopback ---"
OUT=$("$CLI" discover --ssdp-address "127.0.0.1:${SSDP_PORT}" --wait-ms 500 --describe)
[ "$(echo "$OUT" | json_get "['devices'][0]['location']")" = "$RENDERER" ] \
    || fail "discover did not find the mock renderer: $OUT"
echo "$OUT" | grep -q '"friendly_name": "Mock UPnP Renderer"' || fail "--describe missing name"
OUT=$("$CLI" discover --ssdp-address "127.0.0.1:${SSDP_PORT}" --wait-ms 500 --target all)
[ "$(echo "$OUT" | json_get "['devices'].__len__()")" = "1" ] \
    || fail "ssdp:all responses were not grouped by location: $OUT"

echo "--- info: renderer with SCPD actions ---"
OUT=$("$CLI" renderer info --renderer "$RENDERER" --scpd)
[ "$(echo "$OUT" | json_get "['is_renderer']")" = "True" ] || fail "info: not a renderer"
echo "$OUT" | grep -q '"SetNextAVTransportURI"' || fail "info: SCPD actions missing"
echo "$OUT" | grep -q 'http-get:\*:audio/flac:\*' || fail "info: sink missing"

echo "--- info on a MediaServer works and says it is not a renderer ---"
OUT=$("$CLI" renderer info --renderer "$SERVER")
[ "$(echo "$OUT" | json_get "['is_renderer']")" = "False" ] || fail "server reported as renderer"

echo "--- load from the media server and play (Play To) ---"
OUT=$("$CLI" renderer load --renderer "$RENDERER" --server "$SERVER" --object-id plain-track --play)
[ "$(echo "$OUT" | json_get "['uri']")" = "http://127.0.0.1:${SERVER_PORT}/media/plain-track.wav" ] \
    || fail "load picked the wrong uri: $OUT"
sleep 0.4
OUT=$("$CLI" renderer status --renderer "$RENDERER")
[ "$(echo "$OUT" | json_get "['transport_state']")" = "PLAYING" ] || fail "not playing: $OUT"
[ "$(echo "$OUT" | json_get "['track_title']")" = "Plain Track" ] || fail "metadata title lost: $OUT"
[ "$(echo "$OUT" | json_get "['track_duration']")" = "0:00:04" ] || fail "DIDL duration lost: $OUT"

echo "--- sink filtering: flac+mp3 item, renderer state shows the flac ---"
OUT=$("$CLI" renderer load --renderer "$RENDERER" --server "$SERVER" --object-id track-1)
echo "$OUT" | grep -q 'track-1.flac' || fail "selector did not prefer flac: $OUT"

echo "--- queue next, seek, pause, volume, mute ---"
"$CLI" renderer load --renderer "$RENDERER" --uri http://127.0.0.1:1/next.wav --title Next --next > /dev/null
OUT=$("$CLI" renderer status --renderer "$RENDERER")
[ "$(echo "$OUT" | json_get "['next_uri']")" = "http://127.0.0.1:1/next.wav" ] || fail "next uri: $OUT"
"$CLI" renderer play --renderer "$RENDERER" > /dev/null
"$CLI" renderer seek --renderer "$RENDERER" --to 0:00:10 > /dev/null
"$CLI" renderer pause --renderer "$RENDERER" > /dev/null
OUT=$("$CLI" renderer status --renderer "$RENDERER")
[ "$(echo "$OUT" | json_get "['transport_state']")" = "PAUSED_PLAYBACK" ] || fail "pause: $OUT"
[ "$(echo "$OUT" | json_get "['rel_time']")" = "0:00:10" ] || fail "seek: $OUT"
[ "$("$CLI" renderer volume --renderer "$RENDERER" --set 27 | json_get "['volume']")" = "27" ] \
    || fail "volume"
[ "$("$CLI" renderer mute --renderer "$RENDERER" --set on | json_get "['mute']")" = "True" ] \
    || fail "mute"
"$CLI" renderer next --renderer "$RENDERER" > /dev/null
OUT=$("$CLI" renderer status --renderer "$RENDERER")
[ "$(echo "$OUT" | json_get "['track_title']")" = "Next" ] || fail "next did not advance: $OUT"
"$CLI" renderer stop --renderer "$RENDERER" > /dev/null

echo "--- errors: fault exits 1, non-renderer exits 1, usage exits 2 ---"
set +e
OUT=$("$CLI" renderer next --renderer "$RENDERER" 2>&1); CODE=$?
[ "$CODE" -eq 1 ] && echo "$OUT" | grep -q "SoapFault 711" || { set -e; fail "Next without queue: $CODE $OUT"; }
OUT=$("$CLI" renderer play --renderer "$SERVER" 2>&1); CODE=$?
[ "$CODE" -eq 1 ] && echo "$OUT" | grep -q "no AVTransport service" || { set -e; fail "server as renderer: $CODE $OUT"; }
OUT=$("$CLI" renderer load --renderer "$RENDERER" --server "$SERVER" --object-id music 2>&1); CODE=$?
[ "$CODE" -eq 1 ] && echo "$OUT" | grep -q "container" || { set -e; fail "container load: $CODE $OUT"; }
"$CLI" renderer load --renderer "$RENDERER" > /dev/null 2>&1; CODE=$?
[ "$CODE" -eq 2 ] || { set -e; fail "load without source exited $CODE"; }
"$CLI" renderer seek --renderer "$RENDERER" --to soon > /dev/null 2>&1; CODE=$?
[ "$CODE" -eq 2 ] || { set -e; fail "bad seek target exited $CODE"; }
"$CLI" renderer bogus --renderer "$RENDERER" > /dev/null 2>&1; CODE=$?
[ "$CODE" -eq 2 ] || { set -e; fail "unknown command exited $CODE"; }
set -e

echo "--- tolerated query failures still give valid JSON ---"
OUT=$("$CLI" renderer info --renderer "$REJECTING")
echo "$OUT" | json_get "['sink_error']" | grep -q "401" || fail "info sink_error: $OUT"
echo "$OUT" | json_get "['transport_actions_error']" | grep -q "401" || fail "info actions: $OUT"
OUT=$("$CLI" renderer status --renderer "$REJECTING")
echo "$OUT" | json_get "['volume_error']" | grep -q "401" || fail "status volume_error: $OUT"
echo "$OUT" | json_get "['mute_error']" | grep -q "401" || fail "status mute_error: $OUT"

echo "PASS: all renderer CLI e2e assertions"
