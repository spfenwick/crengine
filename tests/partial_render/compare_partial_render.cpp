// compare_partial_render: check whether partial rerendering produces the same
// pages as a full rendering.
//
// For one EPUB, it:
//   1. loads and fully renders the book at the initial font size, enables
//      partial rerendering, then changes the font size;
//   2. visits every DocFragment in the chosen order, drawing a page in each so
//      it gets partially rerendered, then sweeps all pages until no more
//      partial rerenderings happen;
//   3. records every page: its content range (xpointers), its footnotes and a
//      hash of the drawn pixels;
//   4. disables partial rerendering, which forces a full rerendering of the
//      same view, and records every page again (the reference);
//   5. optionally, also records a freshly loaded document rendered directly
//      at the final font size (a check that the reference itself is stable).
//
// Pages are compared per DocFragment (the k-th page starting in fragment f in
// one rendering against the k-th in the other), so that a difference in one
// chapter does not show up as differences in all following chapters.
//
// Exit status: 0 if all pages are pixel-identical, 1 if any differ, 2 on error.

#include "lvdocview.h"
#include "lvfntman.h"
#include "lvrend.h"
#include "lvtinydom.h"
#include "fb2def.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

struct Options {
    std::string epub;
    std::string css_file;
    std::vector<std::string> fonts;
    std::string face;
    int width = 600;
    int height = 800;
    int margin = 20;
    int from_font = 22;
    int to_font = 28;
    std::string order = "sequential"; // sequential | reverse | shuffle
    bool no_chapter_breaks = false;
    bool footnotes = true;
    bool fresh_reference = true;
    std::string cache_dir = "/tmp/compare_partial_render_cache";
    std::string dump_dir;   // when set, write images of differing pages here
    int max_report = 20;    // max differing pages listed
    bool verbose = false;
    bool list_pages = false;
    bool legacy = false;
    long block_flags = -1;  // block rendering flags (-1: default, full featured)
    bool time_first_page = false;
    std::string chapters;   // for --time-first-page: comma-separated fragment indexes
    int repeat = 3;
    bool first_open = false; // partial rendering at first open, instead of after a font change
    std::vector<std::string> extra_css; // stylesheets appended to the main one
};

// A page as drawn while visiting fragments, before the final capture
struct DrawRec {
    std::string start;
    unsigned long long hash;
    std::string when;
};

struct PageRec {
    int fragment = -1;        // index of the DocFragment the page starts in
    int index_in_fragment = 0;
    int y = 0;
    int h = 0;
    std::string start;        // xpointer of page start
    std::string end;          // xpointer of page end
    std::string footnotes;    // summary of footnotes: "count:total_height"
    int flow = 0;             // 0 = linear, >0 = non-linear flow
    std::string footnotes_detail; // each footnote area: start+height
    unsigned long long hash = 0;
    std::string raw_path;     // raw pixels, when dumping
};

static void usage() {
    fprintf(stderr,
        "usage: compare_partial_render [options] BOOK.epub\n"
        "  --css FILE            main stylesheet (eg. cr3gui/data/html5.css)  [required]\n"
        "  --font FILE           register a font file (repeatable)            [required]\n"
        "  --face NAME           default font face name\n"
        "  --page WxH            page size in pixels (default 600x800)\n"
        "  --margin N            page margins in pixels (default 20)\n"
        "  --from-font N         initial font size (default 22)\n"
        "  --to-font N           font size after the change (default 28)\n"
        "  --order O             fragment visit order: sequential, reverse, shuffle\n"
        "  --no-chapter-breaks   append 'DocFragment { page-break-before: auto !important }'\n"
        "  --no-footnotes        disable in-page footnotes\n"
        "  --no-fresh-reference  skip the fresh-load reference check\n"
        "  --cache-dir DIR       crengine cache dir (default /tmp/compare_partial_render_cache)\n"
        "  --dump-dir DIR        write PPM images (partial | full | diff) of differing pages\n"
        "  --max-report N        list at most N differing pages (default 20)\n"
        "  --extra-css FILE      append a stylesheet to the main one (repeatable)\n"
        "  --legacy              use legacy (non enhanced) block rendering\n"
        "  --block-flags N       block rendering flags (eg. 0x03375131, KOReader's \"book\" mode)\n"
        "  --time-first-page     instead of comparing, time the first page drawn after the\n"
        "                        font change, with partial and with full rerendering\n"
        "  --chapters LIST       with --time-first-page: fragment indexes (eg. 0,10,20), default\n"
        "                        first, middle and last\n"
        "  --repeat N            with --time-first-page: repetitions, fastest kept (default 3)\n"
        "  --first-open          test (or time) the partial rendering done when opening the\n"
        "                        book for the first time (font --from-font), instead of the\n"
        "                        partial rerendering after a font change; with --to-font,\n"
        "                        then draw the first page and change the font size\n"
        "  --list-pages          print the page lists of each rendering\n"
        "  -v                    verbose\n");
}

