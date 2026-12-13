#!/bin/sh
# DeepSeek V4.1 Flash: reproducible publication build (v0.2.9, TODO.md item 11).
#
#   sh build.sh              build kettunen2026.pdf in this directory
#   sh build.sh --check      build in a temporary directory and verify that the
#                            PDF carries the version in src/Version.h
#
# The script skips with exit code 77 when pdflatex or bibtex is not available,
# exactly as the MariaDB and gdb tests do.  The checked-in PDF is written only
# by the ordinary mode; --check never touches the working tree.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd)
check=false
if [ "${1:-}" = "--check" ]; then
    check=true
elif [ $# -gt 0 ]; then
    echo "usage: sh build.sh [--check]" >&2
    exit 2
fi

find_tool() {
    name=$1
    case $name in
        pdflatex) override=${PDFLATEX:-} ;;
        bibtex) override=${BIBTEX:-} ;;
        pdftotext) override=${PDFTOTEXT:-} ;;
        *) override= ;;
    esac
    if [ -n "$override" ]; then
        if command -v "$override" >/dev/null 2>&1; then
            command -v "$override"
            return
        fi
        if [ -x "$override" ]; then
            echo "$override"
            return
        fi
        echo "publication build: $name override '$override' is not executable" >&2
        return 1
    fi
    if command -v "$name" >/dev/null 2>&1; then
        command -v "$name"
        return
    fi
    for candidate in /usr/local/texlive/2025/bin/x86_64-linux/"$name"; do
        if [ -x "$candidate" ]; then
            echo "$candidate"
            return
        fi
    done
    return 1
}

pdf_latex=$(find_tool pdflatex) || {
    echo "publication build skipped: pdflatex not found" >&2
    exit 77
}
bibtex=$(find_tool bibtex) || {
    echo "publication build skipped: bibtex not found" >&2
    exit 77
}
pdf_to_text=$(find_tool pdftotext) || pdf_to_text=

version=$(sed -n 's/^#define EGGEMBT_VERSION "\(.*\)"$/\1/p' "$root/src/Version.h")
if [ -z "$version" ]; then
    echo "publication build: cannot read EGGEMBT_VERSION from src/Version.h" >&2
    exit 1
fi

if grep -q "Version $version" "$here/kettunen2026.tex"; then
    :
else
    echo "publication build: the title block does not say \"Version $version\"" >&2
    exit 1
fi

out=$here
cleanup=
if $check; then
    out=$(mktemp -d "${TMPDIR:-/tmp}/eggembt-publication.XXXXXX")
    cleanup=$out
    trap 'rm -rf "$cleanup"' EXIT HUP INT TERM
    cp "$here/kettunen2026.tex" "$here/references.bib" "$out/"
    cp -R "$here/figures" "$out/figures"
fi

cd "$out"
"$pdf_latex" -interaction=nonstopmode -halt-on-error kettunen2026.tex >/dev/null
"$bibtex" kettunen2026 >/dev/null
"$pdf_latex" -interaction=nonstopmode -halt-on-error kettunen2026.tex >/dev/null
"$pdf_latex" -interaction=nonstopmode -halt-on-error kettunen2026.tex >/dev/null
if [ ! -f kettunen2026.pdf ]; then
    echo "publication build: pdflatex produced no PDF" >&2
    exit 1
fi

# The version in the PDF must be the one the binary reports.  pdftotext is
# optional for a manual build; --check in CTest has it.
if [ -n "$pdf_to_text" ]; then
    if ! "$pdf_to_text" kettunen2026.pdf - | grep -qF "Version $version"; then
        echo "publication build: the PDF does not carry Version $version" >&2
        exit 1
    fi
elif $check; then
    echo "publication build: pdftotext is needed for --check" >&2
    exit 77
fi

if grep -q "Overfull \\\\hbox" kettunen2026.log; then
    echo "publication build: overfull horizontal box in kettunen2026.log" >&2
    exit 1
fi

if $check; then
    pages=$("$pdf_to_text" kettunen2026.pdf - 2>/dev/null | awk 'BEGIN { p = 0 } /\f/ { ++p } END { if (p == 0 && NR > 0) ++p; print p }')
    echo "publication check passed: $version, $pages page(s)"
else
    echo "publication built: $version"
fi
