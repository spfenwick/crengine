# Review of Blaze's UPSTREAM.md

Source: https://github.com/nicoverbruggen/kobalt/blob/develop/src/engine/blaze/UPSTREAM.md
(Blaze is the kobalt crengine fork. It is based on our `a459d926`.)

Reviewed 2026-11-29 by reading our source at `a459d926`, plus the `sc-fixes` small-caps commits.
About 35 of the ~45 bug and hardening entries checked hold up. On 2026-12-07 the Tier 1 items
were re-checked for whether a real EPUB can trigger them, and five were reproduced in the emulator
(see the Plan). The rest still need a reproducer before they go upstream.

## Confirmed in our source

### Crashes, undefined behaviour and memory errors (small fixes)

- **Parse failure use-after-free:** `LVParseXMLStream` and `LVParseHTMLStream` (lvtinydom.cpp) run
  `delete doc` while `ldomDocumentWriter` is still alive. Its destructor then reads
  `_document->isDefStyleSet()`. A damaged OPF, NCX or `container.xml` reaches this. Fix: delete the
  document after the writer's scope ends.
- **ZIP forward seek:** `LVZipDecodeStream::Seek` (lvstream.cpp) calls `skip(abspos - total_out)`,
  but `skip()` counts from `m_outpos`. It stops one buffer early, and the next `Read` copies a
  negative length. Fix: `skip(abspos - m_outpos)`. Latent: no current caller seeks forward.
- **MathML infinite loop:** `<ms lquote="">` loops forever, because `replace("")` always matches
  (mathml.cpp). The same code escapes the right quote with the left one (`repl_rquote` uses
  `lquote`).
- **MathML empty script:** `<msup/>` and similar build an empty table, and
  `MathML_fixupTableLayoutForRenderedWidths` (mathml_table_ext.h) reads `table[0][0]` without a
  check.
- **PNG leak:** in `LVPngImageSource::Decode`, the `setjmp` handler can't see `storage`, so every
  failed decode leaks the whole bitmap.
- **GIF decoder** (lvimg.cpp):
  - `size_code` isn't checked. 12 or more overflows the 4096-entry LZW tables in
    `CLZWDecoder::Init`.
  - The block copy loop in `LVGifFrame::DecodeFromBuffer` has no end bound.
  - The 3 padding bytes of `stream_buffer` are never set.
  - Not checked: the graphic-control-extension offsets and the clear-code entry.
- **`LDOMNameIdMap`** (lstridmap.cpp):
  - `Clear()` leaves `m_by_name` pointing at freed entries, and the copy constructor then clones
    them.
  - The by-id and by-name arrays get separate copies, so one set leaks.
  - `cr_realloc` is used on arrays from `new[]`.
  - `lUInt16 newsize = id+16` wraps.
- **Element part count:** five loops use `(_elemCount+TNC_PART_LEN-1)>>TNC_PART_SHIFT`
  (lvtinydom.cpp ~5286, 5307, 18808, 18901, 18941). `_elemCount` is the highest index, not a count,
  so an element in slot 4096·k is skipped.
- **Cache files and page lists:**
  - `ldomXRange::getSegmentRects` reads `nodeText[-1]` when the start offset is -1.
  - `LVRendPageList::deserialize` trusts `len` from the cache and keeps a partial list on failure.
  - `char s[16]` is filled with `sprintf(".%08x.%d.cr3")`.
  - `saveNodeData` puts a 64 KB variable-length array `ldomNode buf[sz]` on the stack.
  - Failed cache writes call `crFatalError` (`saveNodeData`, `compact`, `swapToCache`).
- **`~ldomDocument`:** calls `UnregisterDocumentFonts(-1)` for a document that got no index, which
  removes system fonts.
- **Obfuscated fonts:** `try_buffer_decompress` (epubfmt.cpp) inflates with no output limit. Its
  growth turns quadratic once `avail_in` reaches 0, and truncated input can make it loop.
- **Large numbers:**
  - `scaleForRenderDPI` multiplies in 32 bits.
  - `parse_number_value` overflows its `int` digit accumulator.
  - `<font size="-4">` wraps in unsigned arithmetic and selects 7.
- **Drawing:** in `LFormattedText::Draw`, `lastWordSrcIndex` (an `lUInt16`) can be read before it
  is set.
