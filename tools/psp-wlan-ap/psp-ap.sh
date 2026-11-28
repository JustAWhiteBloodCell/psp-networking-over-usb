#!/usr/bin/env bash
# 802.11b-only WPA2-PSK hotspot for the psp-wlan target (RISK-12, TEST-09).
# The PSP-1000 WLAN is 802.11b only, so this runs hostapd with hw_mode=b
# instead of a NetworkManager hotspot (NM cannot force 802.11b).
#
# Usage:  sudo [PSP_AP_PSK='8-63 chars'] ./psp-ap.sh [wlan-if] [uplink-if]
#         PSP_AP_PSK defaults to aaaaaaaa (test-only AP).
#         PSP_AP_SEC = mixed (default: WPA-TKIP + WPA2-AES) | wpa (WPA-TKIP)
#                      | wpa-aes (WPA-AES) | wpa2 (WPA2-AES) | open
#         PSP_AP_DEBUG=1 logs every frame hostapd receives (hostapd -dd).
#         The PSP lists WPA2-only networks as "Unsupported"; use mixed or wpa.
# Stop with Ctrl-C; the interface goes back to NetworkManager.
#
# Settings (record these on the PSP as network profile 1):
#   SSID PSP, channel 6, 802.11b, WPA-PSK (TKIP) via mixed mode, PMF off
#   Host 10.42.0.1/24, DHCP 10.42.0.10-10.42.0.100, NAT to uplink-if
set -euo pipefail

WLAN=${1:-wlx347de44fb0e7}
UPLINK=${2:-enp1s0}
SSID=${PSP_AP_SSID:-PSP}
CHANNEL=${PSP_AP_CHANNEL:-6}
HOST_IP=10.42.0.1
RUN=/run/psp-ap

[ "$(id -u)" = 0 ] || { echo "run with sudo" >&2; exit 1; }
PSP_AP_PSK=${PSP_AP_PSK:-aaaaaaaa}
SEC=${PSP_AP_SEC:-mixed}
case "$SEC" in mixed|wpa|wpa-aes|wpa2|open) ;; *) echo "PSP_AP_SEC must be mixed|wpa|wpa-aes|wpa2|open" >&2; exit 1 ;; esac
[ ${#PSP_AP_PSK} -ge 8 ] && [ ${#PSP_AP_PSK} -le 63 ] || { echo "PSP_AP_PSK must be 8-63 chars" >&2; exit 1; }
command -v hostapd >/dev/null || { echo "install hostapd: apt install hostapd" >&2; exit 1; }

cleanup() {
  set +e
  [ -f "$RUN/dnsmasq.pid" ] && kill "$(cat "$RUN/dnsmasq.pid")" 2>/dev/null
  [ -f "$RUN/hostapd.pid" ] && kill "$(cat "$RUN/hostapd.pid")" 2>/dev/null
  jobs -p | xargs -r kill 2>/dev/null
  sleep 0.5
  nft delete table ip psp_ap 2>/dev/null
  ip addr flush dev "$WLAN"
  nmcli dev set "$WLAN" managed yes
  rm -rf "$RUN"
}
if [ -e "$RUN" ]; then
  echo "$RUN exists: another psp-ap.sh is running or did not clean up. Stop it, or remove $RUN." >&2
  exit 1
fi
trap cleanup EXIT
trap 'exit 130' INT TERM

mkdir -p "$RUN"
chmod 700 "$RUN"

# Take the interface away from NetworkManager.
nmcli -t -f NAME,DEVICE con show --active | awk -F: -v d="$WLAN" '$2==d{print $1}' |
  while read -r c; do nmcli con down "$c"; done
nmcli dev set "$WLAN" managed no

# Wait for wpa_supplicant to let go of the interface, else hostapd fails with
# "nl80211: Could not configure driver mode". Force-remove it after 5 s.
wpas_path() {
  local p
  for p in $(busctl get-property fi.w1.wpa_supplicant1 /fi/w1/wpa_supplicant1 \
      fi.w1.wpa_supplicant1 Interfaces 2>/dev/null | grep -o '/fi/[^"]*'); do
    busctl get-property fi.w1.wpa_supplicant1 "$p" fi.w1.wpa_supplicant1.Interface Ifname \
      2>/dev/null | grep -q "\"$WLAN\"" && { echo "$p"; return; }
  done
}
for _ in $(seq 10); do [ -z "$(wpas_path)" ] && break; sleep 0.5; done
p=$(wpas_path)
if [ -n "$p" ]; then
  echo "removing $WLAN from wpa_supplicant"
  busctl call fi.w1.wpa_supplicant1 /fi/w1/wpa_supplicant1 fi.w1.wpa_supplicant1 RemoveInterface o "$p"
  sleep 0.5
fi

# Switch to AP type while down; hostapd brings the link up itself.
ip link set "$WLAN" down
iw dev "$WLAN" set type __ap || echo "warning: iw set type __ap failed; hostapd will try" >&2

cat >"$RUN/hostapd.conf" <<EOF
interface=$WLAN
driver=nl80211
ssid=$SSID
hw_mode=b
channel=$CHANNEL
ieee80211n=0
ieee80211ac=0
# The PSP marks all four 11b rates as basic; hostapd's default is 1 and 2 only.
supported_rates=10 20 55 110
basic_rates=10 20 55 110
wmm_enabled=0
auth_algs=1
ignore_broadcast_ssid=0
EOF
case "$SEC" in
  mixed) printf '%s\n' wpa=3 wpa_key_mgmt=WPA-PSK wpa_pairwise=TKIP rsn_pairwise=CCMP ;;
  wpa)   printf '%s\n' wpa=1 wpa_key_mgmt=WPA-PSK wpa_pairwise=TKIP ;;
  wpa-aes) printf '%s\n' wpa=1 wpa_key_mgmt=WPA-PSK wpa_pairwise=CCMP ;;
  wpa2)  printf '%s\n' wpa=2 wpa_key_mgmt=WPA-PSK rsn_pairwise=CCMP ;;
  open)  printf '%s\n' wpa=0 ;;
