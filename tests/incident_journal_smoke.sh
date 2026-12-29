#!/bin/sh
# Optional real journalctl integration. No running journald or privileged access needed.
# Usage: tests/incident_journal_smoke.sh ./build/incident-provider-tests
set -eu
[ "$#" -eq 1 ] && [ -x "$1" ] || { echo "Expected a path to incident-provider-tests" >&2; exit 2; }
remote=${SYSTEMD_JOURNAL_REMOTE:-/usr/lib/systemd/systemd-journal-remote}
reader=$(command -v journalctl || :)
if [ ! -x "$remote" ] || [ ! -x "$reader" ]; then
    echo "Skipping synthetic journal test (requires systemd-journal-remote and journalctl)" >&2
    exit 77
fi

umask 077
dir=$(mktemp -d /tmp/incident-journal.XXXXXXXX)
trap 'rm -rf "$dir"' EXIT
trap 'exit 1' HUP INT TERM
unset LISTEN_PID LISTEN_FDS LISTEN_FDNAMES
cat > "$dir/input.export" <<'DATA'
__REALTIME_TIMESTAMP=1700000000000000
__MONOTONIC_TIMESTAMP=1000000
_BOOT_ID=11111111111111111111111111111111
_TRANSPORT=kernel
SYSLOG_IDENTIFIER=kernel
SYSLOG_FACILITY=0
MESSAGE=Out of memory: Killed process 123 (fixture)

__REALTIME_TIMESTAMP=1700000001010101
__MONOTONIC_TIMESTAMP=2010101
_BOOT_ID=11111111111111111111111111111111
_TRANSPORT=kernel
SYSLOG_IDENTIFIER=kernel
SYSLOG_FACILITY=0
MESSAGE=usb 1-3: USB disconnect, device number 2

__REALTIME_TIMESTAMP=1700000100010101
__MONOTONIC_TIMESTAMP=1010101
_BOOT_ID=22222222222222222222222222222222
_TRANSPORT=kernel
SYSLOG_IDENTIFIER=kernel
SYSLOG_FACILITY=0
MESSAGE=amdgpu 0000:03:00.0: amdgpu: GPU reset begin!

DATA
"$remote" --output="$dir/fixture.journal" --split-mode=none "$dir/input.export"

# Remove the system PATH for the test so a missing shim can never fall back to host logs.
cat > "$dir/journalctl" <<'SH'
#!/bin/sh
set -eu
[ -s "$LSD_SYNTHETIC_JOURNAL" ] || exit 1
exec "$LSD_JOURNALCTL" --file="$LSD_SYNTHETIC_JOURNAL" "$@"
SH
chmod 700 "$dir/journalctl"
LSD_JOURNALCTL="$reader" LSD_SYNTHETIC_JOURNAL="$dir/fixture.journal" PATH="$dir" "$1" syntheticJournal
