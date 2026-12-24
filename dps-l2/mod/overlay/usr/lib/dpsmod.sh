#!/bin/sh
# /usr/lib/dpsmod.sh - the dps-l2 mod's shared POSIX shell library (§8.1).
# shellcheck disable=SC3043   # busybox ash AND dash both provide local (verified
#                             # on the shipped busybox; POSIX pedantry is off)
# Sourced by S38/S89adb/S92/S93/S95/hiby_player.sh (`. /usr/lib/dpsmod.sh`)
# after they set their own $M; every helper reads its paths at CALL time
# (DPSMOD_M/DPSMOD_LOG/DPSMOD_MOUNTS defaults are per-call), so the host
# battery (tests/init_scripts.sh) overrides them for the sandbox.
#
# BusyBox ash ONLY: no `&>`, no `while [ 1 ]`, no `flock` (verified absent
# from the shipped busybox - the locks are mkdir-atomic), no bashisms.
# Every function returns a status; none kill the caller on failure.

# ---------------- the state root + logging ----------------

dpsmod_m() { printf '%s' "${DPSMOD_M:-/data/.dpsmod}"; }

dpsmod_log() {   # dpsmod_log <msg>... - a timestamped line to the boot log
	local m log
	m=$(dpsmod_m)
	log="${DPSMOD_LOG:-$m/boot.log}"
	mkdir -p "$m" 2>/dev/null
	echo "$(date) $*" >> "$log"
}

dpsmod_log_trim() {   # dpsmod_log_trim [max_lines] - cap the boot log (default 500)
	local max tmp log
	max="${1:-${DPSMOD_LOG_MAX:-500}}"
	m=$(dpsmod_m)
	log="${DPSMOD_LOG:-$m/boot.log}"
	[ -f "$log" ] || return 0
	[ "$(wc -l < "$log")" -le "$max" ] && return 0
	tmp="$log.trim"
	tail -n "$max" "$log" > "$tmp" || { rm -f "$tmp"; return 1; }
	mv "$tmp" "$log"
}

# ---------------- the mount predicate (§8's false-positive fix) ----------------
# A bare `[ -d /mnt/sd_0 ]` is TRUE with no card inserted (the mountpoint
# directory always exists) - S95's old mirror check could write into the
# unmounted directory and silently lose the mirror.  The predicate requires
# the directory to be an actual MOUNTPOINT (an entry in /proc/mounts) AND
# writable.  DPSMOD_MOUNTS is overridable for the battery.

dpsmod_is_mounted() {   # dpsmod_is_mounted <dir> - a real mountpoint, writable
	local dir dev mp rest
	dir="$1"
	[ -n "$dir" ] && [ -d "$dir" ] || return 1
	while IFS=' ' read -r dev mp rest; do
		case "$dev" in /dev/*) ;; *) continue ;; esac
		if [ "$mp" = "$dir" ]; then
			[ -w "$dir" ] || return 1
			return 0
		fi
	done < "${DPSMOD_MOUNTS:-/proc/mounts}"
	return 1
}

dpsmod_atomic_write() {   # dpsmod_atomic_write <path> <content>
	local path tmp
	path="$1"
	tmp="$(dirname "$path")/.tmp.$$"
	printf '%s\n' "$2" > "$tmp" || { rm -f "$tmp"; return 1; }
	sync
	mv "$tmp" "$path" || { rm -f "$tmp"; return 1; }
}

# ---------------- mkdir-atomic pidfile locks (§7.5's pattern, shared) ----------------
# The lock IS a directory (mkdir is atomic on the shipped kernel); the pid
# file inside carries the owner.  NO flock anywhere.

dpsmod_lock_new() {   # dpsmod_lock_new <lockdir> - 0 = we own the lock
	mkdir "$1" 2>/dev/null
}

dpsmod_lock_pid() {   # dpsmod_lock_pid <lockdir> - the owner pid (empty = none)
	cat "$1/pid" 2>/dev/null
}

dpsmod_pid_alive() {   # dpsmod_pid_alive <pid>
	[ -n "$1" ] && kill -0 "$1" 2>/dev/null
}

dpsmod_wait_gone() {   # dpsmod_wait_gone <pid> [ticks] - bounded 0.1 s steps
	local pid bound i
	pid="$1"
	bound="${2:-30}"
	i=0
	while [ "$i" -lt "$bound" ] && dpsmod_pid_alive "$pid"; do
		sleep 0.1
		i=$((i+1))
	done
	dpsmod_pid_alive "$pid" && return 1
	return 0
}

dpsmod_service_enabled() {   # dpsmod_service_enabled <flag> - exactly "1"
	[ "$(cat "$(dpsmod_m)/$1" 2>/dev/null)" = "1" ]
}
