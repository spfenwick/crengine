# Review of Blaze's UPSTREAM.md

Source: https://github.com/nicoverbruggen/kobalt/blob/develop/src/engine/blaze/UPSTREAM.md
(Blaze is the kobalt crengine fork. It is based on our `a459d926`.)

Reviewed 2026-11-29 by reading our source at `a459d926`, plus the `sc-fixes` small-caps commits.
About 35 of the ~45 bug and hardening entries checked hold up. Nothing was built or run, so each
fix still needs a reproducer before it goes upstream.

## Confirmed in our source

### Crashes, undefined behaviour and memory errors (small fixes)

- **Parse failure use-after-free:** `LVParseXMLStream` and `LVParseHTMLStream` (lvtinydom.cpp) run
  `delete doc` while `ldomDocumentWriter` is still alive. Its destructor then reads
  `_document->isDefStyleSet()`. A damaged OPF, NCX or `container.xml` reaches this. Fix: delete the
  document after the writer's scope ends.
- **ZIP forward seek:** `LVZipDecodeStream::Seek` (lvstream.cpp) calls `skip(abspos - total_out)`,
  but `skip()` counts from `m_outpos`. It stops one buffer early, and the next `Read` copies a
  negative length. Fix: `skip(abspos - m_outpos)`.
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
- **Small caps:** already covered on `sc-fixes`.

## Plan

Send small, focused PRs to koreader/crengine, each with a minimal reproducer. A test EPUB or HTML
file is enough where there is no test harness.

1. **Crash and undefined-behaviour fixes**, about 6 PRs grouped by file:
   - `lvimg.cpp`: PNG leak, GIF hardening, zero-size and overflow guards.
   - `lvtinydom.cpp`: parse use-after-free, part count, `getSegmentRects`,
     `UnregisterDocumentFonts(-1)`, `snprintf`, the stack array replaced by a reused
     `std::vector`, `_percent` init.
   - `lstridmap.cpp`: the name map fixes.
   - `lvstream.cpp`: the ZIP `skip` offset.
   - `mathml*`: the empty-script guard and the quote loop.
   - `lvstsheet.cpp` and `lvrend.cpp` overflows: CSS numbers, legacy font size, 64-bit DPI
     scaling and ratio products.
   - `epubfmt.cpp`: the inflate limit and doubling growth.

   These are low risk with no change in rendering.
2. **Visible bugs.** Each needs a test file and a check on whether the cache or DOM version must be
   bumped:
   - The hanging-indent bug gets its own length type (`css_val_screen_px_hanging`). It touches
     layout, so it needs a rendering-hash bump.
   - The rest: `getPageDocumentRange`, IDPF key, `epub:type` tokens, per-slot `linear`, `Resize`,
     cache index CRC, `writeIndex` result, corner-radius longhand, fallback reset, glyph-cache
     head, U+FEFF, XPointer lookup with `findElementNameIndex`.
   - UTF-16 surrogates and SVG-relative references are a bit larger. UTF-16 needs a DOM version
     bump.
3. **Larger layout changes** (discuss with the upstream maintainer first): collapsed borders
   against adjacent cells, inline-box pagination, widows and orphans fallback, a nesting-depth
   limit, a cap on name IDs.
4. **Speedups.** Prototype each one and measure it with the `-O2` cold-render recipe and the
   break-hash check:
   - Cheap and safe: list numbering (currently n²), `findChildIndex` neighbour guess,
     copy-on-write stylesheet `push`/`pop`, lazy hyphenation loading, ASCII script fast path,
     search-folding buffer reuse.
   - Medium: selector class index plus ancestor filter. Our profile shows selector matching at
     11%.
   - Image work, with a visual check: JPEG decoding at reduced scale, PNG one row at a time, WebP
     header-only size.
   - Skip: the shaped-word cache (we already rolled back our own), packed hyphenation, and
     everything in the Kobalt-reader and partial-loading sections.