esac >>"$RUN/hostapd.conf"
[ "$SEC" = open ] || printf '%s\n' ieee80211w=0 "wpa_passphrase=$PSP_AP_PSK" >>"$RUN/hostapd.conf"
chmod 600 "$RUN/hostapd.conf"

# hostapd first: it brings the link up in AP mode; then IP, DHCP, NAT.
: >"$RUN/hostapd.log"
HAPD_DEBUG=()
[ -n "${PSP_AP_DEBUG:-}" ] && HAPD_DEBUG=(-dd -t)   # log every received mgmt frame
hostapd "${HAPD_DEBUG[@]}" -B -P "$RUN/hostapd.pid" -f "$RUN/hostapd.log" "$RUN/hostapd.conf" || {
  echo "hostapd failed:" >&2; cat "$RUN/hostapd.log" >&2; exit 1; }

ip addr flush dev "$WLAN"
ip addr add "$HOST_IP/24" dev "$WLAN"

dnsmasq --conf-file=/dev/null --no-hosts --bind-interfaces \
  --interface="$WLAN" --except-interface=lo --listen-address="$HOST_IP" \
  --dhcp-range=10.42.0.10,10.42.0.100,12h \
  --dhcp-leasefile="$RUN/leases" --pid-file="$RUN/dnsmasq.pid" \
  --log-dhcp --log-facility="$RUN/dnsmasq.log"

sysctl -qw net.ipv4.ip_forward=1
nft -f - <<EOF
table ip psp_ap {
  chain post { type nat hook postrouting priority srcnat; oifname "$UPLINK" ip saddr 10.42.0.0/24 masquerade; }
}
EOF

echo "AP '$SSID' on $WLAN, ch $CHANNEL, 802.11b, security $SEC. Logs: $RUN/{hostapd,dnsmasq}.log. Ctrl-C to stop."
tail -n +1 -F "$RUN/hostapd.log" "$RUN/dnsmasq.log" &
wait $!
