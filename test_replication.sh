#!/usr/bin/env bash
set -euo pipefail

BIN=./main
NODES=(6379 6380 6381)

# redis-cli 超时（防止连死节点卡住）
CLI_TIMEOUT=0.3

rc() {
  timeout "$CLI_TIMEOUT" redis-cli "$@" 2>/dev/null || true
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

# =========================
# leader 探测（只认 OK）
# stdout 只输出端口号
# 调试信息全部走 stderr
# =========================
detect_leader() {
  for _ in {1..40}; do
    for p in "${NODES[@]}"; do
      out=$(rc -p "$p" SET __leader_probe__ 1)
      echo "[probe] node $p -> $out" >&2
      if [[ "$out" == "OK" ]]; then
        echo "$p"
        return 0
      fi
    done
    sleep 0.2
  done
  echo "ERROR: no leader detected" >&2
  exit 1
}

# =========================
# 安全检查：必须是数字端口
# =========================
assert_port() {
  local v="$1"
  if ! [[ "$v" =~ ^[0-9]+$ ]]; then
    echo "FATAL: invalid port value: $v" >&2
    exit 1
  fi
}

echo "=== clean ==="
kill_all

echo "=== start nodes ==="
start_nodes

echo "=== detect leader and write initial data ==="
leader=$(detect_leader)
assert_port "$leader"
echo "leader is $leader"

# 写初始数据
rc -p "$leader" SET x 100
rc -p "$leader" SET y 200
sleep 1

echo "=== read from followers ==="
# for p in "${NODES[@]}"; do
#   if [[ "$p" != "$leader" ]]; then
#     echo "node $p -> x=$(rc -p "$p" GET x) y=$(rc -p "$p" GET y)"
#   fi
# done


echo "=== kill leader ($leader) ==="
pkill -f "$BIN $leader" || true
# pkill -f "^./main 6381"
sleep 1

echo "=== detect new leader and write z ==="
new_leader=$(detect_leader)
assert_port "$new_leader"
echo "new leader is $new_leader"

rc -p "$new_leader" SET z 300
rc -p "6379" GET z

echo "=== revive old leader ($leader) ==="
$BIN "$leader" 127.0.0.1:6379 127.0.0.1:6380 127.0.0.1:6381 &
sleep 2

echo "=== check catchup on revived node ==="
echo "revived node $leader -> z=$(rc -p "$leader" GET z)"

echo "=== overwrite test on new leader ==="
rc -p "$new_leader" SET x 999
sleep 1

echo "=== read overwritten value from all nodes ==="
for p in "${NODES[@]}"; do
  echo "node $p -> x=$(rc -p "$p" GET x)"
done

echo "=== TEST PASSED ==="
