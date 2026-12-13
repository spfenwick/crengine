#!/usr/bin/env python3
"""Generate test EPUBs for compare_partial_render.

Each EPUB is built to exercise one aspect of partial rerendering:

  basic.epub               chapters of varied length and block content
  footnotes-separate.epub  in-page footnotes whose bodies live in a separate
                           notes file (a different DocFragment)
  footnotes-same.epub      in-page footnotes whose bodies live in the same
                           chapter as their links (control for the above)
  short-chapters.epub      many chapters shorter than a page, to test
                           fragment boundaries when chapters don't start on
                           a new page (run the harness with --no-chapter-breaks)
  margins.epub             large top/bottom margins on the first/last block of
                           each chapter, to test margin collapsing between
                           DocFragments
  late-styles.epub         CSS with :last-child, which needs all styles to be
                           computed again once the book is loaded, and TOC
                           entries targeting headings instead of files

Footnote edge cases, each made in two variants, "-same" (notes in the same
chapter as their links) and "-separate" (notes in a separate notes file):

  fn-contexts-*.epub       links inside table cells, list items, blockquotes
                           and floats
  fn-multiref-*.epub       the same note linked several times, on different
                           pages
  fn-long-*.epub           notes long enough to be split across pages
  fn-before-same.epub      notes placed at the start of the chapter, before
                           their links (same chapter only)
  fn-nonlinear.epub        separate notes file marked linear="no" in the spine
  fn-structs-*.epub        notes in a separate file, made of other elements than
                           <aside>: list items (list), paragraphs in list items
                           (list-p), blocks in a container with a CSS width
                           (width), nested elements all with the in-page hint
                           (nested, nested-div), notes with two ids, both linked (two-ids),
                           and links with the in-page hint (hinted-links)
  fn-nohint-separate.epub  like fn-*-separate but without the in-page hint in
                           the book CSS (use with the harness --extra-css)

For timing, larger books (40 chapters of about 20 pages each):

  large-plain.epub         no footnotes
  large-same.epub          footnotes in each chapter
  large-separate.epub      footnotes in a separate notes file

All content is generated from a fixed seed, so output is reproducible.

Usage: make_partial_render_test_epubs.py OUTPUT_DIR
"""

import os
import random
import sys
import zipfile

WORDS = (
    "the of and a to in is was that for on with as by at from his her they "
    "which be this have had not are but one all were when there an their what "
    "so out if about who them would been more into time only could new some "
    "river mountain lantern harbour whisper garden window evening shadow "
    "kingdom ordinary remarkable circumstances notwithstanding extraordinarily "
    "incomprehensible responsibilities characteristically internationalisation "
    "conversation archipelago meanwhile otherwise underneath somewhere"
).split()

CONTAINER_XML = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:schemas:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
"""

BASE_CSS = """
body { margin: 0; }
h1 { margin-top: 1.5em; margin-bottom: 1em; text-align: center; }
h2 { margin-top: 1.2em; margin-bottom: 0.6em; }
p { margin: 0; text-indent: 1.5em; text-align: justify; }
p.first { text-indent: 0; }
blockquote { margin: 1em 2em; font-style: italic; }
ul, ol { margin: 0.8em 0; }
table { border-collapse: collapse; margin: 1em auto; }
td, th { border: 1px solid black; padding: 0.2em 0.5em; }
pre { margin: 1em 0; font-size: 80%; }
a.noteref { vertical-align: super; font-size: 70%; }
.footnote { -cr-hint: footnote-inpage; font-size: 80%; }
.big-top { margin-top: 6em; }
.big-bottom { margin-bottom: 5em; }
"""


class Text:
    def __init__(self, seed):
        self.rng = random.Random(seed)

    def sentence(self, min_words=6, max_words=22):
        n = self.rng.randint(min_words, max_words)
        words = [self.rng.choice(WORDS) for _ in range(n)]
        words[0] = words[0].capitalize()
        return " ".join(words) + self.rng.choice([".", ".", ".", "?", "!"])

    def paragraph(self, min_s=2, max_s=8):
        return " ".join(self.sentence() for _ in range(self.rng.randint(min_s, max_s)))


def xhtml(title, body):
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>{title}</title><link rel="stylesheet" type="text/css" href="style.css"/></head>
<body>
{body}
</body>
</html>
"""