- **TOC root:** `LVTocItem(ldomDocument*)` leaves `_percent` unset.

### Behaviour bugs users can hit

- **Hanging indent:** an inherited `em`, `ex`, `ch` or `%` indent becomes `css_val_screen_px`
  through `inheritLength`. Any odd px value then passes the `text_indent.value & 1` hanging test.
  Traced and real; probably common.
- **Page text:** `getPageDocumentRange` starts its end scan at `end_y`, which is the first row of
  the next page.
- **Obfuscation key:** the IDPF key uses `trim()` instead of removing all XML whitespace.
- **Navigation:** `epub:type` is compared as a whole string, so `"toc landmarks"` is missed.
- **Spine flags:** `EpubItem::nonlinear` is stored per manifest item. The default constructor
  leaves it unset, and the copy constructor and assignment drop it.
- **Resize:** `LVDocView::Resize` calls `setScreenSize(m_dx, m_dy)` before `m_dx` and `m_dy` are
  updated.
- **Cache index:** the `cr3cache.inx` CRC is taken after `putCRC`. CRC32 over data plus its own
  CRC is constant for a given length, so the compare only checks the length. Book reordering is
  never saved.
- **Cache header:** `CacheFile::writeIndex` ignores the result of `updateHeader()`. Blaze's sector
  and retry cases go further; those weren't verified.
- **Corner radius:** `border-*-*-radius` accepts only `h / v`. The spec's longhand form is `h v`.
- **Fallback fonts:** `SetFallbackFontFaces` and `SetFallbackFontSizesAdjusted` clear only
  `_fallbackFont`, not `_nextFallbackFont`.
- **Glyph cache:** `LVFontGlobalGlyphCache::refresh()` checks `tail` where it should check `head`.
- **U+FEFF:** `getReplacementChar` sends WJ to ZWSP and ZWSP to FEFF, but has no case for FEFF, so
  it draws the default character.
- **UTF-16:** the decoders in lvxml.cpp have no surrogate-pair handling.
- **SVG images:** `lunasvgGetImageSource` resolves an external SVG's `<image>` references relative
  to the XHTML file, not the SVG.
- **XPointers:** `createXPointerV1` and `V2` call `getElementNameIndex`, which adds unknown names to
  the document.
- **Collapsed table borders:** there is no comparison with the adjacent cell.

### Plausible, not traced end to end

- percent-encoded footnote IDs (check `convertHref` first)
- re-entrant use of a face's HarfBuzz buffer through fallback
- GIF interlace rows
- widows and orphans in oversized keep-together groups
- an `inline-block` table repeated across pages
- the 16-bit name-ID wrap and the re-sort for each new name

## Overstated, or a policy choice rather than a bug

- **Images with width, height and max-width:** stretching follows CSS 2.1. Keeping the ratio is
  defensible only when the page-size limit (`enforce_page_constraints`) applies.
- **Fonts that fall back to themselves:** they leak only at shutdown, which is negligible for
  KOReader.
- **Unreachable upstream:** the formatter's zero-width loop needs a character over 32 K px wide,
  and the nowrap text-node case needs Blaze's Bold Reading.
