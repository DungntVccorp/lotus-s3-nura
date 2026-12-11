#!/bin/sh
# smp-test.sh <cpu>...  — bring secondary CPUs online one at a time, on the phone, detached from SSH.
# Run as root:  setsid sh /root/smp-test.sh 1 2 3 </dev/null >/dev/null 2>&1 &
# Log: /var/log/smp-test.log (synced before every risky step). Stops at the first failure.
# Gate: refuses unless the kernel booted on cpu0 only (maxcpus=1) and the CPUs are present.
LOG=/var/log/smp-test.log
C=/sys/devices/system/cpu
log() { echo "$(date -Iseconds) $*" >> "$LOG"; sync; }

log "=== start: $* (uptime $(cut -d' ' -f1 /proc/uptime)s, kernel $(uname -v))"
grep -qw maxcpus=1 /proc/cmdline || { log "ABORT: maxcpus=1 not on the cmdline"; exit 1; }
log "present=$(cat $C/present) online=$(cat $C/online)"

# hardware watchdog: a hard hang resets the phone (it then boots on cpu0 only again)
if ! pgrep -x watchdog >/dev/null; then
	/sbin/watchdog -T 20 -t 5 /dev/watchdog && log "watchdog armed (20 s)"
fi

for n in "$@"; do
	[ -e $C/cpu$n/online ] || { log "ABORT: cpu$n has no online file"; exit 1; }
	[ "$(cat $C/cpu$n/online)" = 1 ] && { log "cpu$n already online"; continue; }
	mark=$(dmesg | wc -l)
	log "cpu$n: onlining"
	if echo 1 > $C/cpu$n/online 2>>"$LOG"; then
		sleep 2
		log "cpu$n: OK online=$(cat $C/online)"
	else
		log "cpu$n: FAILED (echo returned error)"
		dmesg | tail -n +$((mark + 1)) >> "$LOG"; sync
		exit 1
	fi
	dmesg | tail -n +$((mark + 1)) | grep -vi mt6328 >> "$LOG"; sync
	sleep 3
done
log "=== done: online=$(cat $C/online) load=$(cut -d' ' -f1-3 /proc/loadavg)"
