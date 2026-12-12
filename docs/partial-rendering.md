# Partial rendering

This document describes the partial rendering changes on the
`partial-render-first-open` branch (commits `852a3ea1` to `3e6276a8` on top of
upstream `4ceabc02`), how they were checked, and what is still known not to
match a full rendering.

## Background

A full rendering lays out the whole document: on a large book this takes
seconds on an e-reader, and is redone after every change to a rendering
setting (font, font size, margins, line spacing...).

Partial rerendering (already in upstream crengine) avoids that after a
setting change. It works on EPUBs (and CHM), whose DOM holds one
`<DocFragment>` per HTML file, as siblings:

- `ldomDocument::render()` does not lay out anything: it updates the
  rendering hashes, and reports the rendering as delayed
  (`isRerenderingDelayed()`).
- When a page is drawn, each DocFragment it shows that has not been rendered
  with the current settings is rendered on its own (`partialRender()`), into
  its own page list, which replaces its old pages in the document's page list
  (`LVRendPageList::replacePages()`); the following DocFragments and their
  pages are shifted by the change in height.
- Page numbers, the page count and ToC page numbers are only right for the
  DocFragments rendered so far. Frontends are expected to do a full rendering
  in the background and reload from it (KOReader does it in a forked process,
  which saves the cache file, then reloads the book from it when the reader
  is idle).

## Changes on this branch

### Partial first rendering when opening a book (`b2b78154`)

`enablePartialRerendering(true)` can now be called before a document's first
rendering, for documents with two or more DocFragments. `render()` then does
not lay out the document either (`renderPartialFirst()`):

- each DocFragment gets a placeholder: an estimated height, from its text
  length, its block and image counts, the page width, and the default font's
  average glyph width (measured on a sample sentence) and line height, and
  placeholder pages covering that height;
- no DocFragment is marked as rendered, so each is partially rendered when
  drawn, replacing its placeholder pages, as after a font change.

Cache file handling:

- Partial rendering needs a cache file. `LVDocView::Render()` creates it
  before such a first rendering (when the document is large enough to be
  cached); without one, a full rendering is done and partial rerendering stays
  disabled.
- Until a full rendering is done (`isPartialFirstRender()`), nothing is saved
  to it (see below): it exists, but holds nothing valid.
- Disabling partial rerendering after a partial first rendering requests a
  full rendering (`enablePartialRerendering(false)` returns true).

### What is saved to the cache file, and when

After a partial first rendering, everything needed to draw is in memory: the
DOM is not saved, as compressing and writing it delays the first page (by 2.2s
for a large book on a reMarkable). The cache file is saved once a full
rendering has been done. When that is in a forked process (as KOReader does),
this process saves all of it, DOM included, and the main process must not
write over it:

- `LVDocView::Render()` only creates the cache file. This has to be done before
  forking: the index of the cache directory is kept in memory, and the main
  process would not find a cache file created by the forked one.
- `render()` flushes the pending writes to it (its header) after the partial
  first rendering. They would otherwise be flushed when closing, and mark the
  cache file saved by the forked process as dirty.
- `ldomDocument::updateMap()` does not update the cache file while in a
  partial first rendering.

When a document is opened from a cache file, `enablePartialRerendering(true)`
does nothing until `render()` has checked that the cached rendering is valid
for the current settings. If it isn't, a full rendering is done.

Cache files are compressed with zstd level 1 (was 3): twice as fast on a
reMarkable (1.4s instead of 2.4s to save a large book), for a 3% larger file.

### In-page footnotes

Footnotes shown at the bottom of pages ("in-page footnotes",
`-cr-hint: footnote-inpage`) are laid out with the text that links to them.
With partial rendering, the text and its notes can be in different
DocFragments, rendered at different times.

- `21cc9d44`: `replacePages()` shifts the positions of in-page footnotes on
  the pages after the replaced area (they showed text from elsewhere in the
  book after going back to an earlier chapter).
- `fbdb2b89`: footnotes-only pages ending a replaced area are replaced with
  it (they stayed as extra pages with stale footnotes).