def write_epub(path, title, chapters, css=BASE_CSS, nonlinear=(), toc_anchor=""):
    """chapters: list of (filename, xhtml_string); nonlinear: filenames with linear="no";
    toc_anchor: "#id" to add to the TOC entries targets."""
    manifest = [
        '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
        '<item id="style" href="style.css" media-type="text/css"/>',
        # Stored, incompressible padding: crengine only creates a cache file
        # (required for partial rerendering) for files of at least 30 KB.
        '<item id="padding" href="padding.bin" media-type="application/octet-stream"/>',
    ]
    spine = []
    nav = []
    for i, (fname, _) in enumerate(chapters):
        cid = f"c{i:03d}"
        manifest.append(f'<item id="{cid}" href="{fname}" media-type="application/xhtml+xml"/>')
        linear = ' linear="no"' if fname in nonlinear else ""
        spine.append(f'<itemref idref="{cid}"{linear}/>')
        nav.append(f'<navPoint id="n{i}" playOrder="{i + 1}"><navLabel><text>{fname}</text>'
                   f'</navLabel><content src="{fname}{toc_anchor}"/></navPoint>')
    opf = f"""<?xml version="1.0" encoding="UTF-8"?>
<package version="2.0" xmlns="http://www.idpf.org/2007/opf" unique-identifier="bookid">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:title>{title}</dc:title>
    <dc:creator>crengine test suite</dc:creator>
    <dc:identifier id="bookid">urn:uuid:partial-render-{title}</dc:identifier>
    <dc:language>en</dc:language>
  </metadata>
  <manifest>
    {chr(10).join('    ' + m for m in manifest).strip()}
  </manifest>
  <spine toc="ncx">
    {chr(10).join('    ' + s for s in spine).strip()}
  </spine>
</package>
"""
    ncx = f"""<?xml version="1.0" encoding="UTF-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="urn:uuid:partial-render-{title}"/></head>
  <docTitle><text>{title}</text></docTitle>
  <navMap>
    {chr(10).join('    ' + n for n in nav).strip()}
  </navMap>
</ncx>
"""
    padding = random.Random(title).randbytes(40 * 1024)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip", zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", CONTAINER_XML, zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/content.opf", opf, zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/toc.ncx", ncx, zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/style.css", css, zipfile.ZIP_DEFLATED)
        z.writestr("OEBPS/padding.bin", padding, zipfile.ZIP_STORED)
        for fname, content in chapters:
            z.writestr("OEBPS/" + fname, content, zipfile.ZIP_DEFLATED)


def make_basic(out):
    t = Text(1)
    chapters = []
    # Chapter lengths in paragraphs: a mix of very short and long chapters.
    lengths = [3, 25, 8, 60, 1, 15, 40, 5, 30, 12]
    for i, n in enumerate(lengths):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(n):
            cls = ' class="first"' if j == 0 else ""
            parts.append(f"<p{cls}>{t.paragraph()}</p>")
            r = t.rng.random()
            if r < 0.08:
                parts.append(f"<h2>Section {i + 1}.{j}</h2>")
            elif r < 0.14:
                parts.append(f"<blockquote><p>{t.paragraph(1, 3)}</p></blockquote>")
            elif r < 0.18:
                items = "".join(f"<li>{t.sentence(3, 10)}</li>" for _ in range(t.rng.randint(2, 6)))
                parts.append(f"<ul>{items}</ul>")
            elif r < 0.21:
                rows = "".join(
                    "<tr>" + "".join(f"<td>{t.sentence(1, 4)}</td>" for _ in range(3)) + "</tr>"
                    for _ in range(t.rng.randint(2, 8)))
                parts.append(f"<table>{rows}</table>")
            elif r < 0.23:
                parts.append("<pre>" + "\n".join(t.sentence(2, 6) for _ in range(4)) + "</pre>")
        chapters.append((f"ch{i + 1:02d}.xhtml", xhtml(f"Chapter {i + 1}", "\n".join(parts))))
    write_epub(os.path.join(out, "basic.epub"), "basic", chapters)


