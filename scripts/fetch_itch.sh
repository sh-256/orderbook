#!/usr/bin/env sh
# Downloads NASDAQ's public TotalView-ITCH 5.0 sample for 30 Jan 2019 (~4.8 GB) and decompresses
# it (~11.2 GB) into data/. Resumes an interrupted download.
set -eu
DATE=${1:-01302019}
URL="https://emi.nasdaq.com/ITCH/Nasdaq%20ITCH/${DATE}.NASDAQ_ITCH50.gz"
cd "$(dirname "$0")/.."
mkdir -p data
curl -L -C - --retry 5 -o "data/${DATE}.NASDAQ_ITCH50.gz" "$URL"
gzip -dc "data/${DATE}.NASDAQ_ITCH50.gz" > "data/${DATE}.NASDAQ_ITCH50"  # fails on a corrupt archive (CRC check)
ls -l "data/${DATE}.NASDAQ_ITCH50"
