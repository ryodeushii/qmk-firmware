#!/bin/sh
# Copyright 2026 NuPhy contributors
# SPDX-License-Identifier: GPL-2.0-or-later

set -eu
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
ulimit -c 0

for board in air75v2/ansi gem80 halo75v2/ansi halo96v2/ansi; do
    case $board in
        halo96v2/ansi) cols=21 ;;
        *) cols=17 ;;
    esac
    "${CC:-cc}" -std=gnu11 -Os -Wall -Wextra -Werror -DMATRIX_ROWS=6 -DMATRIX_COLS="$cols" \
        -Itests/nuphy_matrix_scan -Iquantum -Ikeyboards/nuphy \
        tests/nuphy_matrix_scan/test_matrix_scan.c "keyboards/nuphy/$board/matrix.c" -o "$out/test"
    "$out/test"
    printf '%s: matrix scan regression passed\n' "$board"
done
