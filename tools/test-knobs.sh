#!/bin/sh
# Installs and removes the encoder curves in every order (standalone patch, Launcher app, both) with the real installers,
# in throwaway containers with a stand-in for the S-4's files.
#   tools/make-usb.sh; tools/make-knobs.sh; tools/test-knobs.sh [LAUNCHER_USB_DIR [OLDER_LAUNCHER_USB_DIR [STOCK_S30s4]]]
if [ "$1" != --inside ]; then
  cd "$(dirname "$0")/.." || exit 1
  abs() { (cd "$(dirname "$1")" && echo "$(pwd)/$(basename "$1")"); }
  NEW=$(abs "${1:-dist/launcher-usb}"); OLD=${2:+$(abs "$2")}; STOCK=$(abs "${3:-scripts/S30s4.stock}")
  T=$(mktemp -d) || exit 1  # the folders given must be ones Docker can see (macOS: under the home folder)
  for t in patch app patch_app app_patch purge_patch_first purge_app_first old newer bad; do
    [ $t = old ] && [ -z "$OLD" ] && { echo "old: skipped (no older Launcher given)"; continue; }
    docker run --rm -v "$(pwd)":/src:ro -v "$NEW":/new:ro -v "${OLD:-$NEW}":/old:ro -v "$STOCK":/stock:ro s4launcher-build:trixie \
      sh /src/tools/test-knobs.sh --inside $t >"$T/$t" 2>&1 || echo "FAILED: exit status of $t" >>"$T/$t" &
  done
  wait
  cat "$T"/*
  n=$(cat "$T"/* | grep -c FAILED); echo "$(cat "$T"/* | grep -c '^ok') checks passed, $n failed"
  rm -r "$T"
  [ "$n" = 0 ]; exit
fi

I=/etc/init.d/S30s4
mkdir -p /etc/init.d /stick /data
printf '#!/bin/sh\necho "$LD_PRELOAD" >/tmp/preload\n' >/usr/bin/S4-service
printf '#!/bin/sh\nexit 1\n' >/usr/bin/ctrl-button-check
printf '#!/bin/sh\nexit 0\n' >/usr/bin/S4
chmod +x /usr/bin/S4-service /usr/bin/S4 /usr/bin/ctrl-button-check
cp /stock $I; chmod 755 $I; cp $I /stock.copy

ok() { m=$1; shift; if "$@"; then echo "ok   $T: $m"; else echo "FAILED $T: $m"; sed 's/^/       /' /tmp/out; fi; }
no() { ! "$@"; }
is() { [ "$1" = "$2" ] || { echo "       '$1' is not '$2'"; false; }; }
stick() {  # stick install|uninstall [SED]: plug in the patch's drive, its s4diagnostics edited with SED
  rm -rf /stick/*; cp -R "/src/dist/encoder-curves/$1/." /stick/
  [ -n "$2" ] && sed -i "$2" /stick/s4diagnostics
  sh /stick/s4diagnostics >/tmp/out 2>&1
}
launcher() {  # launcher /new|/old
  rm -rf /stick/*; mkdir -p /stick/launcher/apps
  for f in "$1"/launcher/*; do case $f in */apps | */SHA256SUMS) ;; *) cp -R "$f" /stick/launcher/ ;; esac; done
  cp -R "$1/launcher/apps/factory" "$1/launcher/apps/hotkeys" /stick/launcher/apps/
  sh /stick/launcher/install.sh >/tmp/out 2>&1
}
preload() {  # what the S-4 app gets at the next start
  rm -f /tmp/preload
  if grep -q LAUNCHER_INIT $I; then
    sh -c "$(sed -n 's/^# exec: //p' /opt/launcher/apps/factory/app.sh)" >/dev/null 2>&1
  else sh $I start >/dev/null 2>&1; fi
  i=0; while [ ! -f /tmp/preload ] && [ $i -lt 30 ]; do sleep 0.1; i=$((i + 1)); done
  sed 's/ *$//' /tmp/preload
}
K=/opt/s4-knobs
conf() { sed -n "s/^$1 = //p" $K/knobs.conf; }
stock() { cmp -s $I /stock.copy; }
P='on 0.7 16 8 30 40'; M='on 1 6 8 30 25'; LIB=$K/libs4knobs.so; HOOK=/opt/launcher/lib/libs4hook.so
pkg() { APP=1 /opt/launcher/bin/launcher-pkg "$@" >/tmp/out 2>&1; }

T=$2
case "$T" in
patch)
  ok "installs" stick install; ok "S-4 app loads it" is "$(preload)" $LIB
  ok "preferred numbers" is "$(conf params) $(conf main)" "$P $M"
  ok "again" stick install; ok "one start-up line" is "$(grep -c s4-knobs: $I)" 1
  ok "new numbers, main blank" stick install "s/^MAIN_FEEL='[^']*'/MAIN_FEEL=''/; s/^PARAM_FEEL='[^']*'/PARAM_FEEL=' 1  2 3 4 5 '/"
  ok "saved" is "$(conf params), $(conf main)" "on 1 2 3 4 5, off 1 6 8 30 25"
  ok "uninstalls" stick uninstall; ok "S30s4 as shipped" stock; ok "nothing left" no test -e $K
  ok "app starts without it" is "$(preload)" ""; ok "uninstalling twice" stick uninstall ;;
