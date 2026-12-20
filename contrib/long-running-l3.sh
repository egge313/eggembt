#!/usr/bin/env bash
# L3 daily long-term suite: all alternative trail rules (MMAS, PACS, GACS,
# Scratch, Persistent) and Tabu, each with P-tail 3 and with T-suffix 4.
# Every variant keeps its own run log and campaign diary under
# contrib/long-running-l3/, so the next day continues the same campaign.
#
# Usage: contrib/long-running-l3.sh DAY "DATE TEXT" [JOBS]
# Example: contrib/long-running-l3.sh 1 "20 December 2026" 4
#
# The campaign diary files are tracked; the .runs.jsonl files and the console
# output under temp/long-running-l3/ are local working records.
set -euo pipefail

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "usage: $0 DAY \"DATE TEXT\" [JOBS]" >&2
    exit 2
fi

day="$1"
date_text="$2"
jobs="${3:-4}"
case "$day" in
    ''|*[!0-9]*) echo "DAY must be a whole number" >&2; exit 2 ;;
esac
case "$jobs" in
    ''|*[!0-9]*|0) echo "JOBS must be a positive whole number" >&2; exit 2 ;;
esac

cd "$(dirname "$0")/.."

campaign_note="L3 daily campaign, ${date_text}, day ${day}: all alternative ACOs plus tabu with P-tail and T-suffix"
logdir="contrib/long-running-l3"
outdir="temp/long-running-l3"
mkdir -p "$logdir" "$outdir"
export campaign_note logdir outdir

run_one() {
    local rule="$1" pair="$2" flag len name out rc
    case "$pair" in
        ptail3) flag="--ptail"; len="3" ;;
        tsuffix4) flag="--tsuffix"; len="4" ;;
        *) echo "unknown pair layer: $pair" >&2; return 2 ;;
    esac
    name="${rule}-${pair}"
    out="${outdir}/${name}.out"
    echo "start ${name}"
    ./build/eggembt campaign contrib/long-running.json \
        --agent "./build/long-running-agent both-fixed" \
        --quiescence 40 --goal-priority coverage \
        --budget 300s --max-runs 240 --max-markings 5000 \
        --ant-algorithm "$rule" "$flag" "$len" \
        --log "${logdir}/${name}.runs.jsonl" \
        --log-file "${logdir}/${name}.campaign.jsonl" \
        --log-note "$campaign_note" \
        --quiet >"$out" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "done ${name}"
    else
        echo "FAILED ${name} rc=${rc} (see ${out})"
    fi
    return "$rc"
}
export -f run_one

rules=(mmas pacs gacs scratch persistent tabu)
for rule in "${rules[@]}"; do
    for pair in ptail3 tsuffix4; do
        printf '%s %s\n' "$rule" "$pair"
    done
done | xargs -P "$jobs" -n 2 bash -c 'run_one "$@"' _
