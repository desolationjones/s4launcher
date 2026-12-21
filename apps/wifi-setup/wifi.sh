#!/bin/sh
# wifi.sh: Wi-Fi networks in the S-4's wpa_supplicant config (/persistent/wpa_supplicant.conf).
# Used by the Wireless Setup app and by the USB installer.
#
#   wifi.sh add SSID [hidden]   password from $WIFI_PASS (empty = open network), country from $WIFI_COUNTRY.
#                               Replaces any saved network with that SSID. Prints "changed" or "unchanged".
#   wifi.sh forget SSID         removes every network block for SSID
#   wifi.sh saved               saved SSIDs, one per line
#   wifi.sh band SSID any|2.4   which band a saved network may use (2.4 = 2.4 GHz only); kept by "add"
#   wifi.sh bands               "band<TAB>ssid" for each saved network limited to a band
#   wifi.sh apply               makes wpa_supplicant re-read the config
#   wifi.sh scan                "signal<TAB>flags<TAB>ssid" per visible network, strongest first
#   wifi.sh status              "state ssid ip" of wlan0
#   wifi.sh conf                the config file's path
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
IFACE=${WIFI_IFACE:-wlan0}

conf_path() {
  [ -n "$WIFI_CONF" ] && { echo "$WIFI_CONF"; return; }
  c=$(ps 2>/dev/null | grep '[w]pa_supplicant' | sed -n 's/.* -c *\([^ ]*\).*/\1/p' | head -n 1)
  [ -n "$c" ] && [ -f "$c" ] && { echo "$c"; return; }
  echo /persistent/wpa_supplicant.conf
}
CONF=$(conf_path)

hex() { printf '%s' "$1" | od -An -tx1 | tr -d ' \n'; }

# wpa_cli prints SSIDs escaped (\\, \", \xNN for any byte outside printable ASCII, so an iPhone's
# "Name’s iPhone" arrives as Name\xe2\x80\x99s iPhone). This awk function gives back the real bytes;
# control characters stay escaped so they can't break the tab-separated output.
UNESC='function unesc(s,   o, i, c, n, v) {
  o = ""
  for (i = 1; i <= length(s); i++) {
    c = substr(s, i, 1)
    if (c != "\\" || i == length(s)) { o = o c; continue }
    n = substr(s, i + 1, 1)
    if (n == "x" && substr(s, i + 2, 2) ~ /^[0-9a-fA-F][0-9a-fA-F]$/) {
      v = ("0x" substr(s, i + 2, 2)) + 0
      if (v >= 32 && v != 127) { o = o sprintf("%c", v); i += 3; continue }
      o = o substr(s, i, 4); i += 3; continue
    }
    if (n == "\\" || n == "\"") { o = o n; i++; continue }
    o = o c
  }
  return o
}'

# ssid line as written in the config: quoted when plain, hex otherwise
ssid_line() {
  case "$1" in
    *'"'* | *'\'*) printf 'ssid=%s' "$(hex "$1")" ;;
    *) printf 'ssid="%s"' "$1" ;;
  esac
}

# blocks FILE SSID MODE: MODE=drop prints FILE without the SSID's network blocks (and their marker
# comments); MODE=keep prints only those blocks
blocks() {
  awk -v q="ssid=\"$2\"" -v h="ssid=$(hex "$2")" -v mode="$3" '
    function flush(   i, match_) {
      match_ = 0
      for (i = 1; i <= n; i++) { t = buf[i]; gsub(/^[ \t]+|[ \t\r]+$/, "", t); if (t == q || t == h) match_ = 1 }
      if ((mode == "drop") != match_) { if (mode == "drop") printf "%s", pre; for (i = 1; i <= n; i++) print buf[i] }
      dropped = match_; pre = ""; n = 0
    }
    inb { buf[++n] = $0; if ($0 ~ /^[ \t]*\}/) { inb = 0; flush() } next }
    /^[ \t]*network[ \t]*=[ \t]*\{/ { inb = 1; n = 0; buf[++n] = $0; next }
    /^# >>> / { pre = pre $0 "\n"; next }
    /^# <<< / { if (!dropped && mode == "drop") print; dropped = 0; next }
    { if (mode == "drop") { printf "%s", pre; print } pre = ""; dropped = 0 }
    END { if (mode == "drop") printf "%s", pre }' "$1"
}

