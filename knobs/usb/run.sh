#!/bin/sh
# Started by the s4diagnostics file at the root of the drive, which the S-4 runs with its app stopped. The S-4 starts
# its app again afterwards. Log: encoder-curves.log on the drive.
PKG=$(cd "$(dirname "$0")" && pwd)
LOG=$(dirname "$PKG")/encoder-curves.log
export PATH=/usr/sbin:/usr/bin:/sbin:/bin:$PATH
( : >>"$LOG" ) 2>/dev/null || LOG=/tmp/encoder-curves.log
log() { echo "$(date '+%Y-%m-%d %H:%M:%S') $*" | tee -a "$LOG"; }
run() {  # run CMD...: into the log, with its exit status
  out=$("$@" 2>&1); r=$?
  [ -n "$out" ] && echo "$out" | while IFS= read -r l; do log "  $l"; done
  return $r
}
finish() {  # finish CODE MESSAGE: log it, and show it on the S-4's screen for a few seconds
  log "RESULT: $2"
  sync
  if [ -z "$PREFIX" ] && command -v S4-splash >/dev/null 2>&1; then
    { echo "$2"; sleep "$([ "$1" = 0 ] && echo 3 || echo 8)"; } | S4-splash >/dev/null 2>&1 &
    p=$!; i=0  # never wait for the screen for long
    while kill -0 $p 2>/dev/null && [ $i -lt 12 ]; do sleep 1; i=$((i + 1)); done
    kill $p 2>/dev/null
  fi
  exit "$1"
}
clean() { echo "$1" | tr -d '\r' | tr -s ' \t' ' ' | sed 's/^ //; s/ $//'; }

log "==== Encoder curves $(cat "$PKG/VERSION" 2>/dev/null): $1 ===="
if [ "$(uname -m)" != aarch64 ] || [ ! -x "$PREFIX/usr/bin/S4-service" ]; then finish 1 "This does not look like an S-4: nothing changed"; fi
( cd "$PKG" && sha256sum -c SHA256SUMS >/dev/null 2>&1 ) || finish 1 "Files on the USB drive are damaged or missing: nothing changed. Copy them again"

if [ "$1" = uninstall ]; then
  run sh "$PKG/s4-knobs" reset || finish 1 "Encoder curves: uninstalling failed. See encoder-curves.log"
  if [ -d "$PREFIX/opt/s4-knobs" ]; then
    finish 0 "Encoders are back to the S-4's own feel. Turn curves on again in Hotkeys and Encoders"
  fi
  finish 0 "Encoder curves removed. Encoders are back to the S-4's own feel"
fi

MAIN_FEEL=$(clean "$MAIN_FEEL"); PARAM_FEEL=$(clean "$PARAM_FEEL")
# both are checked before anything is changed
[ -z "$MAIN_FEEL" ] || sh "$PKG/s4-knobs" check "$MAIN_FEEL" || finish 1 "Check MAIN_FEEL in s4diagnostics ('$MAIN_FEEL'): nothing changed"
[ -z "$PARAM_FEEL" ] || sh "$PKG/s4-knobs" check "$PARAM_FEEL" || finish 1 "Check PARAM_FEEL in s4diagnostics ('$PARAM_FEEL'): nothing changed"
run sh "$PKG/s4-knobs" install patch || finish 1 "Encoder curves: installing failed. See encoder-curves.log"
run sh "$PREFIX/opt/s4-knobs/s4-knobs" set main "${MAIN_FEEL:-off}" &&
  run sh "$PREFIX/opt/s4-knobs/s4-knobs" set params "${PARAM_FEEL:-off}" || finish 1 "Encoder curves: could not save the numbers. See encoder-curves.log"
run sh "$PREFIX/opt/s4-knobs/s4-knobs" status
finish 0 "Encoder curves installed. Main: ${MAIN_FEEL:-S-4 original}. Parameters: ${PARAM_FEEL:-S-4 original}"
