#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# ApenCoreOS in-system smoke test.  Run as root from the console:
#   sh /usr/share/apencore/tests/smoke.sh
# It exercises the control sockets, kernel module, watchdog, X11 and every
# self-written GUI application.  Test alters hostname and timezone briefly
# and restores them.
TMP=/run/apencore/smoke
mkdir -p "$TMP"
pass=0
fail=0

check() {
    desc=$1
    shift
    if sh -c "$*" >"$TMP/out" 2>&1; then
        pass=$((pass + 1))
        printf 'PASS  %s\n' "$desc"
    else
        fail=$((fail + 1))
        printf 'FAIL  %s\n' "$desc"
        sed 's/^/      /' "$TMP/out" | tail -5
    fi
}

old_hostname=$(apencore-ctl hostname 2>/dev/null)
old_tz=$(apencore-ctl timezone 2>/dev/null)
[ -n "$old_hostname" ] || old_hostname=apencore

check "apencore-init + apencored + core module health" "apencore-ctl health"
check "info reports the core module" "apencore-ctl info | grep -q 'Core module.*loaded'"
check "/dev/apencore character device" "test -c /dev/apencore"
check "sysfs version 0.1.0" "test \"\$(cat /sys/kernel/apencore/version)\" = 0.1.0"
check "sysfs heartbeat counter" "test -f /sys/kernel/apencore/heartbeat_count"
check "X11 service running" "apencore-ctl service list | grep -q '40-x11 .*running'"
check "apencored RPC: hardware inventory" "apencore-ctl hw | grep -q CPU"
check "network interface list" "apencore-ctl net list | grep -q 'ens3\|eth\|enp'"
check "hostname write + readback" "apencore-ctl hostname smoke-test >/dev/null && test \"\$(apencore-ctl hostname)\" = smoke-test && apencore-ctl hostname '$old_hostname' >/dev/null"
check "timezone write + readback" "apencore-ctl timezone Asia/Shanghai >/dev/null && test \"\$(apencore-ctl timezone)\" = Asia/Shanghai && apencore-ctl timezone '$old_tz' >/dev/null"
check "watchdog arm / heartbeat / disarm" "apencore-ctl watchdog arm 10 >/dev/null && sleep 2 && apencore-ctl watchdog status | grep -q '^armed=1' && apencore-ctl watchdog ping >/dev/null && apencore-ctl watchdog disarm >/dev/null && apencore-ctl watchdog status | grep -q '^armed=0'"
check "X display reachable at :0" "DISPLAY=:0 xdpyinfo | grep -q dimensions"
check "service logs readable" "apencore-ctl service logs 40-x11 5 | grep -q ."

for app in apencore-files apencore-terminal apencore-monitor apencore-settings \
           apencore-editor apencore-calc apencore-paint apencore-clock \
           apencore-services; do
    check "GUI launch: $app" "DISPLAY=:0 $app >$TMP/$app.log 2>&1 & pid=\$!; sleep 3; if kill -0 \$pid 2>/dev/null; then kill \$pid; wait \$pid 2>/dev/null; exit 0; else exit 1; fi"
done

printf '\nApenCoreOS smoke test: %d passed, %d failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
