#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
run=$(mktemp -d build/image-check.XXXXXX)
exec > >(tee "$run/verification.log") 2>&1
printf 'Verification directory: %s\n' "$run"
make -j3
make test
if [ "$#" -eq 2 ]; then
    build/test-image-pdf "$1" "$2"
    build/notebridge compare "$1" "$2" "$run/comparison.tsv"
elif [ "$#" -ne 0 ]; then
    printf 'Usage: bash scripts/verify-image-matching.sh [Demo-A.pdf Demo-B.pdf]\n' >&2
    exit 2
fi
printf 'PASS: all requested checks completed. Log: %s/verification.log\n' "$run"
