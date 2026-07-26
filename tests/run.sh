#!/bin/bash
# End-to-end test: builds, starts a server in a scratch dir, drives real clients.
# Needs port 5050 free (the port is fixed in common.h).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WORK="$ROOT/tests/tmp"
fails=0

pass() { echo "ok   $1"; }
fail() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { # check <name> <command...>
	local name=$1; shift
	if "$@" >/dev/null 2>&1; then pass "$name"; else fail "$name"; fi
}

# session <user> <password> <commands...>: one command per argument
session() {
	local user=$1 pass=$2; shift 2
	{ echo "$pass"; printf '%s\n' "$@"; echo exit; } | "$ROOT/client" login "$user" 2>&1
}
has() { grep -q -- "$1" <<<"$2"; }

make -C "$ROOT" -s || { echo "build failed"; exit 1; }
rm -rf "$WORK"; mkdir -p "$WORK/dl"; cd "$WORK" || exit 1
echo pw1 | "$ROOT/server" adduser alice >/dev/null
echo pw2 | "$ROOT/server" adduser bob >/dev/null
"$ROOT/server" >server.log 2>&1 &
SRV=$!
trap 'kill $SRV 2>/dev/null' EXIT
sleep 0.5

out=$(session alice wrong); has "invalid username or password" "$out" && pass "bad password rejected" || fail "bad password rejected"
printf 'a\nb\nc\n' | "$ROOT/client" login alice >/dev/null 2>&1 && fail "3 bad tries exit non-zero" || pass "3 bad tries exit non-zero"
out=$(session alice pw1 pwd); has "welcome alice" "$out" && has "^alice> /" "$out" && pass "login shortcut" || fail "login shortcut"
out=$({ echo ls; echo "login alice"; echo pw1; echo pwd; echo exit; } | "$ROOT/client" 2>&1)
has "please login first" "$out" && has "welcome alice" "$out" && pass "interactive login, gated before" || fail "interactive login, gated before"
out=$("$ROOT/client" foo 2>&1); has usage "$out" && pass "bad usage" || fail "bad usage"

out=$(session alice pw1 "mkdir d" "touch d/f" "write d/f hello there" "cat d/f" "ls d" "mv d/f d/g" "cat d/g" "rm d/g" "rmdir d" "ls")
has "hello there" "$out" && has "d/f\|f$" "$out" && pass "crud" || fail "crud"
has "No such file" "$(session alice pw1 "cat d/g")" && pass "deleted file is gone" || fail "deleted file is gone"

for p in "cd ../.." "ls /../.." "cat ../bob/x" "mkdir ../evil"; do
	has "outside your home" "$(session alice pw1 "$p")" && pass "escape blocked: $p" || fail "escape blocked: $p"
done

head -c 1500000 /dev/urandom > big.bin
out=$(session alice pw1 "put $WORK/big.bin")
has "uploaded /big.bin" "$out" && cmp -s big.bin data/alice/big.bin && pass "put 1.5MB intact" || fail "put 1.5MB intact"
(cd dl && session alice pw1 "get big.bin" >/dev/null)
cmp -s big.bin dl/big.bin && pass "get 1.5MB intact" || fail "get 1.5MB intact"

has "No such file" "$(session bob pw2 "cat big.bin")" && pass "users isolated" || fail "users isolated"

# Wait on the clients only; a bare `wait` would also wait for the server.
pids=()
for i in $(seq 30); do session alice pw1 "put $WORK/big.bin" >/dev/null & pids+=($!); done; wait "${pids[@]}"
cmp -s big.bin data/alice/big.bin && pass "30 parallel uploads, file intact" || fail "30 parallel uploads, file intact"
pids=()
for i in $(seq 30); do session bob pw2 "write n$i x$i" "cat n$i" > par$i.out & pids+=($!); done; wait "${pids[@]}"
ok=1; for i in $(seq 30); do grep -q "^bob> x$i\$\|x$i" par$i.out || ok=0; done
[ $ok = 1 ] && pass "30 parallel sessions" || fail "30 parallel sessions"

truncate -s 2G sparse.bin
{ echo pw1; echo "put $WORK/sparse.bin"; sleep 5; } | timeout -s KILL 0.3 "$ROOT/client" login alice >/dev/null 2>&1
sleep 1
ls data/alice | grep -q '\.part' && fail "killed upload leaves no .part" || pass "killed upload leaves no .part"

rm -f sparse.bin
kill -0 $SRV 2>/dev/null && pass "server still alive" || fail "server still alive"
echo; [ $fails = 0 ] && echo "all passed" || echo "$fails failed"
exit $((fails != 0))
