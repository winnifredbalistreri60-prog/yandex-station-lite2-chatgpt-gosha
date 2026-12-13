#!/bin/sh
# Self-contained VLESS subscription auto-updater for Yandex Station Lite 2.
# Benchmarks nodes via an isolated SOCKS probe before touching vless.json.
set -eu

BASE=/data/opt/alisa-cli
SUB_FILE="$BASE/sub.url"
CONF="$BASE/vless.json"
PREV="$BASE/vless.json.prev"
XRAY="$BASE/xray"
MARK="$BASE/mark.so"
PROBE_BIN=/data/opt/alisa-standalone/bin/alisa-standalone
LOG=/tmp/alisa-sub-update.log

NO_RESTART=0
if [ "${1:-}" = "--no-restart" ]; then
    NO_RESTART=1
fi

log() {
    printf '%s %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$*" >> "$LOG"
}

[ -s "$SUB_FILE" ] || exit 0
exec 8>/tmp/alisa-sub-update.lock
flock -n 8 || exit 0

SUB_URL=$(awk 'NF && $1 !~ /^#/ {print $1; exit}' "$SUB_FILE")
[ -n "$SUB_URL" ] || exit 0

TMP=$(mktemp -d /tmp/alisa-sub.XXXXXX)
PROBE_PID=""
cleanup() {
    if [ -n "$PROBE_PID" ]; then
        kill "$PROBE_PID" 2>/dev/null || true
        wait "$PROBE_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM

if [ -x "$BASE/https-get" ]; then
    if ! "$BASE/https-get" "$SUB_URL" > "$TMP/raw.txt" 2>/dev/null || [ ! -s "$TMP/raw.txt" ]; then
        fetched=0
        for try in 1 2 3 4; do
            if env ALISA_VPN_REQUIRED=1 LD_PRELOAD="$MARK" "$BASE/https-get" "$SUB_URL" > "$TMP/raw.txt" 2>/dev/null && [ -s "$TMP/raw.txt" ]; then
                fetched=1
                break
            fi
            sleep 1
        done
        [ "$fetched" -eq 1 ] || { log "fetch_failed"; exit 1; }
    fi
elif ! wget -qO "$TMP/raw.txt" -T 12 "$SUB_URL"; then
    log "fetch_failed"
    exit 1
fi
[ -s "$TMP/raw.txt" ] || { log "empty_response"; exit 1; }

if grep -q 'vless://' "$TMP/raw.txt"; then
    cp "$TMP/raw.txt" "$TMP/uris.txt"
else
    b64=$(tr -d '\r\n\t ' < "$TMP/raw.txt" | tr '_-' '/+')
    rem=$(( ${#b64} % 4 ))
    if [ "$rem" -eq 2 ]; then b64="${b64}=="; fi
    if [ "$rem" -eq 3 ]; then b64="${b64}="; fi
    if ! printf '%s' "$b64" | base64 -d > "$TMP/uris.txt" 2>/dev/null; then
        log "base64_decode_failed"
        exit 1
    fi
fi

grep '^vless://' "$TMP/uris.txt" | awk -v outdir="$TMP" '
function hex_nibble(c,   p) {
    p = index("0123456789abcdef", tolower(c))
    return p > 0 ? p - 1 : -1
}
function urldecode(s,   i, n, c, h1, h2, res) {
    res = ""
    n = length(s)
    for (i = 1; i <= n; i++) {
        c = substr(s, i, 1)
        if (c == "%" && i + 2 <= n) {
            h1 = hex_nibble(substr(s, i + 1, 1))
            h2 = hex_nibble(substr(s, i + 2, 1))
            if (h1 >= 0 && h2 >= 0) {
                res = res sprintf("%c", h1 * 16 + h2)
                i += 2
                continue
            }
        } else if (c == "+") {
            res = res " "
            continue
        }
        res = res c
    }
    return res
}
function jesc(s) {
    gsub(/\\/, "\\\\", s)
    gsub(/"/, "\\\"", s)
    return "\"" s "\""
}
function write_json(path, is_probe, addr, port, uuid, enc, flow, net, sec, p_path, p_host, p_mode, sni, fp, pbk, sid, spx, svc, allow_ins,   f, xmode, xp) {
    f = path
    print "{" > f
    print "  \"log\": {\"loglevel\": \"warning\"}," > f
    print "  \"inbounds\": [" > f
    if (is_probe) {
        print "    {\"tag\": \"gpt-socks\", \"protocol\": \"socks\", \"listen\": \"127.0.0.1\", \"port\": 18089, \"settings\": {\"auth\": \"noauth\", \"udp\": true}}" > f
    } else {
        print "    {" > f
        print "      \"tag\": \"gpt-tun\"," > f
        print "      \"protocol\": \"tun\"," > f
        print "      \"settings\": {\"name\": \"alisa-gpt\", \"mtu\": 1400, \"gateway\": [\"172.31.254.1/30\", \"fdfe:4150::1/126\"]}," > f
        print "      \"sniffing\": {\"enabled\": true, \"destOverride\": [\"http\", \"tls\", \"quic\"]}" > f
        print "    }," > f
        print "    {" > f
        print "      \"tag\": \"gpt-socks\"," > f
        print "      \"protocol\": \"socks\"," > f
        print "      \"listen\": \"127.0.0.1\"," > f
        print "      \"port\": 18081," > f
        print "      \"settings\": {\"auth\": \"noauth\", \"udp\": true}," > f
        print "      \"sniffing\": {\"enabled\": true, \"destOverride\": [\"http\", \"tls\", \"quic\"]}" > f
        print "    }" > f
    }
    print "  ]," > f
    print "  \"outbounds\": [" > f
    print "    {" > f
    print "      \"tag\": \"gpt-vless\"," > f
    print "      \"protocol\": \"vless\"," > f
    print "      \"settings\": {" > f
    print "        \"vnext\": [{" > f
    print "          \"address\": " jesc(addr) "," > f
    print "          \"port\": " port "," > f
    if (flow != "" && (net == "tcp" || net == "raw")) {
        print "          \"users\": [{\"id\": " jesc(uuid) ", \"encryption\": " jesc(enc) ", \"flow\": " jesc(flow) "}]" > f
    } else {
        print "          \"users\": [{\"id\": " jesc(uuid) ", \"encryption\": " jesc(enc) "}]" > f
    }
    print "        }]" > f
    print "      }," > f
    print "      \"streamSettings\": {" > f
    print "        \"network\": " jesc(net) "," > f
    print "        \"security\": " jesc(sec) ( (net == "xhttp" || net == "ws" || net == "grpc" || net == "httpupgrade" || sec == "reality" || sec == "tls") ? "," : "" ) > f

    if (net == "xhttp") {
        xmode = (p_mode != "" ? p_mode : "auto")
        if (sec == "reality") {
            xmode = "stream-one"
            print "        \"xhttpSettings\": {\"path\": " jesc(p_path != "" ? p_path : "/") ", \"host\": " jesc(p_host) ", \"mode\": " jesc(xmode) ", \"extra\": {\"xPaddingBytes\": \"100-200\"}}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
        } else {
            print "        \"xhttpSettings\": {\"path\": " jesc(p_path != "" ? p_path : "/") ", \"host\": " jesc(p_host) ", \"mode\": " jesc(xmode) "}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
        }
    } else if (net == "ws") {
        if (p_host != "") {
            print "        \"wsSettings\": {\"path\": " jesc(p_path != "" ? p_path : "/") ", \"headers\": {\"Host\": " jesc(p_host) "}}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
        } else {
            print "        \"wsSettings\": {\"path\": " jesc(p_path != "" ? p_path : "/") "}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
        }
    } else if (net == "grpc") {
        print "        \"grpcSettings\": {\"serviceName\": " jesc(svc) "}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
    } else if (net == "httpupgrade") {
        print "        \"httpupgradeSettings\": {\"path\": " jesc(p_path != "" ? p_path : "/") ", \"host\": " jesc(p_host) "}" ( (sec == "reality" || sec == "tls") ? "," : "" ) > f
    }

    if (sec == "reality") {
        print "        \"realitySettings\": {\"publicKey\": " jesc(pbk) ", \"fingerprint\": " jesc(fp != "" ? fp : "chrome") ", \"serverName\": " jesc(sni) ", \"shortId\": " jesc(sid) ", \"spiderX\": " jesc(spx != "" ? spx : "/") "}" > f
    } else if (sec == "tls") {
        print "        \"tlsSettings\": {\"serverName\": " jesc(sni) ", \"fingerprint\": " jesc(fp != "" ? fp : "chrome") ", \"allowInsecure\": " (allow_ins == "true" || allow_ins == "1" ? "true" : "false") "}" > f
    }

    print "      }" > f
    if (is_probe) {
        print "    }" > f
        print "  ]" > f
    } else {
        print "    }," > f
        print "    {\"tag\": \"direct\", \"protocol\": \"freedom\"}" > f
        print "  ]," > f
        print "  \"routing\": {" > f
        print "    \"domainStrategy\": \"AsIs\"," > f
        print "    \"rules\": [" > f
        print "      {" > f
        print "        \"type\": \"field\"," > f
        print "        \"domain\": [" > f
        print "          \"domain:yandex.ru\", \"domain:yandex.net\", \"domain:yandex.com\"," > f
        print "          \"domain:yandex.by\", \"domain:yandex.kz\", \"domain:ya.ru\"," > f
        print "          \"domain:yastatic.net\", \"domain:kinopoisk.ru\", \"domain:edadeal.ru\"," > f
        print "          \"domain:auto.ru\", \"domain:avto.ru\"" > f
        print "        ]," > f
        print "        \"outboundTag\": \"direct\"" > f
        print "      }," > f
        print "      {" > f
        print "        \"type\": \"field\"," > f
        print "        \"ip\": [" > f
        print "          \"127.0.0.0/8\", \"10.0.0.0/8\", \"172.16.0.0/12\", \"192.168.0.0/16\", \"169.254.0.0/16\"," > f
        print "          \"5.255.192.0/18\", \"77.88.0.0/18\", \"87.250.224.0/19\", \"93.158.128.0/18\"," > f
        print "          \"95.108.128.0/17\", \"141.8.128.0/18\", \"178.154.128.0/17\", \"213.180.192.0/19\"" > f
        print "        ]," > f
        print "        \"outboundTag\": \"direct\"" > f
        print "      }" > f
        print "    ]" > f
        print "  }" > f
    }
    print "}" > f
    close(f)
}
BEGIN { count = 0 }
{
    line = $0
    sub(/\r$/, "", line)
    sub(/#.*$/, "", line)
    sub(/^vless:\/\//, "", line)

    at = index(line, "@")
    if (at <= 1) next
    uuid = urldecode(substr(line, 1, at - 1))
    rest = substr(line, at + 1)

    qpos = index(rest, "?")
    if (qpos > 0) {
        hostport = substr(rest, 1, qpos - 1)
        query = substr(rest, qpos + 1)
    } else {
        hostport = rest
        query = ""
    }
    sub(/\/.*$/, "", hostport)

    if (substr(hostport, 1, 1) == "[") {
        rb = index(hostport, "]")
        if (rb <= 2) next
        addr = substr(hostport, 2, rb - 2)
        port_s = substr(hostport, rb + 1)
        sub(/^:/, "", port_s)
    } else {
        col = index(hostport, ":")
        if (col <= 1) next
        addr = substr(hostport, 1, col - 1)
        port_s = substr(hostport, col + 1)
    }
    port = int(port_s)
    if (addr == "" || port <= 0 || port > 65535) next

    delete q
    nq = split(query, pairs, "&")
    for (i = 1; i <= nq; i++) {
        eq = index(pairs[i], "=")
        if (eq > 1) {
            k = substr(pairs[i], 1, eq - 1)
            v = urldecode(substr(pairs[i], eq + 1))
            q[k] = v
        }
    }

    net = (q["type"] != "" ? tolower(q["type"]) : "tcp")
    if (net == "raw") net = "tcp"
    sec = (q["security"] != "" ? tolower(q["security"]) : "none")
    enc = (q["encryption"] != "" ? q["encryption"] : "none")
    flow = q["flow"]
    p_path = q["path"]
    p_host = q["host"]
    p_mode = q["mode"]
    sni = q["sni"]
    fp = q["fp"]
    pbk = q["pbk"]
    sid = q["sid"]
    spx = q["spx"]
    svc = q["serviceName"]
    allow_ins = tolower(q["allowInsecure"])

    if (net != "tcp" && net != "xhttp" && net != "ws" && net != "grpc" && net != "httpupgrade") next
    if (sec != "reality" && sec != "tls" && sec != "none") next

    count++
    write_json(outdir "/full_" count ".json", 0, addr, port, uuid, enc, flow, net, sec, p_path, p_host, p_mode, sni, fp, pbk, sid, spx, svc, allow_ins)
    write_json(outdir "/probe_" count ".json", 1, addr, port, uuid, enc, flow, net, sec, p_path, p_host, p_mode, sni, fp, pbk, sid, spx, svc, allow_ins)
    printf "%d %d %s %s\n", count, port, net, sec > (outdir "/meta.txt")
}
'

[ -s "$TMP/meta.txt" ] || { log "no_supported_nodes"; exit 1; }

uptime_cs() {
    read -r u _ < /proc/uptime
    awk -v u="$u" 'BEGIN { split(u, a, "."); printf "%d", a[1]*100 + a[2] }'
}

BEST_I=""
BEST_MS=999999
BEST_META=""

while read -r idx port net sec; do
    "$XRAY" run -test -c "$TMP/full_${idx}.json" >/dev/null 2>&1 || continue
    "$XRAY" run -c "$TMP/probe_${idx}.json" >"$TMP/probe_${idx}.log" 2>&1 </dev/null &
    PROBE_PID=$!
    sleep 1
    t0=$(uptime_cs)
    out=$(env ALISA_VPN_REQUIRED=1 ALISA_PROXY_URL=socks5h://127.0.0.1:18089 LD_PRELOAD="$MARK" "$PROBE_BIN" vpn-health 2>/dev/null || true)
    t1=$(uptime_cs)
    kill "$PROBE_PID" 2>/dev/null || true
    wait "$PROBE_PID" 2>/dev/null || true
    PROBE_PID=""

    ms=$(( (t1 - t0) * 10 ))
    if printf '%s' "$out" | grep -q '"chatgpt_http_status":200'; then
        log "probe idx=$idx port=$port type=$net+$sec ok ms=$ms"
        if [ "$ms" -lt "$BEST_MS" ]; then
            BEST_MS=$ms
            BEST_I=$idx
            BEST_META="port=$port type=$net+$sec ms=$ms"
        fi
    else
        log "probe idx=$idx port=$port type=$net+$sec fail ms=$ms"
    fi
done < "$TMP/meta.txt"

if [ -z "$BEST_I" ]; then
    log "all_nodes_failed_keeping_current"
    exit 1
fi

NEW_SUM=$(sha256sum "$TMP/full_${BEST_I}.json" | awk '{print $1}')
OLD_SUM=""
[ -s "$CONF" ] && OLD_SUM=$(sha256sum "$CONF" | awk '{print $1}')

if [ "$NEW_SUM" = "$OLD_SUM" ]; then
    log "unchanged ($BEST_META)"
    exit 0
fi

[ -s "$CONF" ] && { cp -p "$CONF" "$PREV"; chmod 600 "$PREV"; }
cp "$TMP/full_${BEST_I}.json" "$CONF.tmp"
chmod 600 "$CONF.tmp"
mv "$CONF.tmp" "$CONF"
sync
log "updated ($BEST_META)"

if [ "$NO_RESTART" -eq 1 ]; then
    exit 10
fi

# Release lock FD before spawning long-lived vpn.sh watch daemon.
exec 8>&-

"$BASE/vpn.sh" stop >/dev/null 2>&1 || true
"$BASE/vpn.sh" start >/dev/null 2>&1
sleep 2
if ! env ALISA_VPN_REQUIRED=1 ALISA_PROXY_URL=socks5h://127.0.0.1:18081 LD_PRELOAD="$MARK" "$PROBE_BIN" vpn-health 2>/dev/null | grep -q '"chatgpt_http_status":200'; then
    log "post_restart_health_failed_rolling_back"
    if [ -s "$PREV" ]; then
        cp -p "$PREV" "$CONF"
        chmod 600 "$CONF"
        sync
        "$BASE/vpn.sh" stop >/dev/null 2>&1 || true
        "$BASE/vpn.sh" start >/dev/null 2>&1 || true
    fi
    exit 1
fi
exit 0