static bool parseArgs(int argc, char ** argv, Options & o) {
    bool to_font_set = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&](const char * name) -> const char * {
            if (i + 1 >= argc) {
                fprintf(stderr, "missing value for %s\n", name);
                exit(2);
            }
            return argv[++i];
        };
        if (a == "--css") o.css_file = next("--css");
        else if (a == "--font") o.fonts.push_back(next("--font"));
        else if (a == "--face") o.face = next("--face");
        else if (a == "--page") {
            if (sscanf(next("--page"), "%dx%d", &o.width, &o.height) != 2) return false;
        }
        else if (a == "--margin") o.margin = atoi(next("--margin"));
        else if (a == "--from-font") o.from_font = atoi(next("--from-font"));
        else if (a == "--to-font") { o.to_font = atoi(next("--to-font")); to_font_set = true; }
        else if (a == "--order") o.order = next("--order");
        else if (a == "--no-chapter-breaks") o.no_chapter_breaks = true;
        else if (a == "--no-footnotes") o.footnotes = false;
        else if (a == "--no-fresh-reference") o.fresh_reference = false;
        else if (a == "--cache-dir") o.cache_dir = next("--cache-dir");
        else if (a == "--dump-dir") o.dump_dir = next("--dump-dir");
        else if (a == "--max-report") o.max_report = atoi(next("--max-report"));
        else if (a == "-v") o.verbose = true;
        else if (a == "--list-pages") o.list_pages = true;
        else if (a == "--legacy") o.legacy = true;
        else if (a == "--block-flags") o.block_flags = strtol(next("--block-flags"), NULL, 0);
        else if (a == "--time-first-page") o.time_first_page = true;
        else if (a == "--chapters") o.chapters = next("--chapters");
        else if (a == "--repeat") o.repeat = atoi(next("--repeat"));
        else if (a == "--first-open") o.first_open = true;
        else if (a == "--extra-css") o.extra_css.push_back(next("--extra-css"));
        else if (!a.empty() && a[0] == '-') { fprintf(stderr, "unknown option %s\n", a.c_str()); return false; }
        else o.epub = a;
    }
    if (o.first_open && !to_font_set)
        o.to_font = o.from_font;
    if (o.order != "sequential" && o.order != "reverse" && o.order != "shuffle") return false;
    return !o.epub.empty() && !o.css_file.empty() && !o.fonts.empty();
}

