#!/usr/bin/env bash
# Builds Ben, then copies the embedding runtime and model next to the executable.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

cargo build "$@"

profile=debug
for arg in "$@"; do
    if [ "$arg" = "--release" ]; then
        profile=release
    fi
done

rm -rf "target/$profile/embeddings"
cp -r assets/embeddings "target/$profile/embeddings"