# 2.4 GHz only: wpa_supplicant's freq_list limits a network to these channels (1-14), for routers whose 5 GHz radio
# misbehaves with a device (on one router it passed no multicast between its clients, so Ableton Link found no peers)
FREQ24="2412 2417 2422 2427 2432 2437 2442 2447 2452 2457 2462 2467 2472 2484"

# with_freq FREQS: the network block on stdin with its freq_list replaced by FREQS (empty: removed)
with_freq() {
  awk -v f="$1" '/^[ \t]*freq_list=/ { next } /^[ \t]*\}/ && f != "" { printf "\tfreq_list=%s\n", f } { print }'
}

build_block() {  # SSID HIDDEN
  echo "network={"
  printf '\t%s\n' "$(ssid_line "$1")"
  [ "$2" = 1 ] && printf '\tscan_ssid=1\n'
  if [ -z "$WIFI_PASS" ]; then
    printf '\tkey_mgmt=NONE\n'
  else
    psk=$(wpa_passphrase "$1" "$WIFI_PASS" 2>/dev/null | sed -n 's/^[[:space:]]*psk=\([0-9a-fA-F]\{64\}\)$/\1/p')
    [ -n "$psk" ] || { echo "the password must be 8 to 63 characters" >&2; return 1; }
    printf '\tpsk=%s\n\tkey_mgmt=WPA-PSK\n' "$psk"
  fi
  printf '\tpriority=100\n'
  echo "}"
}

write_conf() {  # TMPFILE: write through (keeps the file's mount/permissions), back up the original once
  [ -f "$CONF.launcher.bak" ] || cp -p "$CONF" "$CONF.launcher.bak" 2>/dev/null
  cat "$1" >"$CONF" && chmod 600 "$CONF" 2>/dev/null
  sync
}