static std::string readFile(const std::string & path) {
    std::string s;
    FILE * f = fopen(path.c_str(), "rb");
    if (!f) return s;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

static void removeDirContents(const std::string & dir) {
    DIR * d = opendir(dir.c_str());
    if (!d) return;
    while (struct dirent * e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        unlink((dir + "/" + e->d_name).c_str());
    }
    closedir(d);
}

static void makeDirs(const std::string & dir) {
    for (size_t i = 1; i <= dir.size(); i++) {
        if (i == dir.size() || dir[i] == '/')
            mkdir(dir.substr(0, i).c_str(), 0755);
    }
}

static int fragmentIndexOf(ldomNode * node) {
    while (node && !node->isNull()) {
        if (node->isElement() && node->getNodeId() == el_DocFragment)
            return node->getNodeIndex();
        node = node->getParentNode();
    }
    return -1;
}

static unsigned long long hashBuffer(LVColorDrawBuf & buf) {
    unsigned long long h = 1469598103934665603ULL; // FNV-1a 64
    int row_bytes = buf.GetWidth() * 4;
    for (int y = 0; y < buf.GetHeight(); y++) {
        const lUInt8 * p = buf.GetScanLine(y);
        for (int x = 0; x < row_bytes; x++) {
            h ^= p[x];
            h *= 1099511628211ULL;
        }
    }
    return h;
}

static void writeRaw(LVColorDrawBuf & buf, const std::string & path) {
    FILE * f = fopen(path.c_str(), "wb");
    if (!f) return;
    for (int y = 0; y < buf.GetHeight(); y++)
        fwrite(buf.GetScanLine(y), 4, buf.GetWidth(), f);
    fclose(f);
}

static void setupView(LVDocView & view, const Options & o, const std::string & css, int font_size) {
    view.setViewMode(DVM_PAGES, 1);
    view.setShowCover(false);
    view.setPageHeaderInfo(0);
    view.Resize(o.width, o.height);
    view.setPageMargins(lvRect(o.margin, o.margin, o.margin, o.margin));
    CRPropRef props = LVCreatePropsContainer();
    props->setBool(PROP_FOOTNOTES, o.footnotes);
    props->setInt(PROP_RENDER_BLOCK_RENDERING_FLAGS, o.legacy ? 0
                    : o.block_flags >= 0 ? (int)o.block_flags : DEF_RENDER_BLOCK_RENDERING_FLAGS);
    view.propsApply(props);
    view.setStyleSheet(lString8(css.c_str()));
    if (!o.face.empty())
        view.setDefaultFontFace(lString8(o.face.c_str()));
    view.setFontSize(font_size);
    view.setMinFileSizeToCache(0);
}

static std::vector<ldomNode *> docFragments(LVDocView & view) {
    std::vector<ldomNode *> res;
    ldomNode * body = view.getDocument()->getRootNode()->getChildNode(0);
    if (!body) return res;
    for (int i = 0; i < (int)body->getChildCount(); i++) {
        ldomNode * n = body->getChildNode(i);
        if (n->isElement() && n->getNodeId() == el_DocFragment)
            res.push_back(n);
    }
    return res;
}

// Record all pages of the view. Returns false if drawing them caused partial
// rerenderings (meaning the state was not stable).
static bool capturePages(LVDocView & view, LVColorDrawBuf & buf, std::vector<PageRec> & pages,
                         const Options & o, const std::string & label) {
    ldomDocument * doc = view.getDocument();
    lUInt32 count_before = doc->getPartialRerenderingsCount();
    pages.clear();
    int n = view.getPageCount(true);
    std::map<int, int> per_fragment;
    for (int p = 0; p < n; p++) {
        view.goToPage(p, true);
        buf.Clear(0xFFFFFF);
        // Draw this exact page (Draw(buf) could first move to the position
        // remembered from before the last rendering).
        view.Draw(buf, -1, p, false, false);
        if (doc->getPartialRerenderingsCount() != count_before)
            return false;
        PageRec r;
        LVRendPageInfo * pi = (*view.getPageList())[p];
        r.y = pi->start;
        r.h = pi->height;
        r.flow = pi->flow;
        int fn_h = 0;
        for (int i = 0; i < pi->footnotes.length(); i++) {
            fn_h += pi->footnotes[i].height;
            r.footnotes_detail += " " + std::to_string(pi->footnotes[i].start) + "+" +
                                  std::to_string(pi->footnotes[i].height);
        }
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%d:%d", pi->footnotes.length(), fn_h);
        r.footnotes = tmp;
        LVRef<ldomXRange> range = view.getPageDocumentRange(p);
        if (!range.isNull()) {
            r.start = UnicodeToUtf8(range->getStart().toString()).c_str();
            r.end = UnicodeToUtf8(range->getEnd().toString()).c_str();
            r.fragment = fragmentIndexOf(range->getStart().getNode());
        }
        r.index_in_fragment = per_fragment[r.fragment]++;
        r.hash = hashBuffer(buf);
        if (!o.dump_dir.empty()) {
            r.raw_path = o.dump_dir + "/" + label + "_" + std::to_string(p) + ".raw";
            writeRaw(buf, r.raw_path);
        }
        pages.push_back(r);
    }
    return true;
}

// Make every DocFragment partially rerendered, visiting them in the given order,
// then sweep all pages until no more partial rerendering happens.
static void recordDraw(LVDocView & view, LVColorDrawBuf & buf, std::vector<DrawRec> & draws,
                       const std::string & when) {
    int p = view.getCurPage(true);
    LVRef<ldomXRange> range = view.getPageDocumentRange(p);
    if (range.isNull())
        return;
    DrawRec d;
    d.start = UnicodeToUtf8(range->getStart().toString()).c_str();
    d.hash = hashBuffer(buf);
    d.when = when;
    draws.push_back(d);
}

static int visitAll(LVDocView & view, LVColorDrawBuf & buf, const Options & o, std::vector<DrawRec> & draws) {
    ldomDocument * doc = view.getDocument();
    std::vector<ldomNode *> frags = docFragments(view);
    std::vector<int> order;
    for (int i = 0; i < (int)frags.size(); i++) order.push_back(i);
    if (o.order == "reverse") {
        std::vector<int> r(order.rbegin(), order.rend());
        order = r;
    } else if (o.order == "shuffle") {
        srand(12345);
        for (int i = (int)order.size() - 1; i > 0; i--) std::swap(order[i], order[rand() % (i + 1)]);
    }
    for (int idx : order) {
        ldomXPointer xp(frags[idx], 0);
        view.goToBookmark(xp);
        lUInt32 before = doc->getPartialRerenderingsCount();
        buf.Clear(0xFFFFFF);
        view.Draw(buf, false);
        recordDraw(view, buf, draws, "visit of fragment " + std::to_string(idx));
        if (o.verbose)
            printf("  visit fragment %d: %u partial rerendering(s)\n", idx,
                   doc->getPartialRerenderingsCount() - before);
    }
    // Sweep: draw each page in order, until a full sweep triggers nothing.
    for (int sweep = 0; sweep < 10; sweep++) {
        lUInt32 before = doc->getPartialRerenderingsCount();
        for (int p = 0; p < view.getPageCount(true); p++) {
            view.goToPage(p, true);
            buf.Clear(0xFFFFFF);
            view.Draw(buf, false);
            recordDraw(view, buf, draws, "sweep " + std::to_string(sweep));
        }
        if (doc->getPartialRerenderingsCount() == before)
            return sweep;
    }
    return -1;
}

static void writeDiffImage(const PageRec & a, const PageRec & b, int w, int h, const std::string & path) {
    std::string ra = readFile(a.raw_path), rb = readFile(b.raw_path);
    size_t sz = (size_t)w * h * 4;
    if (ra.size() != sz) ra.assign(sz, (char)0x80);
    if (rb.size() != sz) rb.assign(sz, (char)0x80);
    FILE * f = fopen(path.c_str(), "wb");
    if (!f) return;
    int gap = 8;
    int W = w * 3 + gap * 2;
    fprintf(f, "P6\n%d %d\n255\n", W, h);
    std::vector<unsigned char> row(W * 3);
    for (int y = 0; y < h; y++) {
        std::fill(row.begin(), row.end(), 160);
        for (int x = 0; x < w; x++) {
            const lUInt32 pa = ((const lUInt32 *)ra.data())[y * w + x];
            const lUInt32 pb = ((const lUInt32 *)rb.data())[y * w + x];
            unsigned char * da = &row[x * 3];
            unsigned char * db = &row[(w + gap + x) * 3];
            unsigned char * dd = &row[(2 * (w + gap) + x) * 3];
            da[0] = (pa >> 16) & 0xFF; da[1] = (pa >> 8) & 0xFF; da[2] = pa & 0xFF;
            db[0] = (pb >> 16) & 0xFF; db[1] = (pb >> 8) & 0xFF; db[2] = pb & 0xFF;
            if ((pa & 0xFFFFFF) == (pb & 0xFFFFFF)) {
                unsigned char g = 255 - (255 - da[1]) / 4; // faint copy of the page
                dd[0] = dd[1] = dd[2] = g;
            } else {
                dd[0] = 230; dd[1] = 0; dd[2] = 0;
            }
        }
        fwrite(row.data(), 1, row.size(), f);
    }
    fclose(f);
}

static void listPages(const char * name, const std::vector<PageRec> & pages) {
    printf("%s pages:\n", name);
    for (size_t i = 0; i < pages.size(); i++) {
        const PageRec & r = pages[i];
        printf("  %4zu frag %3d.%-3d y=%-7d h=%-4d flow=%-2d fn=%-8s %s .. %s%s%s\n", i, r.fragment, r.index_in_fragment,
               r.y, r.h, r.flow, r.footnotes.c_str(), r.start.c_str(), r.end.c_str(),
               r.footnotes_detail.empty() ? "" : "  footnotes:", r.footnotes_detail.c_str());
    }
}

// Compare page lists per fragment. Returns number of differing pages.
static int comparePages(const char * name_a, const std::vector<PageRec> & A,
                        const char * name_b, const std::vector<PageRec> & B,
                        const Options & o, bool dump) {
    std::map<int, std::vector<const PageRec *>> fa, fb;
    for (auto & p : A) fa[p.fragment].push_back(&p);
    for (auto & p : B) fb[p.fragment].push_back(&p);
    std::map<int, bool> frag_ids;
    for (auto & kv : fa) frag_ids[kv.first] = true;
    for (auto & kv : fb) frag_ids[kv.first] = true;

    int diff_pages = 0, reported = 0;
    printf("  %-9s %8s %8s %10s %10s %10s\n", "fragment", name_a, name_b, "same-pix", "same-text", "same-fn");
    for (auto & kv : frag_ids) {
        int f = kv.first;
        auto & va = fa[f];
        auto & vb = fb[f];
        int n = (int)std::max(va.size(), vb.size());
        int same_pix = 0, same_text = 0, same_fn = 0;
        for (int i = 0; i < n; i++) {
            const PageRec * a = i < (int)va.size() ? va[i] : nullptr;
            const PageRec * b = i < (int)vb.size() ? vb[i] : nullptr;
            bool pix = a && b && a->hash == b->hash;
            bool text = a && b && a->start == b->start && a->end == b->end && a->flow == b->flow;
            bool fn = a && b && a->footnotes == b->footnotes;
            same_pix += pix; same_text += text; same_fn += fn;
            if (pix) continue;
            diff_pages++;
            if (reported < o.max_report) {
                reported++;
                printf("    DIFF fragment %d page %d:\n", f, i);
                for (int k = 0; k < 2; k++) {
                    const PageRec * r = k == 0 ? a : b;
                    const char * nm = k == 0 ? name_a : name_b;
                    if (!r) { printf("      %-8s (no such page)\n", nm); continue; }
                    printf("      %-8s y=%d h=%d flow=%d footnotes(count:height)=%s\n"
                           "               %s\n            .. %s\n",
                           nm, r->y, r->h, r->flow, r->footnotes.c_str(), r->start.c_str(), r->end.c_str());
                }
                if (dump && a && b && !a->raw_path.empty() && !b->raw_path.empty()) {
                    std::string path = o.dump_dir + "/diff_" + name_a + "_" + name_b +
                        "_frag" + std::to_string(f) + "_page" + std::to_string(i) + ".ppm";
                    writeDiffImage(*a, *b, o.width, o.height, path);
                    printf("      image: %s  (%s | %s | differing pixels in red)\n", path.c_str(), name_a, name_b);
                }
            }
        }
        printf("  %-9d %8zu %8zu %10d %10d %10d%s\n", f, va.size(), vb.size(), same_pix, same_text, same_fn,
               (same_pix == n) ? "" : "   <--");
    }
    return diff_pages;
}

static double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

struct Timing {
    double change_ms = 1e30;    // font change (checkRender)
    double first_ms = 1e30;     // first draw of the chapter page
    int rerenderings = 0;       // partial rerenderings done by that first draw
    double next_ms = 1e30;      // then, first draw of the next chapter
};

// Load the book and render it at the initial font size. Returns false on error.
static bool loadView(LVDocView & view, const Options & o, const std::string & css) {
    ldomDocCache::clear();
    setupView(view, o, css, o.from_font);
    if (!view.LoadDocument(o.epub.c_str()))
        return false;
    view.checkRender();
    view.swapToCache();
    return true;
}

// Time opening the book for the first time (no cache) and drawing a chapter's first page,
// with a partial first rendering and with a full one.
static int timeFirstOpen(const Options & o, const std::string & css) {
    LVColorDrawBuf buf(o.width, o.height, 32);
    int nb_frags = 0;
    {
        LVDocView view(32);
        if (!loadView(view, o, css)) {
            fprintf(stderr, "cannot load %s\n", o.epub.c_str());
            return 2;
        }
        nb_frags = (int)docFragments(view).size();
        printf("fragments: %d, pages at font %d: %d\n", nb_frags, o.from_font, view.getPageCount(true));
    }
    std::vector<int> chapters;
    if (o.chapters.empty()) {
        chapters = {0, nb_frags / 2, nb_frags - 1};
    } else {
        for (const char * p = o.chapters.c_str(); *p; ) {
            chapters.push_back(atoi(p));
            p = strchr(p, ',');
            if (!p) break;
            p++;
        }
    }
    printf("time to first page when opening the book for the first time, font %d (fastest of %d):\n",
           o.from_font, o.repeat);
    printf("  %-9s %8s %10s %14s %9s %14s %10s %14s\n", "fragment", "load ms", "partial:", "first page ms",
           "pages", "next chap. ms", "full:", "first page ms");
    printf("  %-9s %8s %10s %14s %9s %14s %10s %14s\n", "", "", "render ms", "", "(estim.)", "", "render ms", "");
    for (int k : chapters) {
        if (k < 0 || k >= nb_frags) continue;
        double load_ms = 1e30, p_render = 1e30, p_first = 1e30, p_next = 1e30, f_render = 1e30, f_first = 1e30;
        int est_pages = 0;
        for (int r = 0; r < o.repeat; r++) {
            for (int partial = 1; partial >= 0; partial--) {
                ldomDocCache::clear();
                LVDocView view(32);
                setupView(view, o, css, o.from_font);
                auto t0 = std::chrono::steady_clock::now();
                if (!view.LoadDocument(o.epub.c_str()))
                    return 2;
                load_ms = std::min(load_ms, msSince(t0));
                ldomDocument * doc = view.getDocument();
                if (partial && !doc->enablePartialRerendering(true)) {
                    fprintf(stderr, "partial rerendering could not be enabled before the first rendering\n");
                    return 2;
                }
                t0 = std::chrono::steady_clock::now();
                view.checkRender();
                double render_ms = msSince(t0);
                if (partial && !doc->isPartialFirstRender()) {
                    fprintf(stderr, "the first rendering was not a partial one\n");
                    return 2;
                }
                if (partial)
                    est_pages = view.getPageCount(true);
                ldomXPointer xp(docFragments(view)[k], 0);
                t0 = std::chrono::steady_clock::now();
                view.goToBookmark(xp);
                buf.Clear(0xFFFFFF);
                view.Draw(buf, false);
                double first_ms = msSince(t0);
                if (partial) {
                    p_render = std::min(p_render, render_ms);
                    p_first = std::min(p_first, first_ms);
                    if (k + 1 < nb_frags) {
                        ldomXPointer next_xp(docFragments(view)[k + 1], 0);
                        t0 = std::chrono::steady_clock::now();
                        view.goToBookmark(next_xp);
                        buf.Clear(0xFFFFFF);
                        view.Draw(buf, false);
                        p_next = std::min(p_next, msSince(t0));
                    }
                }
                else {
                    f_render = std::min(f_render, render_ms);
                    f_first = std::min(f_first, first_ms);
                }
            }
        }
        char next[32] = "-";
        if (p_next < 1e29)
            snprintf(next, sizeof(next), "%.1f", p_next);
        printf("  %-9d %8.1f %10.1f %14.1f %9d %14s %10.1f %14.1f\n", k, load_ms, p_render, p_first,
               est_pages, next, f_render, f_first);
    }
    printf("(load: parsing the book; partial: time of the first rendering (placeholders only), of\n"
           " going to and drawing the chapter's first page, which renders it, then of drawing the\n"
           " next chapter's first page; full: time of the full first rendering, then of going to\n"
           " and drawing the page)\n");
    return 0;
}

static int timeFirstPage(const Options & o, const std::string & css) {
    LVColorDrawBuf buf(o.width, o.height, 32);
    std::vector<int> chapters;
    int nb_frags;
    {
        LVDocView view(32);
        if (!loadView(view, o, css)) {
            fprintf(stderr, "cannot load %s\n", o.epub.c_str());
            return 2;
        }
        nb_frags = (int)docFragments(view).size();
        printf("fragments: %d, pages at font %d: %d\n", nb_frags, o.from_font, view.getPageCount(true));
    }
    if (o.chapters.empty()) {
        chapters = {0, nb_frags / 2, nb_frags - 1};
    } else {
        for (const char * p = o.chapters.c_str(); *p; ) {
            chapters.push_back(atoi(p));
            p = strchr(p, ',');
            if (!p) break;
            p++;
        }
    }
    printf("time to first page after font %d -> %d (fastest of %d):\n", o.from_font, o.to_font, o.repeat);
    printf("  %-9s %12s %14s %12s %14s %16s %14s\n", "fragment", "partial:", "first page ms", "rerenders",
           "next chap. ms", "full: render ms", "+ draw ms");
    for (int k : chapters) {
        if (k < 0 || k >= nb_frags) continue;
        Timing partial, full;
        double full_render_ms = 1e30;
        for (int r = 0; r < o.repeat; r++) {
            // Partial rerendering
            {
                LVDocView view(32);
                if (!loadView(view, o, css)) return 2;
                ldomDocument * doc = view.getDocument();
                if (!doc->enablePartialRerendering(true)) {
                    fprintf(stderr, "partial rerendering could not be enabled\n");
                    return 2;
                }
                ldomXPointer xp(docFragments(view)[k], 0);
                auto t0 = std::chrono::steady_clock::now();
                view.setFontSize(o.to_font);
                view.checkRender();
                partial.change_ms = std::min(partial.change_ms, msSince(t0));
                lUInt32 before = doc->getPartialRerenderingsCount();
                t0 = std::chrono::steady_clock::now();
                view.goToBookmark(xp);
                buf.Clear(0xFFFFFF);
                view.Draw(buf, false);
                partial.first_ms = std::min(partial.first_ms, msSince(t0));
                partial.rerenderings = doc->getPartialRerenderingsCount() - before;
                // Then moving on to the next chapter
                if (k + 1 < nb_frags) {
                    ldomXPointer next_xp(docFragments(view)[k + 1], 0);
                    t0 = std::chrono::steady_clock::now();
                    view.goToBookmark(next_xp);
                    buf.Clear(0xFFFFFF);
                    view.Draw(buf, false);
                    partial.next_ms = std::min(partial.next_ms, msSince(t0));
                }
            }
            // Full rerendering
            {
                LVDocView view(32);
                if (!loadView(view, o, css)) return 2;
                ldomXPointer xp(docFragments(view)[k], 0);
                auto t0 = std::chrono::steady_clock::now();
                view.setFontSize(o.to_font);
                view.checkRender();
                full_render_ms = std::min(full_render_ms, msSince(t0));
                t0 = std::chrono::steady_clock::now();
                view.goToBookmark(xp);
                buf.Clear(0xFFFFFF);
                view.Draw(buf, false);
                full.first_ms = std::min(full.first_ms, msSince(t0));
            }
        }
        char next[32] = "-";
        if (partial.next_ms < 1e29)
            snprintf(next, sizeof(next), "%.1f", partial.next_ms);
        printf("  %-9d %12.1f %14.1f %12d %14s %16.1f %14.1f\n", k, partial.change_ms, partial.first_ms,
               partial.rerenderings, next, full_render_ms, full.first_ms);
    }
    printf("(partial: time of the font change itself, of drawing the first page, which does the\n"
           " partial rerenderings, then of drawing the first page of the next chapter;\n"
           " full: time of the full rerendering, then of drawing the page)\n");
    return 0;
}

// After a partial first open: close the book (which saves the cache file), then
// reopen it from the cache, with and without partial rerendering enabled, and
// compare with the full rendering. Returns the number of differences, -1 on error.
static int firstOpenCacheCheck(const Options & o, const std::string & css, LVColorDrawBuf & buf,
                               const std::vector<PageRec> & full) {
    ldomDocCache::clear();
    {
        LVDocView view(32);
        setupView(view, o, css, o.from_font);
        if (!view.LoadDocument(o.epub.c_str()))
            return -1;
        if (!view.getDocument()->enablePartialRerendering(true))
            return -1;
        view.checkRender();
        buf.Clear(0xFFFFFF);
        view.Draw(buf, false);
        view.close();
    }
    int total = 0;
    for (int with_partial = 1; with_partial >= 0; with_partial--) {
        LVDocView view(32);
        setupView(view, o, css, o.from_font);
        if (!view.LoadDocument(o.epub.c_str()))
            return -1;
        ldomDocument * doc = view.getDocument();
        bool from_cache = doc->hasCacheFile();
        if (with_partial && !doc->enablePartialRerendering(true))
            return -1;
        view.checkRender();
        bool partial_first = doc->isPartialFirstRender();
        std::vector<PageRec> pages;
        if (with_partial) {
            std::vector<DrawRec> draws;
            if (visitAll(view, buf, o, draws) < 0)
                return -1;
        }
        if (!capturePages(view, buf, pages, o, with_partial ? "reopen-partial" : "reopen-full"))
            return -1;
        printf("reopen %s partial rerendering: from cache %s, partial first rendering %s\n",
               with_partial ? "with" : "without", from_cache ? "yes" : "no", partial_first ? "yes" : "no");
        if (!from_cache || partial_first != (bool)with_partial) {
            printf("  => unexpected\n");
            total++;
        }
        int d = comparePages(with_partial ? "reopen-partial" : "reopen-full", pages, "full", full, o, false);
        printf("  => %d differing page(s) with the full rendering\n", d);
        total += d;
    }
    return total;
}

int main(int argc, char ** argv) {
    Options o;
    if (!parseArgs(argc, argv, o)) {
        usage();
        return 2;
    }
    CRLog::setStdoutLogger();
    CRLog::setLogLevel(o.verbose ? CRLog::LL_WARN : CRLog::LL_FATAL);

    InitFontManager(lString8::empty_str);
    for (auto & f : o.fonts) {
        if (!fontMan->RegisterFont(lString8(f.c_str()))) {
            fprintf(stderr, "cannot register font %s\n", f.c_str());
            return 2;
        }
    }
    std::string css = readFile(o.css_file);
    if (css.empty()) {
        fprintf(stderr, "cannot read stylesheet %s\n", o.css_file.c_str());
        return 2;
    }
    for (auto & f : o.extra_css) {
        std::string extra = readFile(f);
        if (extra.empty()) {
            fprintf(stderr, "cannot read stylesheet %s\n", f.c_str());
            return 2;
        }
        css += "\n" + extra + "\n";
    }
    if (o.no_chapter_breaks)
        css += "\nDocFragment { page-break-before: auto !important; }\n";

    makeDirs(o.cache_dir);
    removeDirContents(o.cache_dir);
    if (!ldomDocCache::init(Utf8ToUnicode(o.cache_dir.c_str()), 256 * 1024 * 1024)) {
        fprintf(stderr, "cannot init cache dir %s\n", o.cache_dir.c_str());
        return 2;
    }
    if (!o.dump_dir.empty()) {
        makeDirs(o.dump_dir);
        removeDirContents(o.dump_dir);
    }

    if (o.time_first_page) {
        printf("book: %s\n", o.epub.c_str());
        return o.first_open ? timeFirstOpen(o, css) : timeFirstPage(o, css);
    }
    printf("book: %s\n", o.epub.c_str());
    printf("page %dx%d margin %d, font %d -> %d%s, order %s%s%s%s\n", o.width, o.height, o.margin,
           o.from_font, o.to_font, o.first_open ? " (first open)" : "", o.order.c_str(), o.no_chapter_breaks ? ", no chapter breaks" : "",
           o.footnotes ? ", in-page footnotes on" : ", in-page footnotes off",
           o.legacy ? ", legacy rendering" : o.block_flags >= 0 ? ", custom block rendering flags" : "");

    LVColorDrawBuf buf(o.width, o.height, 32);
    std::vector<PageRec> partial, full, fresh;
    int status = 0;
    int first_draw_diffs = 0;
    {
        LVDocView view(32);
        setupView(view, o, css, o.from_font);
        if (!view.LoadDocument(o.epub.c_str())) {
            fprintf(stderr, "cannot load %s\n", o.epub.c_str());
            return 2;
        }
        ldomDocument * doc = view.getDocument();
        if (o.first_open) {
            // Enable partial rerendering before the first rendering
            if (!doc->enablePartialRerendering(true)) {
                fprintf(stderr, "partial rerendering could not be enabled before the first rendering\n");
                return 2;
            }
            view.checkRender();
            if (!doc->isPartialFirstRender()) {
                fprintf(stderr, "the first rendering was not a partial one\n");
                return 2;
            }
            int frag_count = (int)docFragments(view).size();
            printf("fragments: %d, estimated pages at first open: %d\n", frag_count, view.getPageCount(true));
            if (o.to_font != o.from_font) {
                // Draw the first page, then change the font size
                buf.Clear(0xFFFFFF);
                view.Draw(buf, false);
                view.setFontSize(o.to_font);
                view.checkRender();
            }
        }
        else {
            view.checkRender();
            view.swapToCache();
            if (!doc->hasCacheFile()) {
                fprintf(stderr, "no cache file was created: partial rerendering is not possible\n");
                return 2;
            }
            if (!doc->enablePartialRerendering(true)) {
                fprintf(stderr, "partial rerendering could not be enabled for this document\n");
                return 2;
            }
            int frag_count = (int)docFragments(view).size();
            printf("fragments: %d, pages at font %d: %d\n", frag_count, o.from_font, view.getPageCount(true));

            view.setFontSize(o.to_font);
            view.checkRender();
            if (!doc->isRerenderingDelayed()) {
                fprintf(stderr, "font change did not result in a delayed (partial) rerendering\n");
                return 2;
            }
        }
        std::vector<DrawRec> draws;
        int sweeps = visitAll(view, buf, o, draws);
        printf("partial rerenderings: %u (extra sweeps needed: %d)\n",
               doc->getPartialRerenderingsCount(), sweeps);
        if (sweeps < 0) {
            fprintf(stderr, "partial rerendering did not stabilise\n");
            return 2;
        }
        if (!capturePages(view, buf, partial, o, "partial")) {
            fprintf(stderr, "drawing pages after the visit caused more partial rerenderings\n");
            return 2;
        }
        // Did any page, when drawn on the way, look different from its final state?
        std::map<std::string, unsigned long long> final_hash;
        for (auto & p : partial)
            if (!p.start.empty()) final_hash[p.start] = p.hash;
        int transient = 0, shown = 0;
        for (auto & d : draws) {
            auto it = final_hash.find(d.start);
            if (it == final_hash.end() || it->second == d.hash) continue;
            transient++;
            if (shown++ < o.max_report)
                printf("  first-draw difference (%s): page at %s\n", d.when.c_str(), d.start.c_str());
        }
        printf("pages drawn during the visits: %zu, differing from their final state: %d\n",
               draws.size(), transient);
        first_draw_diffs = transient;

        // Reference: full rerendering of the same document, same settings.
        if (doc->enablePartialRerendering(false))
            view.requestRender();
        view.checkRender();
        if (!capturePages(view, buf, full, o, "full")) {
            fprintf(stderr, "partial rerenderings happened after disabling them\n");
            return 2;
        }
    }
    int fn_pages = 0;
    for (auto & p : full) fn_pages += p.footnotes[0] != '0';
    printf("pages: partial %zu, full %zu (full: %d page(s) with in-page footnotes)\n\n",
           partial.size(), full.size(), fn_pages);

    if (o.list_pages) {
        listPages("partial", partial);
        listPages("full", full);
    }
    printf("partial rerendering vs full rerendering:\n");
    int diffs = comparePages("partial", partial, "full", full, o, !o.dump_dir.empty());
    printf("  => %d differing page(s)\n\n", diffs);
    if (diffs || first_draw_diffs) status = 1;

    if (o.first_open && o.to_font == o.from_font) {
        printf("cache check (close after a partial first open, reopen):\n");
        int d = firstOpenCacheCheck(o, css, buf, full);
        if (d < 0) {
            fprintf(stderr, "cache check failed\n");
            return 2;
        }
        printf("\n");
        if (d) status = 1;
    }

    if (o.fresh_reference) {
        ldomDocCache::clear();
        LVDocView view(32);
        setupView(view, o, css, o.to_font);
        if (!view.LoadDocument(o.epub.c_str())) {
            fprintf(stderr, "cannot load %s\n", o.epub.c_str());
            return 2;
        }
        view.checkRender();
        capturePages(view, buf, fresh, o, "fresh");
        printf("reference check: full rerendering vs fresh load at font %d:\n", o.to_font);
        int d = comparePages("full", full, "fresh", fresh, o, !o.dump_dir.empty());
        printf("  => %d differing page(s)%s\n\n", d, d ? "  (reference is not stable!)" : "");
        if (d) status = 1;
    }

    if (!o.dump_dir.empty()) {
        // Keep only the diff images.
        DIR * d = opendir(o.dump_dir.c_str());
        if (d) {
            while (struct dirent * e = readdir(d)) {
                size_t l = strlen(e->d_name);
                if (l > 4 && !strcmp(e->d_name + l - 4, ".raw"))
                    unlink((o.dump_dir + "/" + e->d_name).c_str());
            }
            closedir(d);
        }
    }
    printf("RESULT: %s\n", status == 0 ? "identical" : "DIFFERENCES FOUND");
    return status;
}
