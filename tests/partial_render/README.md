# Partial rerendering comparison

`compare_partial_render` checks whether partial rerendering
(`ldomDocument::enablePartialRerendering()`) produces the same pages as a full
rendering, page by page, including where pages break.

For one EPUB it:

1. renders the book at an initial font size, enables partial rerendering,
   and changes the font size;
2. visits each DocFragment (in sequential, reverse or shuffled order) and draws
   a page in it, so it gets partially rerendered, then draws every page until
   no more partial rerendering happens;
3. records every page: start/end xpointers, footnotes, and a hash of the
   drawn pixels;
4. disables partial rerendering, which forces a full rerendering of the same
   document, and records every page again;
5. also records a freshly loaded document rendered directly at the final font
   size, to check that the reference itself is stable.

Pages are compared per DocFragment: the k-th page starting in fragment f in
one rendering against the k-th in the other, so a difference in one chapter
does not show up as a difference in every later chapter. Output columns:
pages per rendering, pages with identical pixels, identical content range, and
identical footnotes.

## Build

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
      -DBUILD_PARTIAL_RENDER_TEST=ON
ninja -C build compare_partial_render
```

## Run

All scenarios on the generated test books:

```sh
tests/partial_render/run_all.sh build/compare_partial_render
```

One book, keeping images of differing pages (partial | full | differing
pixels in red, as PPM):

```sh
python3 tests/partial_render/make_partial_render_test_epubs.py /tmp/epubs
L=/usr/share/fonts/truetype/liberation
build/compare_partial_render --css cr3gui/data/html5.css \
    --font $L/LiberationSerif-Regular.ttf --font $L/LiberationSerif-Bold.ttf \
    --font $L/LiberationSerif-Italic.ttf --font $L/LiberationSerif-BoldItalic.ttf \
    --face "Liberation Serif" --dump-dir /tmp/diffs /tmp/epubs/basic.epub
```

`--list-pages` prints every page of both renderings (with each footnote's
position and height). `--legacy` uses legacy block rendering, `--block-flags` other block
rendering flags (eg. `0x03375131`, KOReader's "book" mode, which unlike the default
full-featured flags doesn't allow page breaks when no content precedes), `--extra-css`
appends a stylesheet.

Besides comparing the final pages, the tool checks that each page drawn while
visiting the chapters looked the same as in its final state ("first-draw"
differences), which would show a page drawn with stale content before being
corrected. With `-separate` books in the default sequential order, the notes
file is visited last, so this also checks pages whose footnotes were laid out
on their own (the notes file not yet rerendered) against their final state.

`--help` lists the other options (page size, margins, font sizes, visit order, `--no-chapter-breaks`,
`--no-footnotes`, `--prop NAME=VALUE` to set any document property).

## Known differences

When the last footnotes of a DocFragment don't fit on its last page, a full rendering
puts them on the next DocFragment's first page, which can move all its page breaks. A
partial rendering gives them a footnotes-only page instead, so these scenarios of
`run_all.sh` are expected to differ: `fn-nohint-separate`, and `fn-before-same`, `fn-long-separate`,
`fn-contexts-separate` and `large-separate` when given font sizes. So are `basic --legacy` and the `--no-chapter-breaks` ones.

## Page size changes and going back

With `--from-page WxH`, the book is first rendered at that page size, and the
change is then (also) a resize to `--page`, like a screen rotation: give the
same `--from-font` and `--to-font` for a resize only. `--start FRAG` draws that
fragment (0-based) before the change.

`--peek FRAG` (or `--peek-xp XPOINTER`) replaces the comparison: after the
change, it goes to that position, draws it and prints the pages around it. With
`--toggle N` (and `--from-page`), the page size is then switched back and forth
N times, peeking after each switch, and the pages around the position must be
the same (start, height, footnotes) as two switches before, when the page size
was the same. `--visit FRAG` (or `last`) draws another fragment after the first
change, before peeking: with a `-separate` book and `--visit last`, the notes
file is then rendered whole, and the footnotes of the peeked chapter laid out
on their own after the next switch. This catches state from an earlier
rendering being taken as current when going back to the same settings, which
give the same rendering hash.

## First open

With `--first-open`, partial rerendering is enabled before the book's first
rendering: crengine then only lays out placeholders (an estimated height and
pages for each DocFragment), and renders each DocFragment when it is drawn.
The pages are compared with a full rendering as above. With `--to-font`, the
first page is drawn, then the font size is changed.

A cache check follows: the book is closed after a partial first open, then
reopened with and without partial rerendering enabled, and compared with the
full rendering. This is done when closing:

- right away: nothing is saved, so the book must be loaded again;
- after a full rendering: the book must be reopened from the cache file;
- after a full rendering in a forked process, which saves the cache file (as
  KOReader does): the same, the main process must not write over it.

The book is then reopened from the cache file with another font size, with
partial rerendering enabled before rendering: the cached rendering must not be
used.

With `--time-first-page`, `--first-open` times opening the book with no cache:
parsing, the first rendering (placeholders only, or full) and going to and
drawing a chapter's first page.

## Timing

`--time-first-page` times, for some chapters (`--chapters 0,10,20`, default
first, middle and last), the first page drawn after a font size change: the
font change itself, the draw of the chapter's first page (which does the
partial rerenderings), and the draw of the next chapter's first page. As a
reference, it also times a full rerendering and drawing the same page. Each
measure is the fastest of `--repeat` runs (default 3).

## Test books

| Book | Exercises |
|---|---|
| `basic.epub` | chapters of varied length, headings, lists, tables, blockquotes |
| `margins.epub` | large margins on the first/last block of each chapter |
| `late-styles.epub` | CSS with `:last-child` (styles computed again after loading), TOC entries targeting headings |
| `short-chapters.epub` | 40 chapters shorter than a page (use with `--no-chapter-breaks`) |
| `footnotes-same.epub` | in-page footnotes in the same chapter as their links |
| `footnotes-separate.epub` | in-page footnotes in a separate notes file |
| `fn-contexts-{same,separate}.epub` | footnote links in table cells, list items, blockquotes and floats |
| `fn-multiref-{same,separate}.epub` | the same footnote linked several times, on different pages |
| `fn-long-{same,separate}.epub` | footnotes long enough to be split across pages |
| `fn-before-same.epub` | footnotes placed before their links in the chapter |
| `fn-nonlinear.epub` | notes file marked `linear="no"` (non-linear flow) |
| `fn-structs-*.epub` | notes in a separate file, not made of `<aside>`: in lists (`list`, `list-p`), in a block with a CSS width (`width`), nested hints (`nested`, `nested-div`), two ids for a note (`two-ids`), links that also have the in-page hint (`hinted-links`) |
| `fn-nohint-separate.epub` | footnotes without the in-page hint in the book CSS: use with `--extra-css tests/partial_render/footnotes-by-epub-type.css` |

For timing, `large-plain`, `large-same` and `large-separate` have 40
chapters of about 20 pages each (no footnotes, footnotes in each chapter,
footnotes in a separate notes file).

`-same` books keep each chapter's notes in that chapter, `-separate` books put
all notes in a separate `notes.xhtml`.

The EPUBs include 40 KB of stored padding: crengine creates a cache file, which
partial rerendering requires, only for files of at least 30 KB.

## Notes

- The tool works on any EPUB with at least two DocFragments, not only the
  generated ones.
- Pixel hashes depend on the fonts and on the libraries crengine was built
  with, so compare runs made with the same build.