app)
  ok "Launcher installs" launcher /new; ok "off at first" is "$(conf params), $(conf main)" "off 0.7 16 8 30 40, off 1 6 8 30 25"
  ok "loaded first" is "$(preload)" "$LIB $HOOK"
  sh $K/s4-knobs set params "1 2 3 4 5"; pkg install /new/launcher/apps/hotkeys
  ok "an update keeps the numbers" is "$(conf params)" "on 1 2 3 4 5"
  ok "patch uninstaller" stick uninstall; ok "turns curves off" is "$(conf params), $(conf main)" "off 1 2 3 4 5, off 1 6 8 30 25"
  ok "app still has its library" test -f $LIB
  ok "app removed" pkg remove hotkeys; ok "nothing left" no test -e $K; ok "S-4 app without it" is "$(preload)" "" ;;
patch_app)
  ok "patch" stick install "s/^PARAM_FEEL='[^']*'/PARAM_FEEL='1 2 3 4 5'/"; ok "Launcher" launcher /new
  ok "numbers kept" is "$(conf params), $(conf main)" "on 1 2 3 4 5, $M"; ok "loaded once" is "$(preload)" "$LIB $HOOK"
  ok "app removed" pkg remove hotkeys; ok "patch still works" is "$(preload)" "$LIB"; ok "with its numbers" is "$(conf main)" "$M"
  ok "patch removed" stick uninstall; ok "nothing left" no test -e $K
  ok "Launcher removed" sh /opt/launcher/uninstall.sh --purge; ok "S30s4 as shipped" stock ;;
app_patch)
  ok "Launcher" launcher /new; ok "patch" stick install; ok "patch's numbers" is "$(conf params) $(conf main)" "$P $M"
  ok "loaded once" is "$(preload)" "$LIB $HOOK"; ok "no extra link" no test -e /opt/launcher/hooks/libs4knobs.so
  ok "patch removed" stick uninstall; ok "off, app keeps the library" is "$(conf params) $(ls $LIB)" "off 0.7 16 8 30 40 $LIB"
  sh $K/s4-knobs set params on; ok "can be turned on again" is "$(conf params)" "$P" ;;
purge_patch_first)
  ok "patch" stick install; ok "Launcher" launcher /new; ok "Launcher removed" sh /opt/launcher/uninstall.sh --purge
  ok "patch still works" is "$(preload)" "$LIB"; ok "patch removed" stick uninstall; ok "S30s4 as shipped" stock; ok "nothing left" no test -e $K ;;
purge_app_first)
  ok "Launcher" launcher /new; ok "patch" stick install; ok "Launcher removed" sh /opt/launcher/uninstall.sh --purge
  ok "patch still works" is "$(preload)" "$LIB"; ok "patch removed" stick uninstall; ok "S30s4 as shipped" stock; ok "nothing left" no test -e $K
  launcher /new; rm -rf /opt/launcher; cp /stock.copy $I  # a Launcher that was removed by hand
  ok "uninstaller cleans up after it" stick uninstall; ok "nothing left then" no test -e $K ;;
old)
  ok "older Launcher" launcher /old; ok "patch" stick install; ok "loaded" is "$(preload)" "$HOOK /opt/launcher/hooks/libs4knobs.so"
  ok "Launcher updated" launcher /new; ok "loaded first" is "$(preload | cut -d' ' -f1,2)" "$LIB $HOOK"; ok "numbers kept" is "$(conf main)" "$M"
  ok "patch removed" stick uninstall; ok "no link left" no test -e /opt/launcher/hooks/libs4knobs.so
  rm -rf /opt $I; cp /stock.copy $I
  ok "patch, then older Launcher" stick install; launcher /old; stick install; ok "drive plugged in again" is "$(preload)" "$HOOK /opt/launcher/hooks/libs4knobs.so"
  ok "patch removed again" stick uninstall; ok "app without it" is "$(preload)" "$HOOK"; ok "nothing left" no test -e $K ;;
newer)
  ok "Launcher" launcher /new; echo 1.10.0 >$K/VERSION; echo newer >$LIB; stick install
  ok "a newer library is kept" is "$(cat $K/VERSION $LIB | tr '\n' ' ')" "1.10.0 newer "; ok "numbers still set" is "$(conf params)" "$P"
  echo 0.9.0 >$K/VERSION; stick install; ok "an older one is replaced" is "$(cat $K/VERSION)" "$(cat /src/knobs/VERSION)"
  ok "it's the real one" cmp -s $LIB /src/dist/encoder-curves/install/encoder-curves/libs4knobs.so ;;
bad)
  for v in '1 2 3' '1 2 30 4 5' '1 2 3 4 56' '0 2 3 4 5' '1 2 3 4 x' '1 2 3 4 5 6' '-1 2 3 4 5' '$(touch /tmp/x) 2 3 4 5'; do
    ok "refuses '$v'" no stick install "s|^PARAM_FEEL='[^']*'|PARAM_FEEL='$v'|"; done
  ok "nothing changed" stock; ok "nothing installed" no test -e $K
  rm -rf /stick/*; cp -R /src/dist/encoder-curves/install/. /stick/; echo x >>/stick/encoder-curves/libs4knobs.so
  ok "refuses damaged files" no sh /stick/s4diagnostics; ok "nothing installed then" no test -e $K
  ok "Windows line ends in the numbers" stick install "s/^\(PARAM_FEEL='[^']*\)'.*/\1\r'/"; ok "saved clean" is "$(conf params)" "$P"
  ok "both blank" stick install "s/_FEEL='[^']*'/_FEEL=''/"; ok "both off" is "$(conf params), $(conf main)" "off 0.7 16 8 30 40, off 1 6 8 30 25" ;;
esac