def make_footnotes(out, separate):
    t = Text(2)
    chapters = []
    notes = []
    note_no = 0
    for i in range(8):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        chapter_notes = []
        for j in range(t.rng.randint(15, 35)):
            text = t.paragraph()
            if t.rng.random() < 0.45:
                note_no += 1
                nid = f"note{note_no}"
                target = f"notes.xhtml#{nid}" if separate else f"#{nid}"
                text += (f' <a class="noteref" epub:type="noteref" id="ref{note_no}" '
                         f'href="{target}">{note_no}</a>')
                # Notes of very different lengths, so their height matters.
                body = t.paragraph(1, t.rng.choice([1, 1, 2, 4]))
                note = (f'<aside class="footnote" epub:type="footnote" id="{nid}">'
                        f'<p class="first">{note_no}. {body}</p></aside>')
                (notes if separate else chapter_notes).append(note)
            cls = ' class="first"' if j == 0 else ""
            parts.append(f"<p{cls}>{text}</p>")
        parts.extend(chapter_notes)
        chapters.append((f"ch{i + 1:02d}.xhtml", xhtml(f"Chapter {i + 1}", "\n".join(parts))))
    if separate:
        chapters.append(("notes.xhtml", xhtml("Notes", "<h1>Notes</h1>\n" + "\n".join(notes))))
    name = "footnotes-separate.epub" if separate else "footnotes-same.epub"
    write_epub(os.path.join(out, name), name[:-5], chapters)


def make_short_chapters(out):
    t = Text(3)
    chapters = []
    for i in range(40):
        parts = [f"<h2>Part {i + 1}</h2>"]
        for j in range(t.rng.randint(1, 4)):
            cls = ' class="first"' if j == 0 else ""
            parts.append(f"<p{cls}>{t.paragraph(1, 4)}</p>")
        chapters.append((f"part{i + 1:02d}.xhtml", xhtml(f"Part {i + 1}", "\n".join(parts))))
    write_epub(os.path.join(out, "short-chapters.epub"), "short-chapters", chapters)


def make_margins(out):
    t = Text(4)
    chapters = []
    for i in range(10):
        parts = [f'<h1 class="big-top">Chapter {i + 1}</h1>']
        n = t.rng.randint(2, 20)
        for j in range(n):
            cls = "first" if j == 0 else ""
            if j == n - 1:
                cls += " big-bottom"
            parts.append(f'<p class="{cls.strip()}">{t.paragraph()}</p>')
        chapters.append((f"ch{i + 1:02d}.xhtml", xhtml(f"Chapter {i + 1}", "\n".join(parts))))
    write_epub(os.path.join(out, "margins.epub"), "margins", chapters)


def make_late_styles(out):
    t = Text(5)
    chapters = []
    for i in range(10):
        parts = [f'<h1 id="heading">Chapter {i + 1}</h1>']
        for _ in range(t.rng.randint(2, 20)):
            paras = "".join(f"<p>{t.paragraph(1, 3)}</p>" for _ in range(t.rng.randint(1, 4)))
            parts.append(f'<div class="group">{paras}</div>')
        chapters.append((f"ch{i + 1:02d}.xhtml", xhtml(f"Chapter {i + 1}", "\n".join(parts))))
    write_epub(os.path.join(out, "late-styles.epub"), "late-styles", chapters,
               css=BASE_CSS + ".group p:last-child { margin-bottom: 2em; font-style: italic; }\n",
               toc_anchor="#heading")


class FootnoteBook:
    """Builds chapters with links to notes, placed in the same chapter or in a
    separate notes.xhtml."""

    def __init__(self, seed, separate, notes_first=False):
        self.t = Text(seed)
        self.separate = separate
        self.notes_first = notes_first
        self.no = 0
        self.notes = []          # separate notes
        self.chapter_notes = []  # notes of the chapter being built

    def new_note(self, body_paragraphs=None):
        t = self.t
        self.no += 1
        nid = f"note{self.no}"
        n = body_paragraphs or t.rng.choice([1, 1, 2, 4])
        paras = [f'<p class="first">{self.no}. {t.paragraph(1, 3)}</p>']
        paras += [f"<p>{t.paragraph()}</p>" for _ in range(n - 1)]
        note = f'<aside class="footnote" epub:type="footnote" id="{nid}">{"".join(paras)}</aside>'
        (self.notes if self.separate else self.chapter_notes).append(note)
        return nid

    def link(self, nid, label=None):
        target = f"notes.xhtml#{nid}" if self.separate else f"#{nid}"
        return (f'<a class="noteref" epub:type="noteref" href="{target}">'
                f'{label or nid[4:]}</a>')

    def end_chapter(self, parts, i):
        if self.notes_first:
            parts = parts[:1] + self.chapter_notes + parts[1:]
        else:
            parts = parts + self.chapter_notes
        self.chapter_notes = []
        return (f"ch{i + 1:02d}.xhtml", xhtml(f"Chapter {i + 1}", "\n".join(parts)))

    def chapters_with_notes_file(self, chapters):
        if self.separate:
            chapters.append(("notes.xhtml", xhtml("Notes", "<h1>Notes</h1>\n" + "\n".join(self.notes))))
        return chapters


