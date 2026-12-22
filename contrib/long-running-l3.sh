#!/usr/bin/env bash
# L3 daily long-term suite (restarted 21 December 2026):
#   * every alternative trail rule (MMAS, PACS, GACS, Scratch, Persistent)
#     and Tabu, each with P-tail 3, T-suffix 4, and without a pair layer;
#   * the classic trail rule;
#   * the no-ants control.
# Every variant keeps its own run log and campaign diary under
# contrib/long-running-l3/, so the next day continues the same campaign.
#
# Usage: contrib/long-running-l3.sh DAY "DATE TEXT" [JOBS]
# Example: contrib/long-running-l3.sh 1 "21 December 2026" 4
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

campaign_note="L3 daily campaign, ${date_text}, day ${day}: classic, no-ants, and all ACOs plus tabu with P-tail, T-suffix, or without a pair layer"
logdir="contrib/long-running-l3"
outdir="temp/long-running-l3"
mkdir -p "$logdir" "$outdir"
export campaign_note logdir outdir

run_one() {
    local name="$1" rule="$2" pair="$3" out rc
    local -a rule_args=() pair_args=()
    case "$rule" in
        classic) rule_args=(--ant-algorithm classic) ;;
        no-ants) rule_args=(--no-ants) ;;
        mmas|pacs|gacs|scratch|persistent|tabu)
            rule_args=(--ant-algorithm "$rule") ;;
        *) echo "unknown rule: $rule" >&2; return 2 ;;
    esac
    case "$pair" in
        ptail3) pair_args=(--ptail 3) ;;
        tsuffix4) pair_args=(--tsuffix 4) ;;
        none) ;;
        *) echo "unknown pair layer: $pair" >&2; return 2 ;;
    esac
    out="${outdir}/${name}.out"
    echo "start ${name}"
    ./build/eggembt campaign contrib/long-running.json \
        --agent "./build/long-running-agent both-fixed" \
        --quiescence 40 --goal-priority coverage \
        --budget 300s --max-runs 240 --max-markings 5000 \
        "${rule_args[@]}" "${pair_args[@]}" \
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
{
    printf 'classic classic none\n'
    printf 'no-ants no-ants none\n'
    for rule in "${rules[@]}"; do
        for pair in ptail3 tsuffix4 none; do
            if [ "$pair" = none ]; then
                printf '%s-nopair %s none\n' "$rule" "$rule"
            else
                printf '%s-%s %s %s\n' "$rule" "$pair" "$rule" "$pair"
            fi
        done
    done
} | xargs -P "$jobs" -n 3 bash -c 'run_one "$1" "$2" "$3"' _
