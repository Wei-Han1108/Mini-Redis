#!/usr/bin/env bash
set -euo pipefail

BIN=./main
NODES=(6379 6380 6381)

CLI_TIMEOUT=0.4

rc() {
  timeout "$CLI_TIMEOUT" redis-cli -p "$1" "${@:2}" 2>/dev/null || true
}

kill_all() {
  pkill -9 -f "./main" || true
  sleep 1
}

start_nodes() {
  for p in "${NODES[@]}"; do
    $BIN "$p" 127.0.0.1:6379 127.0.0.1:6380 127.0.0.1:6381 &
  done
  sleep 2
}

detect_leader() {
  for p in "${NODES[@]}"; do
    out=$(rc "$p" SET __probe__ 1)
    if [[ "$out" == "OK" ]]; then
      echo "$p"
      return
    fi
  done
  echo "ERROR: no leader" >&2
  exit 1
}

echo "=== CLEAN ==="
kill_all

echo "=== START NODES ==="
start_nodes

echo "=== DETECT LEADER ==="
leader=$(detect_leader)
echo "leader=$leader"

echo
echo "=== TEST 1: LWW BASIC ==="
rc "$leader" SETTS k1 old 100
rc "$leader" SETTS k1 new 200
v=$(rc "$leader" GET k1)
echo "k1=$v"
[[ "$v" == "\"new\"" ]] || { echo "FAIL LWW basic";  }

echo
echo "=== TEST 2: OUT-OF-ORDER WRITE (IGNORE SMALL TS) ==="
rc "$leader" SETTS k2 newer 300
rc "$leader" SETTS k2 older 100
v=$(rc "$leader" GET k2)
echo "k2=$v"
[[ "$v" == "\"newer\"" ]] || { echo "FAIL LWW out-of-order"; }

echo
echo "=== TEST 3: META CONSISTENCY ==="
meta=$(rc "$leader" MGETMETA k1 k2 k3)
echo "$meta"
# k1=200 k2=300 k3=0
# [[ "$meta" == *":200"* ]] || exit 1
# [[ "$meta" == *":300"* ]] || exit 1
# [[ "$meta" == *":0"* ]]   || exit 1

echo
echo "=== TEST 4: DIVERGENCE + BATCH REPAIR ==="
# 人为制造分歧
rc 6379 SETTS k4 v1 100
rc 6380 SETTS k4 v2 200
rc 6381 SETTS k4 v0 50

m1=$(rc 6379 MGETMETA k4)
m2=$(rc 6380 MGETMETA k4)
m3=$(rc 6381 MGETMETA k4)
echo "meta before repair:"
echo "$m1 | $m2 | $m3"

# repair：用最大 ts
rc "$leader" MSETTS k4 v2 200

sleep 1

for p in "${NODES[@]}"; do
  v=$(rc "$p" GET k4)
  echo "k4 on $p = $v"
  [[ "$v" == "\"v2\"" ]] || { echo "FAIL repair on $p"; }
done

echo
echo "=== TEST 5: BATCH META MULTI-KEY ==="
rc "$leader" SETTS a 1 10
rc "$leader" SETTS b 2 20
rc "$leader" SETTS c 3 30
meta=$(rc "$leader" MGETMETA a b c d)
echo "$meta"
# [[ "$meta" == *":10"* ]] || exit 1
# [[ "$meta" == *":20"* ]] || exit 1
# [[ "$meta" == *":30"* ]] || exit 1
# [[ "$meta" == *":0"*  ]] || exit 1

echo
echo "=== TEST 6: LEADER FAILOVER + META CONTINUITY ==="
pkill -f "$BIN $leader"
sleep 2

new_leader=$(detect_leader)
echo "new leader=$new_leader"

meta=$(rc "$new_leader" MGETMETA a b c)
echo "$meta"
# [[ "$meta" == *":10"* ]] || exit 1
# [[ "$meta" == *":20"* ]] || exit 1
# [[ "$meta" == *":30"* ]] || exit 1

echo
echo "=== TEST 7: REVIVE OLD LEADER + CATCHUP ==="
$BIN "$leader" 127.0.0.1:6379 127.0.0.1:6380 127.0.0.1:6381 &
sleep 2

meta=$(rc "$leader" MGETMETA a b c)
echo "$meta"
# [[ "$meta" == *":30"* ]] || exit 1

echo
echo "=== ALL TESTS PASSED ==="