FLOAT_CSS = BASE_CSS + """
.sidebar { float: right; width: 40%; margin: 0.5em 0 0.5em 1em; border: 1px solid black; padding: 0.3em; }
"""


def make_fn_contexts(out, separate):
    b = FootnoteBook(10, separate)
    t = b.t
    chapters = []
    for i in range(6):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(t.rng.randint(10, 20)):
            parts.append(f"<p>{t.paragraph()}</p>")
            kind = j % 5
            if kind == 0:
                rows = "".join(
                    "<tr>" + "".join(f"<td>{t.sentence(2, 6)} {b.link(b.new_note())}</td>"
                                     for _ in range(2)) + "</tr>"
                    for _ in range(t.rng.randint(1, 3)))
                parts.append(f"<table>{rows}</table>")
            elif kind == 1:
                items = "".join(f"<li>{t.sentence(3, 10)} {b.link(b.new_note())}</li>"
                                for _ in range(t.rng.randint(2, 4)))
                parts.append(f"<ul>{items}</ul>")
            elif kind == 2:
                parts.append(f"<blockquote><p>{t.paragraph(1, 3)} {b.link(b.new_note())}</p></blockquote>")
            elif kind == 3:
                parts.append(f'<div class="sidebar"><p class="first">{t.paragraph(1, 2)} '
                             f'{b.link(b.new_note())}</p></div>')
        chapters.append(b.end_chapter(parts, i))
    name = f"fn-contexts-{'separate' if separate else 'same'}"
    write_epub(os.path.join(out, name + ".epub"), name, b.chapters_with_notes_file(chapters), css=FLOAT_CSS)


def make_fn_multiref(out, separate):
    b = FootnoteBook(11, separate)
    t = b.t
    chapters = []
    for i in range(6):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        shared = [b.new_note() for _ in range(3)]
        for j in range(t.rng.randint(20, 35)):
            text = t.paragraph()
            if t.rng.random() < 0.5:
                # Mostly links to the chapter's shared notes, on different pages.
                nid = t.rng.choice(shared) if t.rng.random() < 0.7 else b.new_note()
                text += " " + b.link(nid)
            parts.append(f"<p>{text}</p>")
        chapters.append(b.end_chapter(parts, i))
    name = f"fn-multiref-{'separate' if separate else 'same'}"
    write_epub(os.path.join(out, name + ".epub"), name, b.chapters_with_notes_file(chapters))


def make_fn_long(out, separate):
    b = FootnoteBook(12, separate)
    t = b.t
    chapters = []
    for i in range(5):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(t.rng.randint(15, 25)):
            text = t.paragraph()
            if t.rng.random() < 0.25:
                text += " " + b.link(b.new_note(t.rng.randint(3, 12)))
            parts.append(f"<p>{text}</p>")
        chapters.append(b.end_chapter(parts, i))
    name = f"fn-long-{'separate' if separate else 'same'}"
    write_epub(os.path.join(out, name + ".epub"), name, b.chapters_with_notes_file(chapters))


def make_fn_before(out):
    b = FootnoteBook(13, separate=False, notes_first=True)
    t = b.t
    chapters = []
    for i in range(6):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(t.rng.randint(15, 30)):
            text = t.paragraph()
            if t.rng.random() < 0.4:
                text += " " + b.link(b.new_note())
            parts.append(f"<p>{text}</p>")
        chapters.append(b.end_chapter(parts, i))
    write_epub(os.path.join(out, "fn-before-same.epub"), "fn-before-same", chapters)


def make_fn_simple_separate(out, name, seed, css=BASE_CSS, nonlinear=False):
    b = FootnoteBook(seed, separate=True)
    t = b.t
    chapters = []
    for i in range(6):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(t.rng.randint(15, 30)):
            text = t.paragraph()
            if t.rng.random() < 0.4:
                text += " " + b.link(b.new_note())
            parts.append(f"<p>{text}</p>")
        chapters.append(b.end_chapter(parts, i))
    write_epub(os.path.join(out, name + ".epub"), name, b.chapters_with_notes_file(chapters),
               css=css, nonlinear=("notes.xhtml",) if nonlinear else ())


