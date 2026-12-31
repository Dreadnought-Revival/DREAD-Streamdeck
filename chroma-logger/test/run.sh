#!/bin/sh
set -e
cd "$(dirname "$0")"
out=$(mktemp)
trap 'rm -f "$out"' EXIT
${CC:-cc} -Wall -Wextra -Werror -o "$out" binds_test.c ../binds.c
"$out"
