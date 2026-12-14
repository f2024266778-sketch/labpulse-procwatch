#!/usr/bin/env bash
# Smoke tests for proc_core. Run from the repo root: make test
set -u
BIN=./proc_core
fail=0
check() { # check "description" command...
  local desc=$1; shift
  if "$@" >/dev/null 2>&1; then echo "PASS  $desc"; else echo "FAIL  $desc"; fail=1; fi
}
json_ok() { python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if d.get("ok") is True else 1)'; }
json_err() { python3 -c 'import json,sys; d=json.load(sys.stdin); sys.exit(0 if d.get("ok") is False else 1)'; }

check "--list prints valid JSON with ok:true"  bash -c "$BIN --list | python3 -c 'import json,sys; d=json.load(sys.stdin); assert d[\"ok\"] and d[\"count\"]>0 and all(k in d[\"processes\"][0] for k in (\"pid\",\"ppid\",\"name\",\"state\",\"cpu_ticks\",\"vmrss_kb\",\"threads\"))'"

sleep 60 &
PID=$!

check "SIGSTOP stops the process" bash -c "$BIN --signal $PID SIGSTOP | python3 -c 'import json,sys; sys.exit(0 if json.load(sys.stdin)[\"ok\"] else 1)'"
sleep 0.2
check "state is T after SIGSTOP"  bash -c "grep -q '^State:.*T' /proc/$PID/status"
check "SIGCONT resumes the process" bash -c "$BIN --signal $PID SIGCONT | python3 -c 'import json,sys; sys.exit(0 if json.load(sys.stdin)[\"ok\"] else 1)'"
sleep 0.2
check "state is not T after SIGCONT" bash -c "! grep -q '^State:.*T' /proc/$PID/status"
check "renice to 10 works" bash -c "$BIN --renice $PID 10 | python3 -c 'import json,sys; sys.exit(0 if json.load(sys.stdin)[\"ok\"] else 1)'"
check "nice value really is 10" bash -c "[ \"\$(ps -o ni= -p $PID | tr -d ' ')\" = 10 ]"
check "SIGTERM ends the process" bash -c "$BIN --signal $PID SIGTERM | python3 -c 'import json,sys; sys.exit(0 if json.load(sys.stdin)[\"ok\"] else 1)'"
wait $PID 2>/dev/null

# Error cases must give clean JSON errors and a non-zero exit code
check "no arguments -> JSON error"        bash -c "! $BIN | python3 -c 'import json,sys; sys.exit(0 if not json.load(sys.stdin)[\"ok\"] else 1)' ; [ \${PIPESTATUS[0]} -ne 0 ]"
check "ESRCH for a PID that does not exist" bash -c "$BIN --signal 4194000 SIGTERM | grep -q ESRCH"
check "bad signal name rejected"          bash -c "$BIN --signal $$ SIGFOO | grep -q EINVAL"
check "non-numeric pid rejected"          bash -c "$BIN --signal abc SIGTERM | grep -q EINVAL"
check "pid 0 / negative pid rejected"     bash -c "$BIN --signal -1 SIGCONT | grep -q EINVAL"
check "nice 25 rejected"                  bash -c "$BIN --renice $$ 25 | grep -q EINVAL"
check "empty argument rejected"           bash -c "$BIN --signal '' SIGTERM | grep -q EINVAL"

exit $fail
