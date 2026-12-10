#!/usr/bin/env bash
set -euo pipefail
manifest="$1"
pinned="$2"
out="$3"
mkdir -p "$out"
fetch_one() {
  local key="$1" url="$2" file="$out/$1.pdf"
  if [[ "$key" == brisa ]]; then
    cp docs/data/toll-evidence/Portugal/2026-11-08/brisa-ddie-physical-only.pdf "$file"
  elif [[ "$key" == litoral-centro ]]; then
    cp "$pinned/brisal-ddie.pdf" "$file"
  elif [[ ! -s "$file" ]]; then
    if ! curl --fail --location --silent --show-error --retry 2 --retry-delay 1 --connect-timeout 12 --max-time 40 --max-filesize 10485760 "$url" -o "$file.part"; then
      rm -f "$file.part"; printf 'unavailable\n' > "$out/$key.status"; return 0
    fi
    mv "$file.part" "$file"
  fi
  if pdftotext -layout "$file" "$out/$key.txt.part"; then
    mv "$out/$key.txt.part" "$out/$key.txt"
    printf 'downloaded\n' > "$out/$key.status"
  else
    rm -f "$out/$key.txt.part"
    printf 'pdf_extraction_failed\n' > "$out/$key.status"
  fi
}
while IFS=$'\t' read -r key operator format count url; do
  [[ "$key" == \#* || -z "$key" ]] && continue
  fetch_one "$key" "$url" &
done < "$manifest"
wait
for status in "$out"/*.status; do printf '%s: %s\n' "$(basename "$status" .status)" "$(cat "$status")"; done
