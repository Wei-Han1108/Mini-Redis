#!/usr/bin/env bash
set -euo pipefail

BIN=./main
NODES=(6379 6380 6381)

kill_all() {
  echo "[TEST] kill all nodes"
  pkill -9 -f "$BIN" || true
  sleep 1
}


wait_cluster() {
  sleep 2
}

echo "=== CLEAN ==="
kill_all

echo "=== START CLUSTER ==="
for p in "${NODES[@]}"; do
  $BIN "$p" \
    127.0.0.1:6379 \
    127.0.0.1:6380 \
    127.0.0.1:6381 &
done
wait_cluster

echo "=== WRITE INITIAL DATA (LWW) ==="
# 假设 6381 最终会成为 leader
redis-cli -p 6381 SETTS k1 v1_old 100
redis-cli -p 6381 SETTS k1 v1_new 200
redis-cli -p 6381 SETTS k2 v2 300
sleep 1

echo "=== VERIFY ALL HAVE DATA ==="
for p in "${NODES[@]}"; do
  echo "node $p k1 -> $(redis-cli -p $p GETTS k1)"
done

echo "=== KILL ONE REPLICA (6380) ==="
pkill -f "$BIN 6380" || true
sleep 1

echo "=== UPDATE VALUE WHILE 6380 IS DEAD ==="
redis-cli -p 6381 SETTS k1 v1_latest 500
sleep 1

echo "=== RGET FROM ALIVE NODE (6379) ==="
echo "RGET k1 => $(redis-cli -p 6379 RGET k1)"
echo "GETTS k1 @6379 => $(redis-cli -p 6379 GETTS k1)"

echo "=== REVIVE DEAD REPLICA (6380) ==="
$BIN 6380 \
  127.0.0.1:6379 \
  127.0.0.1:6380 \
  127.0.0.1:6381 &
sleep 2

echo "=== CHECK READ REPAIR EFFECT ==="
echo "GETTS k1 @6380 => $(redis-cli -p 6380 GETTS k1)"

echo "=== RMGET MULTI-KEY TEST ==="
echo "RMGET k1 k2 =>"
redis-cli -p 6379 RMGET k1 k2

echo "=== VERIFY REPAIR FOR ALL KEYS ==="
for p in "${NODES[@]}"; do
  echo "node $p:"
  echo "  k1 -> $(redis-cli -p $p GETTS k1)"
  echo "  k2 -> $(redis-cli -p $p GETTS k2)"
done

echo "=== TEST DONE ==="
