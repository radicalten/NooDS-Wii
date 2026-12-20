#!/usr/bin/env bash
# Format the repository's C/C++ sources with the .clang-format at the repo root.
#
#   scripts/format.sh           rewrite every tracked *.c *.cpp *.h *.hpp in place
#   scripts/format.sh --check   change nothing; exit 1 if any file is not formatted
#
# Paths listed in .formatignore (one per line, '#' starts a comment) are skipped.
# Submodules are never touched because git ls-files does not list their contents.
# Set CLANG_FORMAT to use a specific binary (default: clang-format on PATH).
set -euo pipefail

cd "$(git rev-parse --show-toplevel)"

CLANG_FORMAT="${CLANG_FORMAT:-clang-format}"
mode=fix
[[ "${1:-}" == "--check" ]] && mode=check

excludes=()
if [[ -f .formatignore ]]; then
    while IFS= read -r path; do
        path="${path%%#*}"
        path="$(echo "$path" | xargs)"
        [[ -n "$path" ]] && excludes+=(":(exclude)$path")
    done < .formatignore
fi

files=()
while IFS= read -r -d '' file; do
    files+=("$file")
done < <(git ls-files -z -- '*.c' '*.cpp' '*.h' '*.hpp' "${excludes[@]}")

if ((${#files[@]} == 0)); then
    echo "No C/C++ sources to format."
    exit 0
fi

if [[ "$mode" == check ]]; then
    "$CLANG_FORMAT" --dry-run --Werror "${files[@]}"
    echo "All ${#files[@]} C/C++ files are formatted."
else
    "$CLANG_FORMAT" -i "${files[@]}"
    echo "Formatted ${#files[@]} C/C++ files."
fi