case "$1" in
  add)
    ssid=$2; hidden=${3:-0}; [ "$hidden" = hidden ] && hidden=1
    [ -n "$ssid" ] || { echo "usage: wifi.sh add SSID [hidden]" >&2; exit 2; }
    [ -f "$CONF" ] || printf 'ctrl_interface=/run/wpa_supplicant\nupdate_config=1\n' >"$CONF"
    block=$(build_block "$ssid" "$hidden") || exit 1
    current=$(blocks "$CONF" "$ssid" keep)
    freq=$(printf '%s\n' "$current" | sed -n 's/^[[:space:]]*freq_list=//p' | head -n 1)
    [ -n "$freq" ] && block=$(printf '%s\n' "$block" | with_freq "$freq")
    if [ "$current" = "$block" ] && { [ -z "$WIFI_COUNTRY" ] || grep -q '^[[:space:]]*country=' "$CONF"; }; then
      echo unchanged; exit 0
    fi
    tmp=/tmp/wifi.$$
    blocks "$CONF" "$ssid" drop >"$tmp" || exit 1
    if [ -n "$WIFI_COUNTRY" ] && ! grep -q '^[[:space:]]*country=' "$tmp"; then
      { echo "country=$WIFI_COUNTRY"; cat "$tmp"; } >"$tmp.2" && mv "$tmp.2" "$tmp"
    fi
    grep -q '^[[:space:]]*ctrl_interface=' "$tmp" || { { echo "ctrl_interface=/run/wpa_supplicant"; cat "$tmp"; } >"$tmp.2" && mv "$tmp.2" "$tmp"; }
    [ -s "$tmp" ] && [ "$(tail -c 1 "$tmp" | od -An -c | tr -d ' ')" != '\n' ] && echo >>"$tmp"
    printf '%s\n' "$block" >>"$tmp"
    write_conf "$tmp" || { rm -f "$tmp"; echo "cannot write $CONF" >&2; exit 1; }
    rm -f "$tmp"
    echo changed
    ;;
  forget)
    [ -n "$2" ] || { echo "usage: wifi.sh forget SSID" >&2; exit 2; }
    tmp=/tmp/wifi.$$
    blocks "$CONF" "$2" drop >"$tmp" && write_conf "$tmp"
    rm -f "$tmp"
    ;;
  saved)
    awk '/^[ \t]*ssid=/ { s = $0; sub(/^[ \t]*ssid=/, "", s); sub(/[ \t\r]+$/, "", s)
      if (s ~ /^".*"$/) print substr(s, 2, length(s) - 2)
      else { o = ""; for (i = 1; i < length(s); i += 2) o = o sprintf("%c", ("0x" substr(s, i, 2)) + 0); print o } }' "$CONF" | sort -u
    ;;
  conf)
    echo "$CONF"
    ;;
  band)
    ssid=$2
    case "$3" in any) freq= ;; 2.4) freq=$FREQ24 ;; *) echo "usage: wifi.sh band SSID any|2.4" >&2; exit 2 ;; esac
    current=$(blocks "$CONF" "$ssid" keep)
    [ -n "$current" ] || { echo "$ssid is not saved" >&2; exit 1; }
    block=$(printf '%s\n' "$current" | with_freq "$freq")
    [ "$block" = "$current" ] && { echo unchanged; exit 0; }
    tmp=/tmp/wifi.$$
    blocks "$CONF" "$ssid" drop >"$tmp" || exit 1
    [ -s "$tmp" ] && [ "$(tail -c 1 "$tmp" | od -An -c | tr -d ' ')" != '\n' ] && echo >>"$tmp"
    printf '%s\n' "$block" >>"$tmp"
    write_conf "$tmp" || { rm -f "$tmp"; echo "cannot write $CONF" >&2; exit 1; }
    rm -f "$tmp"
    echo changed
    ;;
  bands)
    awk '/^[ \t]*network[ \t]*=/ { s = ""; b = "" }
      /^[ \t]*ssid=/ { s = $0; sub(/^[ \t]*ssid=/, "", s); sub(/[ \t\r]+$/, "", s)
        if (s ~ /^".*"$/) s = substr(s, 2, length(s) - 2)
        else { o = ""; for (i = 1; i < length(s); i += 2) o = o sprintf("%c", ("0x" substr(s, i, 2)) + 0); s = o } }
      /^[ \t]*freq_list=/ { b = ($0 ~ /=24/ && $0 !~ / 5[0-9][0-9][0-9]/) ? "2.4" : "custom" }
      /^[ \t]*\}/ { if (s != "" && b != "") print b "\t" s; s = ""; b = "" }' "$CONF"
    ;;
  apply)
    rfkill unblock wifi 2>/dev/null
    [ -x "$(dirname "$0")/s4-regdom" ] && sh "$(dirname "$0")/region.sh" apply >/dev/null 2>&1
    if wpa_cli -i "$IFACE" reconfigure >/dev/null 2>&1; then echo "reconfigured"
    else (ifdown "$IFACE"; ifup "$IFACE") >/dev/null 2>&1 && echo "restarted $IFACE"; fi
    ;;
  scan)
    wpa_cli -i "$IFACE" scan >/dev/null 2>&1
    sleep "${WIFI_SCAN_WAIT:-3}"
    wpa_cli -i "$IFACE" scan_results 2>/dev/null | awk -F'\t' "$UNESC"'
      NR > 1 && $5 != "" { print $3 "\t" $4 "\t" unesc($5) }' |
      sort -t "$(printf '\t')" -k1,1nr | awk -F'\t' '!seen[$3]++'
    ;;
  status)
    st=$(wpa_cli -i "$IFACE" status 2>/dev/null)
    state=$(echo "$st" | sed -n 's/^wpa_state=//p'); ssid=$(echo "$st" | awk "$UNESC"' sub(/^ssid=/, "") { print unesc($0) }')
    ip=$(ip -4 addr show "$IFACE" 2>/dev/null | awk '/inet /{ sub(/\/.*/, "", $2); print $2; exit }')
    printf '%s\t%s\t%s\n' "${state:-DOWN}" "$ssid" "$ip"
    ;;
  *)
    sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
