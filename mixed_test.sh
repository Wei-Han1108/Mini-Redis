#!/bin/bash

LEADER=6381
FOLLOWER=6379

for i in $(seq 1 25); do
(
  for j in $(seq 1 100); do
    redis-cli -p $LEADER SET k_${i}_${j} $RANDOM > /dev/null
  done
) &
done

for i in $(seq 1 25); do
(
  for j in $(seq 1 100); do
    redis-cli -p $FOLLOWER GET k_${i}_$j > /dev/null
  done
) &
done

wait
echo "DONE mixed read/write"
