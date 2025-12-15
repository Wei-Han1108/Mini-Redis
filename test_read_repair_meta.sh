#!/usr/bin/env bash
set -euo pipefail

BIN=./main
NODES=(6379 6380 6381)

kill_all() {
  pkill -9 -f "$BIN" || true
  sleep 1
}

echo "=== clean ==="
kill_all

echo "=== start nodes ==="
for p in "${NODES[@]}"; do
  $BIN "$p" 127.0.0.1:6379 127.0.0.1:6380 127.0.0.1:6381 &
done
sleep 2

echo "=== initial writes (assume leader is 6381 in your current setup) ==="
redis-cli -p 6381 SETTS k1 v1 100
redis-cli -p 6381 SETTS k2 v2 200
redis-cli -p 6381 SETTS k3 v3 300
sleep 1

echo "=== kill replica 6380 ==="
pkill -f "$BIN 6380" || true
sleep 1

echo "=== write NEW versions while 6380 is dead (6380 should miss these) ==="
redis-cli -p 6381 SETTS k1 v1_new 1000
redis-cli -p 6381 SETTS k4 v4 4000
sleep 1

echo "=== read meta from alive node (6379) ==="
# 期望看到 k1=1000, k2=200, k3=300, k4=4000（不依赖 6380）
redis-cli -p 6379 MGETMETA k1 k2 k3 k4

echo "=== revive 6380 ==="
$BIN 6380 127.0.0.1:6379 127.0.0.1:6380 127.0.0.1:6381 &
sleep 2

echo "=== check 6380 caught up (should now have new ts) ==="
redis-cli -p 6380 MGETMETA k1 k4

echo "=== TEST DONE ==="
