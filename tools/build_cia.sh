#!/usr/bin/env bash
set -euo pipefail

readonly CTR_TOOLKIT_REPOSITORY="https://github.com/Tiger21820/ctr_toolkit.git"
readonly CTR_TOOLKIT_COMMIT="8ae3da0de4e0817e28de1ac49d4c274a7d8fa77b"
readonly DEVKITARM_IMAGE="${DEVKITARM_IMAGE:-devkitpro/devkitarm:latest}"
readonly CIA_TOOL_IMAGE="${CIA_TOOL_IMAGE:-gcc:12-bookworm}"
readonly REPOSITORY_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly ROM_VERSION="${ROM_VERSION:-1}"

case "$ROM_VERSION" in
    ''|*[!0-9]*)
        echo "ROM_VERSION must be an integer from 1 to 255." >&2
        exit 2
        ;;
esac

if ((ROM_VERSION < 1 || ROM_VERSION > 255)); then
    echo "ROM_VERSION must be an integer from 1 to 255." >&2
    exit 2
fi

for command in docker git; do
    if ! command -v "$command" >/dev/null 2>&1; then
        echo "Required command not found: $command" >&2
        exit 2
    fi
done

echo "Building T3 Code DS ROM version $ROM_VERSION"
docker run --rm \
    -v "$REPOSITORY_ROOT:/work" \
    -w /work \
    "$DEVKITARM_IMAGE" \
    sh -lc '
        set -eu
        make clean
        make
        ndstool -c t3code-ds.dsi \
            -9 t3code-ds.elf \
            -7 /opt/devkitpro/calico/bin/ds7_maine.elf \
            -b /opt/devkitpro/calico/share/nds-icon.bmp \
            "T3 Code DS;T3 Code client;imlunahey" \
            -g WT3E 00 "T3 CODE DS" "$1" \
            -z 80040000 \
            -u 00030004 \
            -a 00000138
    ' sh "$ROM_VERSION"

tool_directory="$(mktemp -d "${TMPDIR:-/tmp}/t3code-ds-ctr-toolkit.XXXXXX")"
trap 'rm -rf -- "$tool_directory"' EXIT

git -C "$tool_directory" init --quiet
git -C "$tool_directory" remote add origin "$CTR_TOOLKIT_REPOSITORY"
git -C "$tool_directory" fetch --quiet --depth 1 origin "$CTR_TOOLKIT_COMMIT"
git -C "$tool_directory" checkout --quiet --detach FETCH_HEAD

docker run --rm \
    -v "$tool_directory:/src" \
    -v "$REPOSITORY_ROOT:/work" \
    -w /src/make_cia \
    "$CIA_TOOL_IMAGE" \
    sh -lc '
        set -eu
        make --quiet
        ./make_cia --srl=/work/t3code-ds.dsi -o /work/t3code-ds.cia
    '

echo
echo "Built:"
ls -lh \
    "$REPOSITORY_ROOT/t3code-ds.nds" \
    "$REPOSITORY_ROOT/t3code-ds.dsi" \
    "$REPOSITORY_ROOT/t3code-ds.cia"
