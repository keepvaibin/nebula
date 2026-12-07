#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The iOS app's start in the Simulator: install, a start check of 900 frames with the touch test steps, a screenshot, and
# the app's own log read from its container. No sudo; an iPhone Simulator from the installed runtimes.
#
#   sh docs/plan/apple/sim_start_check.sh <Nebula.app built for iphonesimulator> <output folder>
#
# Exit 0 when every check below passed; the log, the screenshot and checks.txt are in the output folder.
set -u
app=${1:?the Simulator build of Nebula.app}
out=${2:?an output folder}
bundle=dev.nebula.galaxy
mkdir -p "$out"
: > "$out/checks.txt"
failed=0
check() {  # check <name> <0 passed | else failed> <detail>
    if [ "$2" = 0 ]; then
        echo "PASS  $1  $3" | tee -a "$out/checks.txt"
    else
        echo "FAIL  $1  $3" | tee -a "$out/checks.txt"
        failed=1
    fi
}

# The newest iOS runtime's first available iPhone.
udid=$(xcrun simctl list devices available -j | python3 -X utf8 -I -c '
import json, sys
devices = json.load(sys.stdin)["devices"]
runtimes = sorted((r for r in devices if ".iOS-" in r), key=lambda r: [int(p) for p in r.rsplit("iOS-", 1)[1].split("-") if p.isdigit()])
for runtime in reversed(runtimes):
    for device in devices[runtime]:
        if device.get("isAvailable") and device["name"].startswith("iPhone"):
            print(device["udid"]); sys.exit(0)
sys.exit(1)')
if [ -z "$udid" ]; then
    check simulator 1 "no available iPhone Simulator"
    exit 1
fi
echo "Simulator $udid"
xcrun simctl boot "$udid" 2> /dev/null || true
xcrun simctl bootstatus "$udid" -b > /dev/null
xcrun simctl terminate "$udid" "$bundle" 2> /dev/null || true
xcrun simctl uninstall "$udid" "$bundle" 2> /dev/null || true
xcrun simctl install "$udid" "$app"
check install $? "$app"

# The touch test steps (ios_host.mm test_pad, ios_touch.mm touch_test_press), seconds from the window: every control
# shown for arranging and put back, UIKit's hit test at three controls' centres, a thumb on A and a tap on the picture.
steps="3:touch-arrange,4:touch-arrange-done,5:touch-hit-a,5:touch-hit-stick,5:touch-hit-dpad,6:touch-a,7:touch-tap"
SIMCTL_CHILD_NEBULA_IOS_TEST_PAD="$steps" xcrun simctl launch "$udid" "$bundle" --start-check 900 > "$out/launch.txt" 2>&1
check launch $? "$(tr '\n' ' ' < "$out/launch.txt")"
sleep 9
xcrun simctl io "$udid" screenshot "$out/simulator.png" > /dev/null 2>&1
check screenshot $? "$out/simulator.png"

# The run ends by itself (900 frames); 60 s at most.
data=$(xcrun simctl get_app_container "$udid" "$bundle" data)
log="$data/Library/Application Support/Nebula/logs/game.log"
waited=0
while [ $waited -lt 60 ]; do
    if [ -f "$log" ] && grep -q '^start check: [0-9]* frames drawn' "$log"; then
        break
    fi
    sleep 2
    waited=$((waited + 2))
done
xcrun simctl terminate "$udid" "$bundle" 2> /dev/null || true
if [ -f "$log" ]; then
    cp "$log" "$out/game.log"
else
    : > "$out/game.log"
fi
cp "$data/Library/Application Support/Nebula/logs/"*.ips "$out/" 2> /dev/null || true

grep -q '^start check: [0-9]* frames drawn' "$out/game.log"
check start-check $? "$(grep -m1 '^start check: [0-9]* frames drawn' "$out/game.log")"
grep -E -q '^\[metal\] renderer shaders: [1-9][0-9]* from utility\.metallib, 0 compiled from their text, 0 failed' "$out/game.log"
check shaders $? "$(grep -m1 '^\[metal\] renderer shaders' "$out/game.log")"
! grep -E -q -i 'validation (error|failed)|failed assertion|device lost' "$out/game.log"
check no-gpu-errors $? ""
grep -q '^\[ios\] test touch: arrange$' "$out/game.log" && grep -q '^\[ios\] test touch: arrange-done$' "$out/game.log"
check touch-arrange $? ""
for control in a stick dpad; do
    grep -q "^\[ios\] test hit $control: NebulaTouchView" "$out/game.log"
    check "touch-hit-$control" $? "$(grep -m1 "^\[ios\] test hit $control:" "$out/game.log")"
done
grep -q '^\[ios\] test touch: a on the on-screen controls' "$out/game.log"
check touch-press $? ""
grep -q '^\[ios\] test touch: a tap on the picture' "$out/game.log"
check touch-tap $? ""

if [ $failed = 0 ]; then
    echo "Simulator start: PASS" | tee -a "$out/checks.txt"
else
    echo "Simulator start: FAIL (the log: $out/game.log)" | tee -a "$out/checks.txt"
fi
exit $failed