- **Theoretical:** the JPEG `setjmp` pointer, and the mutable-node leak (no path shown).
- **Small caps:** already covered on `sc-fixes`, merged as [#764](https://github.com/koreader/crengine/pull/764).

## Plan

The upstream maintainer's view of Kobalt's crengine changes (on the small-caps PR): many are heavy
fixes for small problems, and some aren't worth maintaining. The plan is sorted with that in mind.
Test for each PR: **if a fix needs a new type, cache, index or version bump for something no
reader has reported, leave it out.** Write our own minimal fix rather than porting Blaze's when
theirs has grown extra machinery.

Send small, focused PRs to koreader/crengine. Each needs a minimal reproducer; a test EPUB or HTML
file is enough where there is no test harness. Tiers 1 to 3 are fixes, sorted by priority. Tier 4
lists the speedups one by one and Tier 5 the new features; they need measurements and a design
review first.

### Upstream PRs so far

Progress is tracked in [koreader/crengine#765](https://github.com/koreader/crengine/issues/765).
As of 2026-12-11, five Tier 1 fixes are merged and no PR is open.

| PR | Fix | Merged |
| --- | --- | --- |
| [#770](https://github.com/koreader/crengine/pull/770) | Corner-radius `h v` longhand, with `tests/border-radius.html` | 2026-12-10 |
| [#769](https://github.com/koreader/crengine/pull/769) | MathML `<ms>` hang on empty `lquote`/`rquote`, plus the `rquote` typo | 2026-12-10 |
| [#767](https://github.com/koreader/crengine/pull/767) | `getPageDocumentRange` end scan | 2026-12-08 |
| [#768](https://github.com/koreader/crengine/pull/768) | `Resize` passes the new size to `setScreenSize` | 2026-12-07 |
| [#766](https://github.com/koreader/crengine/pull/766) | Inherited odd-px hanging indent | 2026-12-07 |
| [#764](https://github.com/koreader/crengine/pull/764) | Synthetic small caps improvements (`sc-fixes`, our own fix rather than Blaze's) | 2026-12-07 |

**Next in Tier 1:** the `<msup/>` crash, which #769 didn't cover. After that come the remaining
rare-markup items (`<font size="-4">`, `epub:type` tokens, IDPF key whitespace) and then the
damaged-book fixes.

### Tier 1: send (bugs a real EPUB can trigger)

Each fix is one to five lines, with no rendering change unless noted. Re-checked on 2026-12-07 for
whether book content can reach each one: "confirmed" means reproduced in the emulator with a test
EPUB; the rest is from tracing the code. Items no book can reach moved to Tier 2.

**Suggested order:** the hanging-indent, page-range and `Resize` fixes first, since ordinary books
hit them; then the two MathML fixes (`ms` hang, `<msup/>` crash); then the rest. Items marked
**merged** are done (see the table above). Attach the test
EPUB to each PR as the reproducer.

**How the reproductions were done:** each case is a minimal one-chapter EPUB built with Python's
`zipfile`, loaded through `libkoreader-cre` from the emulator's `luajit` (the headless setup:
register the bundled fonts, `epub.css`, HarfBuzz kerning, 600x800):

- *Hanging indent:* `<div style="text-indent:1em"><div>…</div></div>` drawn to PNG at font size
  22 and 23.
- *Page range:* 300 one-line paragraphs, each starting with a link. For pages 1 to 8, every link
  from `getPageLinks()` was checked with `getPageFromXPointer()`.
- *`Resize`:* `.m{display:none} @media (min-device-width:1000px){.m{display:block}}`, loaded at 600
  or 1200 wide, then resized through 600, 601, 1200 and 1201, re-applying the stylesheet and
  re-rendering each time. The y position of the next paragraph shows whether `.m` is displayed.
  The results were wrong without the fix and right with it (a temporary rebuild, since reverted).
- *MathML:* `<ms lquote="">abc</ms>` and `<ms rquote="">abc</ms>` were killed by a 20 s timeout;
  `<msup/>` segfaulted at `mathml_table_ext.h:991`; `<ms lquote="«" rquote="»">` and a one-child
  `<msup>` rendered normally.
- *U+FEFF:* `AAAA&#xFEFF;BBBB` in Hyperreadable (which has no FEFF glyph) shows `?` only with
  kerning mode 1 and no fallback fonts; in mode 3, or with KOReader's fallback list, it's hidden.

Harness gotcha: the emulator's `fonts/` is a symlink, so font discovery needs `find -L`. Without
it no fonts register and `newDocView` crashes in `propsUpdateDefaults`.

**Ordinary, valid books, with a visible effect:**

- **Hanging indent** (confirmed; **merged**, [#766](https://github.com/koreader/crengine/pull/766)). Any inherited `em`, `ex`, `ch` or `%` text-indent, such as
  `div { text-indent: 1em }` around unstyled child blocks, renders as a hanging indent whenever
  it works out to an odd number of pixels, so at about half of all font sizes (1em is fine at
  22px and hanging at 23px). It's a layout change, so check whether a rendering-hash bump is
  needed. The inheritance code in `lvrend.cpp` (~11195) already copies the hanging bit from the
  parent; it just never clears it. One `else` fixes it, costing at most 1px (as the existing trick
  does). No new length type:

  ```cpp
  if ( parent_style->text_indent.value & 0x00000001 )
      pstyle->text_indent.value |= 0x00000001;
  else
      pstyle->text_indent.value &= ~0x00000001;  // inherited em/% became raw px: odd px isn't "hanging"
  ```

- **`getPageDocumentRange` end scan** (`lvdocview.cpp`, confirmed; **merged**,
  [#767](https://github.com/koreader/crengine/pull/767)). The page range includes the
  next page's first line. With one link per line, `getPageLinks` reported the next page's first
  link on every page tested (8 of 8). That also affects page text and anything else built on the
  page range.
- **`Resize` order** (`lvdocview.cpp`, confirmed; **merged**, [#768](https://github.com/koreader/crengine/pull/768)). After a rotation or resize, `@media
  (min-/max-)device-width` queries are evaluated against an old size. With the fix applied, the
  result matched the current size after every resize. Needs a book whose CSS uses `device-width`.

**Valid books, but rare markup:**

- **MathML `<ms lquote="">` or `rquote=""`** (confirmed; **merged**, [#769](https://github.com/koreader/crengine/pull/769)): an infinite loop, so the book hangs on
  load. An empty quote is valid MathML (it suppresses the quote marks). Same fix: the `rquote`
  typo, which escapes the right quote with the left one (cosmetic).
- **Corner radius `h v` longhand** (`lvstsheet.cpp`; **merged**, [#770](https://github.com/koreader/crengine/pull/770)): valid CSS such as
  `border-top-left-radius: 10px 20px` is dropped.
- **`<font size="-4">`** (or lower): legacy HTML that should give the smallest size renders at the
  largest (unsigned `3 - 4` wraps and clamps to 7). Needs the `<font>` tag; `-1` to `-3` are fine.
- **`epub:type` tokens** (`epubfmt.cpp`): `<nav epub:type="toc landmarks">` isn't found, and the
  landmarks or page list is shown as the TOC instead.
- **IDPF key whitespace** (`epubfmt.cpp`): a unique identifier with internal whitespace (such as
  `ISBN 978…`) gives the wrong key, so obfuscated embedded fonts don't load.
- **`lastWordSrcIndex` init** (`lvtextfm.cpp`): if a line starts with a word that is
  `visibility: hidden` or `color: transparent`, the next word reads it uninitialised. The only
  effect is where an underline or strike-through gap is drawn, so it's rarely visible.
- **Part-count loops** (`lvtinydom.cpp`): any book, but only when the highest element index is an
  exact multiple of 4096 (about 1 in 4096 documents). The last element is then skipped when
  styles are restored from cache and in the style hash.
- **Glyph-cache `refresh()` checks `tail`** (`lvfntman.cpp`): any book once the glyph cache is
  full, but the only effect is that the least recently used glyph isn't refreshed, so it may be
  rendered again. Performance only, nothing visible.

**Damaged or invalid books only:**

- **`<msup/>` with no children** (confirmed; not sent yet, next up): segfault in
  `MathML_fixupTableLayoutForRenderedWidths` (`table[0][0]`). Invalid MathML, but a crash.
- **Parse use-after-free** (`lvtinydom.cpp`): when the OPF, NCX, nav or page-map file fails
  `CheckFormat` (empty, under 30 characters, or with no XML declaration and no `xmlns`).
  `Parse()` itself never fails. The writer's destructor reads the deleted document; usually no
  crash, but ASan would flag it.
- **PNG `storage` leak** (`lvimg.cpp`): a truncated or corrupt PNG leaks a full-size bitmap each
  time it is decoded.
- **GIF** `size_code` bound and copy-loop bound (`lvimg.cpp`): LZW code size 12 or more never
  appears in a valid GIF; the copy loop overruns only on a truncated GIF that lacks its block
  terminator.
- **`EpubItem::nonlinear`** (`epubfmt.cpp`): only when the spine lists the same item twice with
  different `linear` values, which the spec forbids.

### Tier 2: only if the fix stays tiny (hostile or corrupt input only)

Real bugs that no normal book triggers. Send a one-liner if there is one; otherwise drop.

- **Latent: no book content reaches these** (re-checked 2026-12-07). They are clearly wrong, so
  each is fine as a one-liner, but describe them as latent in the PR:
  - ZIP `skip(abspos - m_outpos)` (`lvstream.cpp`, on branch `blaze-zip-forward-seek`). Confirmed
    to crash with a direct forward `Seek`, but every reader of a ZIP entry (parser, fonts, images)
    reads straight through or goes back to 0.
  - `getSegmentRects` offset -1: needs an image start with `includeImages`, which KOReader never
    passes, or a text XPointer without an offset.
  - `UnregisterDocumentFonts(-1)`: needs 16 live documents at once.
  - `char s[16]`: the number is `getPersistenceFlags()`, only 0 or 1, so the name is exactly 16
    bytes (real cache files end in `.1.cr3`). Hygiene only.
  - `LVTocItem` `_percent`: never read uninitialised (render resets it, and the cache sets it).
  - `cr_realloc` on `new[]` (`lstridmap.cpp`): needs more than 512 distinct unknown element or
    attribute names, and is harmless with glibc and bionic.
  - Fallback setters not clearing `_nextFallbackFont`: only when the fallback-font setting is
    changed during a session.
  - U+FEFF in `getReplacementChar`: drawn as `?` only with FreeType shaping (kerning mode 0 or 1)
    and no fallback font that has the glyph. HarfBuzz, KOReader's default, hides it.
  - XPointer parsing with `getElementNameIndex`: only an XPointer naming an element the book
    doesn't have (such as a stale annotation) adds the name to the map.

- Integer overflows: CSS number parsing, 32-bit `scaleForRenderDPI` (widen to 64 bits).
- `epubfmt.cpp` inflate: a plain output size cap. Don't rework the growth logic.
- Cache files: `LVRendPageList::deserialize` count check; `cr3cache.inx` CRC order;
  `writeIndex` checking `updateHeader()`. The cache is our own file, so these only matter on
  corruption.
- Rest of the GIF list (padding bytes, extension offsets, clear-code entry).
- WebP: check `WebPAnimDecoderNew` for null before `WebPAnimDecoderGetInfo` (`lvimg.cpp` ~1757).
- `LDOMNameIdMap` `Clear()`/copy-constructor leak (one-off per document).

Leave out: `crFatalError` on a failed cache write (a policy choice, not a bug fix), the 64 KB
stack array in `saveNodeData` (harmless on our platforms), the 16-bit name-ID wrap and a name-ID
cap (needs more than 65K distinct element names).

### Tier 3: drop or defer (raise only with a real book that shows the problem)

- **Layout features:** collapsed borders against adjacent cells, inline-box pagination, the
  widows/orphans fallback for oversized groups, a nesting-depth limit. crengine's table and
  pagination code is simplified on purpose.
- **Rare but real:** UTF-16 surrogate pairs (needs a DOM version bump), SVG-relative `<image>`
  references. Wait for a user report.
- **"Plausible, not traced" list:** drop all of it. The exception is HarfBuzz buffer re-entrancy
  through fallback, which is worth tracing because it would be a genuine bug.
- **Speedups and new features:** see Tiers 4 and 5. They are kept there so the list stays
  complete, but none is a priority.
- Skip outright: everything in the Kobalt-reader and partial-loading sections.

### Tier 4: speedups worth a closer look

Every item here is new code to maintain, so none goes upstream without a measured gain on ordinary
books. Measure with the `-O2` cold-render recipe, and use the break-hash check to show that line
breaks don't change. Blaze's figures are single trials of one operation, on a Kobo Clara BW, the Qt
emulator or a Mac. They are not whole-book gains. For comparison, our 2026-10-22 profile of a
greedy render put selector matching at about 11% and HarfBuzz shaping at about 37%.

**Small, local changes (try these first):**

- **List numbering** (`getListItemCounters`, `lvtinydom.cpp`/`lvrend.cpp`): numbers each list once,
  instead of counting the previous siblings for every item (n² → n). This only matters for lists
  with thousands of items, such as an index or glossary. Not measured.
- **`findChildIndex` neighbour guess** (`lvtinydom.cpp`): tries the slots next to the last result
  before it scans. This helps flat books with thousands of paragraphs in one body. A wrong guess
  costs only the normal scan. Not measured.
- **ASCII script lookup** (`lvtextfm.cpp`): skips `hb_unicode_script` for ASCII in `measureText` and
  `addLine` (letters are Latin, everything else Common). Not measured.
- **Search folding** (`flushFindTextCanonicalUnits`, `lvtinydom.cpp`): reuses the combining-mark
  buffer instead of freeing it at every segment, and takes a fast path for printable ASCII. On a
  Mac, building the search text took 68 → 35 ms for *Moby-Dick* and 201 → 107 ms for *War and
  Peace*, with the same output.
- **Opaque black glyph blend** (`LVColorDrawBuf::Draw`, 32-bit buffers): for opaque black ink, the
  background weight is exactly 256 minus the coverage. Painting took 5–10% less CPU in the
  emulator, with the same pixels. First check which buffer depth KOReader actually paints into.
- **Overlap check early exit** (`LVHorizontalOverlapMeasurementDrawBuf::Draw`): stops scanning a
  glyph row at the first ink. Same result. Not measured.
- **Glyph cache buckets** (`LVFontLocalGlyphCache`): 32 hash buckets per local cache, built from the
  existing list links. In one probe, 9,744 entries were inspected instead of 169,026. The
  `refresh()` head/tail fix is listed separately (Tier 2).
- **Cache staleness in `ldomDataStorageManager::compact`:** marks the cache file stale only when the
  chunk being dropped hasn't been saved yet. Upstream marks it on every compact, so in a book over
  its storage limit every page turn restarts the staged save, which then writes nothing: 82 steps
  and about 5 ms on a Mac for a book of 160,000 elements. This is small and close to a bug fix;
  first check that KOReader's storage limits let a real book hit it.

**Medium: new mechanism, with a gain on some books:**

- **Selector class index plus ancestor filter** (`css_class_index.cpp`, `css_ancestors.cpp`,
  `lvstsheet.cpp`): the same idea as Blink's RuleSet and WebKit's SelectorFilter. A node visits only
  the selectors for its own classes plus the class-less ones, and a quick ancestor check rejects a
  selector before the full match. Opening a fixture with many class rules took about 1/7 less CPU;
  ordinary books gained little. The cascade order must be kept exactly.
- **Copy-on-write stylesheet `push`/`pop`:** upstream copies every selector chain twice per
  DocFragment. Blaze records the count on `push` and copies only on the first change. This helps
  books with hundreds of fragments and a large stylesheet. Not measured.
- **Lazy hyphenation loading** (`TextLangCfg::getDefaultHyphMethod`): patterns load on first use,
  not for every `lang` tag seen. This helps books that tag a few foreign words. The first use is
  not thread-safe; KOReader formats on one thread.
- **Line-break reuse on reflow** (`paragraphBreaks`, `lvtextfm.cpp`): keeps libunibreak results for
  recent single-text-node paragraphs, so a width or font-size change doesn't run it again. About
  6% on a fixture; too small to see on an ordinary book.
- **Spine-item rows** (`child_rows.cpp`): `elementFromPoint` and `DrawDocument` binary-search the
  spine items instead of testing each one. A page turn took a flat 3.1 ms, against 6.8 ms (at 2%)
  to 26.6 ms (at 95%) with the walk, in a debug build of a 400,000-element book over its storage
  limit. It is large, and matters only for books that exceed the storage limit.
- **Short RTL run cache and single-glyph cache per face** (`fast_shaping.inc`): changing the font
  size on a Hebrew fixture took about 12% less CPU, and about 1M shaping calls were avoided on a
  Japanese reflow. It raises the same invalidation questions as the word cache we rolled back.

**Images (the output isn't pixel-identical, so each needs a visual check on real books):**

- **JPEG at reduced scale:** decodes at 1/2, 1/4 or 1/8 when the image is drawn at that size or
  smaller, and scales each row as it arrives. This cut about a quarter of the decode-and-scale
  CPU for large covers and photos. It needs two new decoder callbacks.
- **PNG one row at a time** (non-interlaced only): peak memory fell from 61 to 30 MiB with the same
  pixels. A decode that fails partway behaves differently.
- **WebP header-only size:** reads the size from the first 64 bytes instead of the whole file, and
  decodes still images with `WebPDecode` at a reduced size. Separately, our `LVWebpImageSource`
  calls `WebPAnimDecoderGetInfo` without checking that `WebPAnimDecoderNew` returned non-null
  (`lvimg.cpp` ~1757). That check is a Tier 2 one-liner on its own.
- **SVG size from the root element:** when `width`/`height` are plain numbers or px, the size comes
  from the first 1 KB and LunaSVG isn't run until the image is drawn. *Calculus Made Easy* (2,273
  MathJax SVGs) opened in 122 ms instead of 211 ms. A broken SVG with a valid root then draws blank
  instead of the 16×16 placeholder.

**Font registration (needs KOReader-side work too):**

- **`RegisterStaticFontFace`:** registers a face from known family, weight and style without
  opening the file, which opens when text first needs it. A Latin book then never opens a large
  CJK collection. KOReader already caches font metadata that could feed it. Not measured.
- **Archive opened once:** `LoadDocument` and `ImportEpubDocument` can take an already-open
  archive, which saves one central-directory read. Small, and not measured.

**Skip:**

- The shaped-word cache: we rolled back our own on 2026-10-26, and Blaze turns theirs on only for
  books over 250,000 characters.
- Packed hyphenation: a new file format and build step. It loaded German 95% faster on a Clara BW;
  revisit only if pattern load time is reported.
- Reusing an open font for the catalog, and the content-addressed font directory: both fit Kobo's
  font setup, not ours.
- The NCX page-list parse: we already read `ncx/pageList`; Blaze only skips building the `navMap`
  DOM.

### Tier 5: new features that fit KOReader (need a proper design review)

These are real features rather than fixes, and each needs a design review before any code goes
upstream.  For each one, the first step is an issue or design note, not
a PR.

- **Flexbox** (`display: flex` and `inline-flex`; `flex_rows.inc`, `css_d_flex`, `Blaze:` comments
  in `lvrend.cpp` and `lvstsheet.cpp`). Rows support wrapping, grow and shrink, `flex-basis`,
  percentage widths, `gap`, main-axis alignment, single-line cross-axis alignment and auto margins.
  Forward columns stack their children. `@supports (display: flex)` stays false, because general
  nested layouts and splitting side-by-side items across pages aren't supported. Newer EPUBs use
  flex for figure and caption rows and similar layouts, which we render as plain blocks today, so
  this is probably the most useful feature on the list. Pagination of flex rows is the part that
  needs the most review.
- **Vertical writing** (`writing-mode: vertical-rl`; `extensions/vertical/`, adapted from
  m-tky/crengine). It covers Japanese vertical text with upright and rotated glyphs, ruby,
  `text-emphasis`, tate-chu-yoko and logical properties. Each page records its own writing mode,
  so a horizontal section in a vertical book gets horizontal pages. `vertical-lr` and the sideways
  modes are missing. This is very large: it touches `lvrend`, `lvtextfm`, `lvfntman`,
  `lvpagesplitter` and `lvdocview`, and the frontend would need to handle page direction and hit
  testing.
- **`object-fit: contain`** for images (Blaze lists it as a bug fix): adds a computed-style field and
  fits and centres the image inside its box at paint time, without changing line layout. This is
  the smallest item here, and could move earlier if a book shows the problem.
- **EPUB manifest fallbacks** (`spine_fallback.h`): a spine item in a format we can't read follows
  its manifest `fallback` chain, and links to the original item still reach the chapter. It is
  self-contained in `epubfmt.cpp`. The feature is valid EPUB but rarely used.
- **Thai emergency line breaks** (`insideThaiLetterGroup`, `lvtextfm.cpp`): when a Thai line has no
  legal break, it breaks between letter groups rather than inside one. Small. Check it against our
  current Thai handling first.
- **Images in navigation labels** (`nav_labels.h`): a TOC entry that holds only an image takes its
  label from `alt` or `title`, and keeps the image path. Showing the image would need frontend
  work.
- **DTBook spine items** (`application/x-dtbook+xml`) in EPUB 2: small, and rare.

Not listed: Blaze's reader-policy options (paragraph defaults, optical-size setting, light-weight
policy, dropping margin-only pages, relative font sizes) and partial loading. They serve Kobalt's
own reader and don't fit KOReader's settings.
