#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
mapfile -t sources < <(rg --files main components tests/host -g '*.[ch]' -g '!main/fonts/**')

case "${1:-}" in
    format)
        "${CLANG_FORMAT:-clang-format}" -i "${sources[@]}"
        ;;
    format-check)
        "${CLANG_FORMAT:-clang-format}" --dry-run --Werror "${sources[@]}"
        ;;
    static)
        cppcheck --enable=warning,performance,portability \
            --error-exitcode=1 --quiet --inline-suppr \
            -I main -I components/dns_server/include "${sources[@]}"
        ;;
    *)
        printf 'Usage: %s {format|format-check|static}\n' "$0" >&2
        exit 2
        ;;
esac