- `0c040541`, `0a01d60f`: footnotes located in other DocFragments (eg. a
  separate notes file) are shown. Before rendering a DocFragment
  (`prepareLinkedFootNotes()`), its `href="#..."` links are followed. Only
  links whose target is an in-page footnote (the target or an ancestor has
  `-cr-hint: footnote-inpage`) are considered, and only when the target's
  DocFragment has not been rendered with the current settings: links to
  ordinary chapters, and to endnotes not shown as in-page footnotes, do
  nothing.
  - Each such footnote node is laid out on its own
    (`layoutFootNoteStandalone()`): its ancestors and itself are restyled, the
    width available to it is computed from its ancestors' margins, borders
    and paddings, and it is rendered in a temporary page context. The rest of
    its DocFragment is not rendered. Page footnotes can reference that node,
    and are drawn from it until its DocFragment is rendered
    (`getFootNoteDrawPosition()`).
  - Only in the cases listed in [Limitations](#in-page-footnotes-laid-out-on-their-own)
    is the whole DocFragment holding the footnote rendered instead (before
    this one, so it can't shift it afterwards). The first version
    (`0c040541`) always did that, which `0a01d60f` replaced.
  - The lines of the footnotes, whether laid out on their own or met while
    rendering a DocFragment, are saved, and given to the page splitter of the
    DocFragments linking to them (`LVRendPageContext::addExternalFootNoteLine()`).
- `06559e63`: footnotes that don't fit on a DocFragment's last page are
  carried to the first page of the next DocFragment, as a full rendering does
  (they were lost). The page splitter puts footnotes still pending at the end
  on a footnotes-only page (which also fixes them being lost at the end of a
  full rendering), or keeps them as leftovers to carry. If the next
  DocFragment was rendered with other carried footnotes, it is rendered again
  when drawn.
- Going back to earlier settings (ie. rotating the screen back) gives the same
  rendering hash again, which partial rerendering used to tell what is
  rendered for the current settings. A notes DocFragment rendered whole at
  some page size kept that mark after its footnotes were laid out on their
  own at another size, which overwrote their saved lines and changed their
  node's layout: back at the first size, chapters were rendered with none of
  these footnotes. Partial rerendering now uses its own rendering id
  (`_partial_rendering_id`), taken anew each time the rendering context is
  updated and never reused, for what is rendered and saved;
  `_doc_rendering_hash` (seen by frontends and the cache file) is unchanged.
  DocFragments rendered at earlier settings are rendered again when drawn.

### Other layout fixes

- `d497e07e`: the last page of the book can extend past the bottom of the last
  DocFragment (a collapsed bottom margin). It stayed as an extra, out of order
  page at the end of the book; rerendering the last DocFragment now replaces
  all pages up to the end. `replacePages()` also truncates and shifts a page
  straddling the end of the replaced area correctly.
- `af7abb49`: when the first DocFragment starts with a collapsed top margin,
  its parent is shifted down by it, and `renderTable()` (which uses absolute
  positions) counted that shift twice: pages could be split through a line of
  a table row. The parent is put at y 0 while rendering a DocFragment.
- `3e6276a8`: a DocFragment rendered on its own is laid out in a fresh flow,
  as if it started the document. Without the
  `BLOCK_RENDERING_ALLOW_PAGE_BREAK_WHEN_NO_CONTENT` flag (eg. KOReader's
  "book" mode, `0x03375131`), its `page-break-before: always` was then ignored
  (no content preceded it), and its collapsed top margin (eg. a chapter's
  `section` and `header` top margins) was discarded at the top of its first
  page, which a full rendering keeps. `renderBlockElement()` has a new
  `starts_after_content` argument, which `partialRender()` sets for every
  DocFragment but the first.

## Frontend integration (KOReader)

The frontend has to enable partial rerendering before the first rendering,
and get a full rendering done. In KOReader (not part of this repository) this
is done in `ReaderRolling`:

- `onPreRenderDocument()`: call `enablePartialRerendering(true)` when partial
  rerendering is enabled for the book, except when reloading (a reload from
  the background rendering's cache uses its full rendering; a reload after a
  failed background rendering should do a full one).
- After `ReaderReady`, if `isRerenderingDelayed()`, start the existing
  partial rerendering automation (`handleRenderingDelayed()`): full rendering
  in a forked process, then a seamless reload when the reader is idle.

If the cache file already holds a full rendering for the current settings,
crengine uses it, and enabling partial rerendering before rendering changes
nothing: call `enablePartialRerendering(true)` again after rendering, for later
setting changes to be partially rendered.

## How it was checked

`tests/partial_render/compare_partial_render` (built with
`-DBUILD_PARTIAL_RENDER_TEST=ON`) renders a book partially (after a font
change, or at first open with `--first-open`), draws every DocFragment, and
compares each page (content range, footnotes, pixels) with a full rendering;
`run_all.sh` runs it over generated test books. See
`tests/partial_render/README.md`. `--block-flags 0x03375131` uses KOReader's
"book" mode flags, which found the dropped top margins that the default
(full featured) flags don't show.

### Benchmark book

The Matter with Things, by Iain McGilchrist, has been used throughout as the
benchmark of a large book with many footnotes. It has 3365 stable pages (at
1500 characters per page, whatever the screen and font sizes), 366 of them
being the notes. Its content is split over 67 DocFragments (one per HTML file),
with 72000 elements in total. Its 5437 notes are not in the chapters linking to
them: they are all together in one of these DocFragments, which holds only
notes.

### Timing on desktop

Measured in the KOReader emulator (desktop, 1072x1448, a large EPUB): opening
with a partial first rendering took 0.07s, against 1.93s for a full rendering; the estimated page count
was 1053 for 933 real pages.

## Limitations

### Differences with a full rendering

- **DocFragments always start a new page.** Each DocFragment is split into its
  own pages. When a full rendering doesn't break the page between two
  DocFragments, it continues on the previous one's last page, and the pages
  differ. This happens when `DocFragment { page-break-before: auto }` (KOReader's
  "Avoid blank page on chapter end" style tweak; `run_all.sh` scenarios
  `--no-chapter-breaks`), and was also seen with legacy block rendering
  (`basic --legacy`, 9 differing pages). These three `run_all.sh` scenarios
  are expected to report differences.
- **Spacing between DocFragments.** The collapsed margins between two
  DocFragments come from the end of one and the start of the next. When
  rendering one DocFragment, all of that space is assumed to come from its own
  top margins (right when a page break separates them, as the bottom margin is
  then dropped).
- **An empty DocFragment before.** A DocFragment that is not the first is laid
  out as following some content (`3e6276a8`). If all preceding DocFragments
  have no content, a full rendering would ignore its page break and its
  collapsed top margin at the top of the page, but the partial rendering keeps
  them.
- **Carried footnotes when reading backwards.** Footnotes carried from a
  DocFragment's end to the next one's first page are only known once that
  DocFragment is rendered. When jumping to a DocFragment, or reading
  backwards, its first page can be shown without them, until the previous one
  is rendered and has it rendered again.

### In-page footnotes laid out on their own

- The whole DocFragment holding the footnote is still rendered when: legacy
  block rendering is used, the footnote is extended by the following blocks
  (`-cr-hint: extend-footnote-inpage`), it links to other in-page footnotes,
  or it or one of its ancestors is not a plain block (float, table,
  inline-block...).
- The width given to it only accounts for its ancestors' margins, borders and
  paddings: not their `width`/`max-width`, nor `auto` margins. A footnote in a
  narrowed container can wrap differently until its DocFragment is rendered.
- The node reference of page footnotes is not serialized with the page list
  (no page list with such references is saved while partial rerendering is in
  effect).

### Partial first rendering

- Only for documents with two or more DocFragments, and large enough to get a
  cache file. A book whose first DocFragment is only a cover, and a second one
  holds everything, gets little benefit.
- Page count, page numbers, positions and ToC page numbers are estimates until
  the full rendering. With a full rendering done in the background, they
  change when the book is reloaded from it.
- A book closed before the background full rendering is saved is loaded and
  parsed again at its next opening, with a partial first rendering and another
  background rendering.
- A book opened from a cache file made with other settings gets a full
  rendering, not a partial first one.

## Plan for upstreaming

The changes are to be proposed as a sequence of small pull requests. The first
three bring the main gain, a fast first opening with stable page breaks. The
next ones then reduce the time taken to load the document, which is most of
what remains before the first page.

### Sequence

| Step | Pull request | Depends on |
|---|---|---|
| A | Fixes to the existing partial rerendering | - |
| B | Partial first rendering when opening a book | A, and the frontend change that enables it |
| C | In-page footnotes located in other DocFragments | B |
| | **Milestone: fast first opening, with stable page breaks** | |
| D | CSS: index selectors by class name | - |
| E | CSS: reuse selector matches between similar elements | D |
| F | Avoid repeated work for each element when loading | B (they change the same code) |
| G | Cache file: compress with zstd level 1 | - |

Two other changes are independent, and can be proposed at any time:

- getting the pages of page map items without formatting their paragraphs
  (branch `page-map-speedup`): 1.3s to 0.4s with the book used below, when it
  is given a synthetic page map;
- using the book stylesheets for `::first-line` when it is created on
  re-rendering.

### What goes in each step

**A. Fixes to the existing partial rerendering.** `21cc9d44`, `d497e07e`,
`fbdb2b89`, `af7abb49`, `3e6276a8`, and the part of `06559e63` that keeps
footnotes still pending at the end of a book from being lost. About 70 lines.

**B. Partial first rendering.** `b2b78154`, `f367b491`, `88866de6`, `5c3585ff`,
`e84e56f4` (except the zstd level, which is G) and `e0a2b5bc`. About 350 to 400
lines, best proposed as three commits: placeholders and their estimates, cache
file handling, and keeping styles after loading. It also needs these fixes,
which are not on this branch yet:

- HTML and FB2 documents are loaded with two document writers, and the second
  one cancelled the styles re-init requested by the first one;
- nodes not rendered yet were formatted with a null width to get their
  position, which used a lot of memory with very large books;
- no partial first rendering when a single DocFragment holds nearly all the
  text, as rendering it takes about as long as a full rendering.

Without C, footnotes located in other DocFragments are missing until the full
rendering is done, and page breaks move when it replaces the partial one.

**C. In-page footnotes located in other DocFragments.** `0c040541`,
`0a01d60f`, `002063a9` and `c601f20e`. About 400 lines, mostly in
`lvtinydom.cpp`. To keep `lvpagesplitter` simple, it is to be proposed with two
changes from what is described above, not on this branch yet:

- footnotes that don't fit on a DocFragment's last page are put on a
  footnotes-only page, instead of being carried to the next DocFragment (the
  other part of `06559e63`). The page breaks of the next DocFragment may then
  differ from a full rendering's, only in that case;
- the lines of these footnotes are given to the page splitter with the usual
  `enterFootNote()`, `AddLine()` and `leaveFootNote()`, instead of
  `addExternalFootNoteLine()`.

The reason for C is that page breaks depend on footnotes. With The Matter with
Things, whose notes are all in a separate file (desktop, 1404x1872, font
size 26, partial first rendering compared with the full rendering):

| | Rendered pages | Page breaks inside chapters also in the full rendering |
|---|---|---|
| With C | 1290 (as the full rendering) | 879 of 879 |
| Without C | 1137 | 72 of 726 |

**D to G.** Not on this branch, except G (in `e84e56f4`). D is about 155 lines,
E 290, F 100, and G a single setting. G doesn't change the time to the first
page: it shortens the saving of the cache file, done in the background.

`tests/partial_render` (about 1900 lines) is larger than most of these changes:
whether to include it is to be discussed with A.

### Projected timings

Time from opening The Matter with Things (72000 elements), with no cache file,
to its first page being drawn, on a reMarkable 1:

| After step | Loading | Rendering and drawing | First page |
|---|---|---|---|
| Current upstream | 11s | 34s | about 45s |
| **A, B and C** | 11s | 0.7s | **about 12s** |
| D | 6.6s | 0.7s | about 7.3s |
| E | 4.6s | 0.7s | about 5.3s |
| F | 3.9s | 0.7s | 4.6s |

Only the last row was measured as a whole, on a development build that also had
other changes. The others are projections, adding up loading and rendering
times measured at different stages of this work: they are to be measured again
on each pull request. The full rendering still takes about 34s, but in the
background.
