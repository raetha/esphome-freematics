#!/bin/sh
# Runs ESPHome's real modem component against a simulated module, on this machine:
#   tests/esphome_modem/run.sh <esphome checkout> [<define>...]
# CASE_RESTART, CASE_REDIAL and CASE_OFF add the scenarios for requests 12, 13 and 14 (add
# USE_MODEM_POWER_OFF with the last), USE_MODEM_POWER_KEY those for 01. VERBOSE=1 prints its log.
# Not in CI: it checks ESPHome's code, on the branches of docs/esphome-requests/10-14-pr.md.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$1
shift
defines="-DUSE_ESP32 -DUSE_MODEM_SEND_AT"
for d in "$@"; do defines="$defines -D$d"; done
out=$(mktemp)
modem=$root/esphome/components/modem
# shellcheck disable=SC2086
g++ -std=gnu++20 -g -w -fsanitize=address,undefined $defines -I"$here/stubs" -I"$root" -I"$here" \
  "$here/sim.cpp" "$modem/modem_component.cpp" "$modem/at_reply.cpp" -o "$out"
ASAN_OPTIONS=detect_leaks=0 "$out" ${VERBOSE:+-v}
rm -f "$out"
