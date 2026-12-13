#!/bin/bash
# Generate the test EPUBs and run compare_partial_render over a set of scenarios.
#
# usage: run_all.sh PATH/TO/compare_partial_render [WORK_DIR]
#
# Fonts: set FONT_DIR to a directory holding LiberationSerif-{Regular,Bold,
# Italic,BoldItalic}.ttf (default: /usr/share/fonts/truetype/liberation).
# Exit status: 0 if every scenario produced identical pages, 1 otherwise.

set -u
TOOL=${1:?usage: run_all.sh PATH/TO/compare_partial_render [WORK_DIR]}
WORK=${2:-${TMPDIR:-/tmp}/compare_partial_render}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
FONT_DIR=${FONT_DIR:-/usr/share/fonts/truetype/liberation}

python3 "$HERE/make_partial_render_test_epubs.py" "$WORK/epubs" > /dev/null || exit 2

run() {
    local book=$1; shift
    "$TOOL" --css "$ROOT/cr3gui/data/html5.css" \
        --font "$FONT_DIR/LiberationSerif-Regular.ttf" --font "$FONT_DIR/LiberationSerif-Bold.ttf" \
        --font "$FONT_DIR/LiberationSerif-Italic.ttf" --font "$FONT_DIR/LiberationSerif-BoldItalic.ttf" \
        --face "Liberation Serif" --cache-dir "$WORK/cache" --max-report 0 "$@" "$WORK/epubs/$book.epub"
}

SCENARIOS=(
    "basic"
    "basic --order shuffle"
    "basic --from-font 28 --to-font 18 --page 758x1024"
    "margins"
    "short-chapters"
    "footnotes-same"
    "footnotes-same --order reverse"
    "footnotes-separate"
    "footnotes-separate --order shuffle"
    "footnotes-separate --order reverse"
    "footnotes-separate --legacy"
    "fn-contexts-same"
    "fn-contexts-separate"
    "fn-multiref-same"
    "fn-multiref-separate"
    "fn-long-same"
    "fn-long-separate"
    "fn-before-same"
    "fn-nonlinear"
    "fn-structs-list"
    "fn-structs-list --order reverse"
    "fn-structs-list --first-open"
    "fn-structs-list-p"
    "fn-structs-width"
    "fn-structs-nested"
    "fn-structs-nested-div"
    "fn-structs-two-ids"
    "fn-structs-two-ids --first-open"
    "fn-structs-hinted-links"
    "fn-nohint-separate --extra-css $HERE/footnotes-by-epub-type.css"
    "basic --legacy"
    "short-chapters --no-chapter-breaks"
    "basic --no-chapter-breaks"
    "basic --first-open"
    "margins --first-open"
    "late-styles"
    "late-styles --first-open"
    "late-styles --first-open --to-font 28"
    "late-styles --first-open --block-flags 0"
    "footnotes-same --first-open --order reverse"
    "footnotes-separate --first-open"
    "fn-multiref-separate --first-open --order shuffle"
    "footnotes-separate --first-open --to-font 28"
    "fn-before-same --from-font 18 --to-font 22"
    "fn-long-separate --from-font 28 --to-font 18"
    "fn-contexts-separate --from-font 20 --to-font 34 --page 480x640"
    "large-separate --from-font 30 --to-font 24"
    "margins --block-flags 0x03375131"
    "margins --first-open --block-flags 0x03375131"
    "basic --first-open --block-flags 0x03375131"
    "footnotes-separate --first-open --from-page 800x600 --page 600x800 --start 1 --visit last --toggle 3 --peek 1"
    "fn-multiref-separate --from-page 800x600 --page 600x800 --visit last --toggle 3 --peek 1"
)

failed=0
for s in "${SCENARIOS[@]}"; do
    # shellcheck disable=SC2086
    out=$(run $s 2>&1)
    rc=$?
    diffs=$(echo "$out" | grep -m1 '=>' | sed 's/^ *=> //')
    case $rc in
        0) printf "%-40s ok\n" "$s" ;;
        1) printf "%-40s DIFFERENT: %s\n" "$s" "$diffs"; failed=1 ;;
        *) printf "%-40s ERROR\n%s\n" "$s" "$out"; failed=1 ;;
    esac
done
exit $failed
