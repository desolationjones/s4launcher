#!/bin/sh
# region.sh: the S-4's Wi-Fi country (regulatory domain).
#
#   region.sh apply [CC]   load regulatory.db and set CC (default: the country= line of the Wi-Fi config)
#   region.sh band         keep the Wi-Fi chip on 2.4 GHz while a saved network is limited to it, else allow any band.
#                          The chip chooses the band itself and ignores the network's freq_list, so this is for all
#                          networks at once.
#   region.sh get          the country the kernel uses now ("00" = world rules)
#
# The S-4 has no regulatory.db, so the kernel ignores the Wi-Fi config's country and uses world rules (no 5 GHz on
# most channels). This loads the signed copy in regdb/ by pointing the kernel's firmware search path at it for the
# moment of the load, then sets the country. Run at boot by S20wifi-region, before wpa_supplicant starts.
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
APP=$(cd "$(dirname "$0")" && pwd)
FWPATH=/sys/module/firmware_class/parameters/path

conf_country() {
  c=$(WIFI_CONF=${WIFI_CONF:-} sh "$APP/wifi.sh" conf 2>/dev/null)
  [ -f "$c" ] || c=/persistent/wpa_supplicant.conf
  sed -n 's/^[[:space:]]*country=\([A-Za-z][A-Za-z]\).*/\1/p' "$c" 2>/dev/null | head -n 1 | tr a-z A-Z
}

band() {
  ip link set wlan0 up 2>/dev/null  # the driver sets the chip's defaults when the interface first comes up
  if sh "$APP/wifi.sh" bands 2>/dev/null | grep -q '^2\.4'; then "$APP/s4-regdom" band 2.4; else "$APP/s4-regdom" band any; fi
}

case "$1" in
  band)
    band
    ;;
  apply)
    band
    cc=${2:-$(conf_country)}
    if [ -w "$FWPATH" ] && [ -f "$APP/regdb/regulatory.db" ]; then
      old=$(cat "$FWPATH")
      printf '%s' "$APP/regdb" >"$FWPATH"
      "$APP/s4-regdom" reload >/dev/null 2>&1; r=$?
      printf '%s' "$old" >"$FWPATH"
      [ $r = 0 ] || echo "region: could not load regulatory.db" >&2
    fi
    [ -n "$cc" ] || { echo "region: no country set"; exit 0; }
    "$APP/s4-regdom" set "$cc" || exit 1
    sleep 1
    echo "region: $("$APP/s4-regdom" get)"
    ;;
  get)
    "$APP/s4-regdom" get
    ;;
  *)
    sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
    exit 2
    ;;
esac
