#!/bin/sh
# Open Wi-Fi AP rescue mode on p2p0 when no Wi-Fi network is configured.
AP_PID=/var/run/rescue-ap.pid
DHCP_PID=/var/run/rescue-dhcpd.pid
WPA_CONF=/bkupgrade/data/wpa_supplicant.conf
AP_CONF=/etc/rescue-ap.conf

need_rescue() {
    [ -f /tmp/force-rescue-ap ] && return 0
    ! grep -q '^[[:space:]]*network=' "$WPA_CONF" 2>/dev/null
}

kill_pidfile() {
    [ -r "$1" ] || return 0
    read -r pid < "$1" 2>/dev/null || pid=""
    case "$pid" in ''|*[!0-9]*) ;; *)
        kill "$pid" 2>/dev/null || true
        sleep 1
        kill -0 "$pid" 2>/dev/null && kill -9 "$pid" 2>/dev/null || true
        ;;
    esac
    rm -f "$1"
}

stop() {
    kill_pidfile "$DHCP_PID"
    killall rescue-dhcpd 2>/dev/null || true
    kill_pidfile "$AP_PID"
    killall -q hostapd 2>/dev/null || true
    ifconfig p2p0 0.0.0.0 down 2>/dev/null || true
}

start() {
    stop
    i=0
    while [ ! -e /sys/class/net/p2p0 ] && [ "$i" -lt 15 ]; do
        sleep 1
        i=$((i + 1))
    done
    [ -e /sys/class/net/p2p0 ] || { echo "p2p0 not ready"; return 1; }
    mkdir -p /var/run
    ifconfig p2p0 10.10.10.1 netmask 255.255.255.0 up
    /usr/sbin/hostapd -B -P "$AP_PID" -f /tmp/rescue-hostapd.log "$AP_CONF"
    /usr/sbin/rescue-dhcpd p2p0 10.10.10.1 >/tmp/rescue-dhcpd.log 2>&1 &
    echo "$!" > "$DHCP_PID"
}

watch() {
    need_rescue || exit 0
    trap 'stop; exit 0' HUP INT TERM
    start || exit 1
    while sleep 5; do
        if ! pidof adbd >/dev/null 2>&1; then
            mkdir -p /data/quasar
            touch /data/quasar/activate_adb_quasmodrom /data/quasar/activate_network_adb 2>/dev/null || true
            /system/vendor/quasar/activate_adb.sh check >/dev/null 2>&1 || true
        fi
        if ! need_rescue; then
            stop
            exit 0
        fi
    done
}

status() {
    ap_state="stopped"
    dhcp_state="stopped"
    if [ -r "$AP_PID" ] && kill -0 "$(cat "$AP_PID" 2>/dev/null)" 2>/dev/null; then
        ap_state="running($(cat "$AP_PID"))"
    fi
    if [ -r "$DHCP_PID" ] && kill -0 "$(cat "$DHCP_PID" 2>/dev/null)" 2>/dev/null; then
        dhcp_state="running($(cat "$DHCP_PID"))"
    fi
    echo "hostapd=$ap_state rescue-dhcpd=$dhcp_state"
    ifconfig p2p0 2>/dev/null | grep -E 'inet addr|UP ' || echo "p2p0=down"
}

case "${1:-}" in
start) start ;;
stop) stop ;;
watch) watch ;;
status) status ;;
*) echo "Usage: $0 {start|stop|watch|status}"; exit 1 ;;
esac
