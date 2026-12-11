#!/bin/sh
# smp-stress.sh — on the phone, as root, detached:  setsid sh /root/smp-stress.sh </dev/null >/dev/null 2>&1 &
# 1. coherency: 8 parallel sha256sum of one 64 MiB file, 3 rounds, compared with a single-core result
# 2. hotplug: offline/online cpu4 and cpu1, SPM status after each step
# Log: /var/log/smp-test.log (synced every line). Hardware watchdog armed first (20 s).
LOG=/var/log/smp-test.log
C=/sys/devices/system/cpu
log() { echo "$(date -Iseconds) $*" >> "$LOG"; sync; }
temp() { echo "bat=$(cat /sys/class/power_supply/battery/temp 2>/dev/null)"; }
spm() { echo "sta=$(/tmp/mdump 0x1000660c 1 | cut -d' ' -f2) wfi=$(/tmp/mdump 0x10006720 1 | cut -d' ' -f2)"; }

log "=== stress start: online=$(cat $C/online) $(temp) $(spm)"
pgrep -x watchdog >/dev/null || { /sbin/watchdog -T 20 -t 5 /dev/watchdog && log "watchdog armed (20 s)"; }

F=/tmp/smp-64M
head -c 67108864 /dev/urandom > $F
REF=$(taskset 1 sha256sum $F | cut -c1-64)
log "reference (cpu0) ${REF%${REF#????????????????}}"
for round in 1 2 3; do
	t0=$(date +%s)
	for c in 0 1 2 3 4 5 6 7; do taskset $((1 << c)) sha256sum $F > /tmp/smp-sum.$c & done
	wait
	bad=""
	for c in 0 1 2 3 4 5 6 7; do [ "$(cut -c1-64 /tmp/smp-sum.$c)" = "$REF" ] || bad="$bad cpu$c"; done
	log "round $round: $(( $(date +%s) - t0 )) s, ${bad:+MISMATCH$bad}${bad:-all 8 match} $(temp)"
done
rm -f $F /tmp/smp-sum.*

for n in 4 1; do
	mark=$(dmesg | wc -l)
	log "cpu$n: offline"
	echo 0 > $C/cpu$n/online 2>>"$LOG" && log "cpu$n: offline OK online=$(cat $C/online) $(spm)" || log "cpu$n: offline FAILED"
	sleep 2
	log "cpu$n: online"
	echo 1 > $C/cpu$n/online 2>>"$LOG" && log "cpu$n: online OK online=$(cat $C/online) $(spm)" || log "cpu$n: online FAILED"
	dmesg | tail -n +$((mark + 1)) | grep -vi mt6328 >> "$LOG"; sync
	sleep 2
done
log "=== stress done: online=$(cat $C/online) load=$(cut -d' ' -f1-3 /proc/loadavg) $(temp)"