# name: (start of notes, note, end of notes, additional CSS)
NOTE_STRUCTS = {
    "list": ("<ol>", '<li class="footnote" id="{nid}"><p>{a}</p><p>{b}</p></li>', "</ol>", ""),
    "list-p": ("<ul>", '<li><p class="footnote" id="{nid}">{a} {b}</p></li>', "</ul>", ""),
    "width": ('<div class="notes">', '<div class="footnote" id="{nid}"><p>{a}</p><p>{b}</p></div>', "</div>",
              ".notes { width: 70%; }"),
    "nested": ("<ul>", '<li class="footnote"><p>{a}</p><p class="footnote" id="{nid}">{b}</p></li>', "</ul>", ""),
    "nested-div": ("", '<div class="footnote"><p>{a}</p><p class="footnote" id="{nid}">{b}</p></div>', "", ""),
    "two-ids": ("", '<div class="footnote" id="{nid}"><p id="{nid}-p">{a} {b}</p></div>', "", ""),
    "hinted-links": ("", '<div class="footnote" id="{nid}"><p><a href="{back}">^</a> {a} {b}</p></div>', "", ""),
}


def make_fn_struct(out, struct):
    before, note, after, css = NOTE_STRUCTS[struct]
    t = Text(16)
    chapters = []
    notes = []
    for i in range(5):
        fname = f"ch{i + 1:02d}.xhtml"
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(20):
            text = t.paragraph()
            if j % 3 == 0:
                no = len(notes) + 1
                nid = f"note{no}"
                cls = "noteref footnote" if struct == "hinted-links" else "noteref"
                text += f' <a class="{cls}" id="ref{no}" href="notes.xhtml#{nid}">{no}</a>'
                if struct == "two-ids":
                    text += f' and <a class="{cls}" href="notes.xhtml#{nid}-p">{no}</a>'
                notes.append(note.format(nid=nid, back=f"{fname}#ref{no}", a=f"{no}. {t.paragraph(1, 2)}",
                                         b=t.paragraph(1, 2)))
            parts.append(f"<p>{text}</p>")
        chapters.append((fname, xhtml(f"Chapter {i + 1}", "\n".join(parts))))
    chapters.append(("notes.xhtml", xhtml("Notes", "\n".join(["<h1>Notes</h1>", before] + notes + [after]))))
    name = f"fn-structs-{struct}"
    write_epub(os.path.join(out, name + ".epub"), name, chapters, css=BASE_CSS + css)


def make_large(out, name, seed, notes):
    """A book of realistic size for timing: 40 chapters of about 20 pages each.
    notes: None (no footnotes), "same" or "separate"."""
    b = FootnoteBook(seed, separate=(notes == "separate"))
    t = b.t
    chapters = []
    for i in range(40):
        parts = [f"<h1>Chapter {i + 1}</h1>"]
        for j in range(t.rng.randint(30, 50)):
            text = t.paragraph(4, 10)
            if notes and t.rng.random() < 0.3:
                text += " " + b.link(b.new_note())
            parts.append(f"<p>{text}</p>")
        chapters.append(b.end_chapter(parts, i))
    write_epub(os.path.join(out, name + ".epub"), name, b.chapters_with_notes_file(chapters))


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(1)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    make_basic(out)
    make_footnotes(out, separate=True)
    make_footnotes(out, separate=False)
    make_short_chapters(out)
    make_margins(out)
    make_late_styles(out)
    for separate in (False, True):
        make_fn_contexts(out, separate)
        make_fn_multiref(out, separate)
        make_fn_long(out, separate)
    make_fn_before(out)
    make_fn_simple_separate(out, "fn-nonlinear", 14, nonlinear=True)
    make_fn_simple_separate(out, "fn-nohint-separate", 15,
                            css=BASE_CSS.replace("-cr-hint: footnote-inpage; ", ""))
    for struct in NOTE_STRUCTS:
        make_fn_struct(out, struct)
    # Larger books, for timing (compare_partial_render --time-first-page)
    make_large(out, "large-plain", 20, None)
    make_large(out, "large-same", 21, "same")
    make_large(out, "large-separate", 22, "separate")
    for f in sorted(os.listdir(out)):
        if f.endswith(".epub"):
            print(os.path.join(out, f), os.path.getsize(os.path.join(out, f)))


if __name__ == "__main__":
    main()
