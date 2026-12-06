#!/bin/sh
# task 04 - periodic job writing to a volume (cron-style worker)
i=0
while [ $i -lt 100000 ]; do
  i=$((i + 1))
  echo "tick $i" >> /data/ticks.txt
  sleep 1
done
