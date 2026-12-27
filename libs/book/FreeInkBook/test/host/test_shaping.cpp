// Host test: a Telugu chapter, a Farsi one and a Hebrew one laid out and drawn as a board would,
// with FtFont faces that shape with HarfBuzz (built HB_TINY). Their words must come out as shaped
// runs that stay inside the page (Hebrew's only where it has points: its letters don't join),
// right-to-left paragraphs must keep to the right margin, and each chapter's first page is drawn
// into a greyscale PGM to look at.
//
//   test_shaping <book.epub> <telugu font> <farsi font> <hebrew font> <latin font> <out dir>
//
// run_shaping.sh builds it, makes the book, and turns the pages into PNGs.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include <FreeInkBook.h>
#include <FtFont.h>
#include <TextLine.h>
#include <TtfFont.h>
#include <layout/ChapterLayout.h>
#include <render/PageRenderer.h>

using namespace freeink::book;
using freeink::font::FontChain;
using freeink::font::FtFont;

namespace {

int failures = 0;
int checks = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    ++checks;                                                           \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);       \
    }                                                                   \
  } while (0)

class HostFileSource : public BookSource {
 public:
  ~HostFileSource() override {
    if (file_ != nullptr) std::fclose(file_);
  }
  bool open(const char* path) {
    file_ = std::fopen(path, "rb");
    if (file_ == nullptr) return false;
    std::fseek(file_, 0, SEEK_END);
    size_ = static_cast<uint64_t>(std::ftell(file_));
    return true;
  }
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
    if (std::fseek(file_, static_cast<long>(offset), SEEK_SET) != 0) return -1;
    return static_cast<int32_t>(std::fread(dst, 1, len, file_));
  }
  uint64_t size() const override { return size_; }

 private:
  FILE* file_ = nullptr;
  uint64_t size_ = 0;
};

std::vector<uint8_t> readFile(const char* path) {
  FILE* f = std::fopen(path, "rb");
  if (f == nullptr) {
    std::fprintf(stderr, "cannot open %s\n", path);
    std::exit(2);
  }
  std::fseek(f, 0, SEEK_END);
  std::vector<uint8_t> data(static_cast<size_t>(std::ftell(f)));
  std::fseek(f, 0, SEEK_SET);
  if (std::fread(data.data(), 1, data.size(), f) != data.size()) std::exit(2);
  std::fclose(f);
  return data;
}

constexpr int kWidth = 480, kHeight = 800, kSize = 24, kMargin = 24;

// Checks every page's runs, and draws the first into a PGM
class ShapingSink : public PageSink {
 public:
  ShapingSink(FontChain& fonts, const char* out, bool rtl) : fonts_(fonts), out_(out), rtl_(rtl) {}

  bool onPage(const Page& page) override {
    ++pages;
    for (uint16_t r = 0; r < page.runCount; ++r) {
      const PageTextRun& run = page.runs[r];
      if (run.glyphFace == 0) continue;
      ++shapedRuns;
      CHECK(fonts_.face(static_cast<uint8_t>(run.glyphFace - 1)) != nullptr);
      CHECK(run.glyphCount > 0);
      int32_t width = 0;
      for (uint32_t i = 0; i < run.glyphCount; ++i) {
        freeink::font::ShapedGlyph g;
        run.glyphAt(i, g);
        CHECK(g.cluster < run.len);
        width += g.advance;
      }
      const int32_t right = run.x + ((width + 32) >> 6);
      CHECK(run.x >= kMargin - 1);
      CHECK(right <= kWidth - kMargin + 1);
      if (right > rightmost) rightmost = right;
    }
    if (pages == 1) {
      std::vector<uint8_t> frame(kWidth * kHeight, 0xFF);
      FrameTarget target{frame.data(), kWidth, kHeight, kWidth, FrameFormat::Gray8, FrameRotation::None};
      uint32_t firstMissing = 0;
      missing = PageRenderer::renderText(page, fonts_, target, &firstMissing);
      if (missing != 0) std::printf("  %u glyphs missing, the first U+%04X\n", missing, firstMissing);
      FILE* f = std::fopen(out_, "wb");
      std::fprintf(f, "P5\n%d %d\n255\n", kWidth, kHeight);
      std::fwrite(frame.data(), 1, frame.size(), f);
      std::fclose(f);
    }
    (void)rtl_;
    return true;
  }

  int pages = 0;
  int shapedRuns = 0;
  int32_t rightmost = 0;
  uint32_t missing = 0;

 private:
  FontChain& fonts_;
  const char* out_;
  bool rtl_;
};

alignas(16) uint8_t bookBuf[64 * 1024];
alignas(16) uint8_t scratchBuf[512 * 1024];

void layOut(Book& book, HostFileSource& source, const char* href, FontChain& fonts, const char* language,
            const char* out, bool rtl) {
  const ZipEntry* entry = book.zip().find(href);
  CHECK(entry != nullptr);
  if (entry == nullptr) return;
  LayoutParams params;
  params.pageWidth = kWidth;
  params.pageHeight = kHeight;
  params.marginLeft = params.marginRight = kMargin;
  params.marginTop = params.marginBottom = kMargin;
  params.baseSizePx = kSize;
  params.language = language;
  params.font = &fonts;
  params.defaultAlign = TextAlign::Justify;
  Arena scratch{scratchBuf, sizeof(scratchBuf)};
  ShapingSink sink(fonts, out, rtl);
  uint32_t pages = 0;
  const BookStatus st = ChapterLayout::layout(source, book.zip(), *entry, href, params, scratch, sink, &pages);
  CHECK(st == BookStatus::Ok);
  std::printf("  %s: %d pages, %d shaped runs, %u missing\n", href, sink.pages, sink.shapedRuns, sink.missing);
  CHECK(sink.pages > 0);
  CHECK(sink.shapedRuns > 0);
  CHECK(sink.missing == 0);
  // A right-to-left chapter's lines start at the right margin
  if (rtl) CHECK(sink.rightmost >= kWidth - kMargin - 2);
}

// Titles, as a host's interface draws them (TextLine.h): a Latin face first, as an interface
// font is, and the scripts' faces after it for the letters it lacks. Each is measured as it is
// drawn, and keeps its letters; drawn one under another into a PGM to look at.
void drawTitles(FontChain& chain, const char* out) {
  static const char* const kTitles[] = {
      "Crime and Punishment",
      "\xd8\xb3\xd8\xb1\xd8\xa8\xd9\x84\xd9\x86\xd8\xaf\xdb\x8c \xd8\xa7\xdb\x8c\xd8\xb1\xd8\xa7\xd9\x86",  // سربلندی ایران
      "Persia: \xd8\xb3\xd8\xb1\xd8\xa8\xd9\x84\xd9\x86\xd8\xaf\xdb\x8c (\xdb\xb1\xdb\xb4\xdb\xb0\xdb\xb3)",  // Persia: سربلندی (۱۴۰۳)
      "\xd8\xaf\xd8\xa7\xd8\xb3\xd8\xaa\xd8\xa7\xd9\x86 EPUB \xd9\x81\xd8\xa7\xd8\xb1\xd8\xb3\xdb\x8c",  // داستان EPUB فارسی
      "\xd7\xa1\xd7\x99\xd7\xa4\xd7\x95\xd7\xa8 \xd7\x91\xd7\xa2\xd7\x91\xd7\xa8\xd7\x99\xd7\xaa 2026",  // סיפור בעברית 2026
      "\xe0\xb0\xa4\xe0\xb1\x86\xe0\xb0\xb2\xe0\xb1\x81\xe0\xb0\x97\xe0\xb1\x81 \xe0\xb0\x95\xe0\xb0\xa5",  // తెలుగు కథ
      "\xd0\xa0\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb0\xd1\x8f \xd0\xb8\xd1\x81\xd1\x82\xd0\xbe\xd1\x80\xd0\xb8\xd1\x8f",  // Русская история
  };
  const int n = static_cast<int>(sizeof(kTitles) / sizeof(kTitles[0]));
  const int line = 40;
  std::vector<uint8_t> frame(kWidth * (line * n + 20), 0xFF);
  const int height = line * n + 20;
  for (int t = 0; t < n; ++t) {
    const char* text = kTitles[t];
    const uint32_t len = static_cast<uint32_t>(std::strlen(text));
    const int32_t width = freeink::font::lineWidth(chain, text, len, kSize);
    CHECK(width > 0 && width < kWidth);
    int32_t lo = kWidth, hi = 0;
    const int32_t end = freeink::font::drawLine(
        chain, kMargin, 30 + t * line, text, len, kSize,
        [&](const freeink::font::GlyphBitmap& g, int32_t left, int32_t top) {
          for (int y = 0; y < g.height; ++y) {
            for (int x = 0; x < g.width; ++x) {
              const int px = left + x, py = top + y;
              if (px < 0 || py < 0 || px >= kWidth || py >= height) continue;
              const uint8_t c = g.pixels[y * g.width + x];
              if (c == 0) continue;
              uint8_t& p = frame[py * kWidth + px];
              p = static_cast<uint8_t>(p * (255 - c) / 255);
              if (px < lo) lo = px;
              if (px > hi) hi = px;
            }
          }
        });
    // Measured as drawn, and the ink inside it
    CHECK(end - kMargin == width);
    CHECK(lo >= kMargin - 3);
    CHECK(hi <= kMargin + width + 3);
    std::printf("  title %d: %d px\n", t, width);
  }
  // Every letter of them has a face: none is drawn as nothing
  for (int t = 0; t < n; ++t) {
    const char* text = kTitles[t];
    const uint32_t len = static_cast<uint32_t>(std::strlen(text));
    for (uint32_t at = 0; at < len;) {
      const uint32_t cp = freeink::font::nextCodepoint(text, len, at);
      CHECK(chain.covers(cp));
    }
  }
  FILE* f = std::fopen(out, "wb");
  std::fprintf(f, "P5\n%d %d\n255\n", kWidth, height);
  std::fwrite(frame.data(), 1, frame.size(), f);
  std::fclose(f);
}

// A book in memory, as plain text
class TextSource : public BookSource {
 public:
  explicit TextSource(const char* text) : text_(text), size_(std::strlen(text)) {}
  int32_t readAt(uint64_t offset, void* dst, uint32_t len) override {
    if (offset >= size_) return 0;
    const uint64_t n = std::min<uint64_t>(len, size_ - offset);
    std::memcpy(dst, text_ + offset, n);
    return static_cast<int32_t>(n);
  }
  uint64_t size() const override { return size_; }

 private:
  const char* text_;
  uint64_t size_;
};

// Checks that every shaped run's glyphs are those its own face gives its words, and as wide as the
// run was measured; draws the first page where a line begins with `piece`
class DashSink : public PageSink {
 public:
  DashSink(FontChain& fonts, const char* piece, bool rtl, const char* out)
      : fonts_(fonts), piece_(piece), rtl_(rtl), out_(out) {}

  bool onPage(const Page& page) override {
    bool here = false;
    for (uint16_t r = 0; r < page.runCount; ++r) {
      const PageTextRun& run = page.runs[r];
      if (run.glyphFace == 0) continue;
      auto* face = fonts_.face(static_cast<uint8_t>(run.glyphFace - 1));
      std::vector<std::pair<uint32_t, uint32_t>> drawn, own;  // cluster, glyph
      int32_t width = 0;
      for (uint32_t i = 0; i < run.glyphCount; ++i) {
        freeink::font::ShapedGlyph g;
        run.glyphAt(i, g);
        width += g.advance;
        if (run.text[g.cluster] != ' ') drawn.push_back({g.cluster, g.glyph});
      }
      for (uint32_t from = 0, to; from < run.len; from = to + 1) {
        for (to = from; to < run.len && run.text[to] != ' ';) ++to;
        freeink::font::ShapedGlyph g[128];
        const int32_t n = to > from ? face->shape(run.text + from, to - from, run.sizePx, run.styleFlags, rtl_, g,
                                                  128, nullptr)
                                    : 0;
        for (int32_t i = 0; i < n; ++i) own.push_back({from + g[i].cluster, g[i].glyph});
      }
      std::sort(drawn.begin(), drawn.end());
      std::sort(own.begin(), own.end());
      if (drawn != own) ++wrongGlyphs;
      const bool lineGoesOn = r + 1 < page.runCount && page.runs[r + 1].baselineY == run.baselineY;
      if (lineGoesOn && std::abs(run.x + ((width + 32) >> 6) - page.runs[r + 1].x) > 1) ++wrongWidths;
      const size_t n = std::strlen(piece_);
      if (run.len >= n && std::memcmp(run.text, piece_, n) == 0) here = true;
    }
    if (here && pieces++ == 0 && out_ != nullptr) draw(page);
    return true;
  }

  int pieces = 0, wrongGlyphs = 0, wrongWidths = 0;

 private:
  void draw(const Page& page) {
    std::vector<uint8_t> frame(kWidth * kHeight, 0xFF);
    FrameTarget target{frame.data(), kWidth, kHeight, kWidth, FrameFormat::Gray8, FrameRotation::None};
    PageRenderer::renderText(page, fonts_, target);
    FILE* f = std::fopen(out_, "wb");
    std::fprintf(f, "P5\n%d %d\n255\n", kWidth, kHeight / 4);
    std::fwrite(frame.data(), 1, frame.size() / 4, f);
    std::fclose(f);
  }
  FontChain& fonts_;
  const char* piece_;
  bool rtl_;
  const char* out_;
};

// A dash joined to a word, the line broken before it, in the fonts as a reader has them: the Latin
// face first, the script's after it. The rest of the word has no letter of its script, and is
// drawn by the word's face all the same.
void breakAtDash(FontChain& fonts, const char* language, const char* text, const char* piece, bool rtl,
                 const char* out) {
  int pieces = 0, wrongGlyphs = 0, wrongWidths = 0;
  for (int width = 120; width <= kWidth - 2 * kMargin; width += 6) {
    TextSource source(text);
    LayoutParams params;
    params.pageWidth = static_cast<int16_t>(width + 2 * kMargin);
    params.pageHeight = kHeight;
    params.marginLeft = params.marginRight = params.marginTop = params.marginBottom = kMargin;
    params.baseSizePx = kSize;
    params.language = language;
    params.font = &fonts;
    Arena scratch{scratchBuf, sizeof(scratchBuf)};
    DashSink sink(fonts, piece, rtl, pieces == 0 ? out : nullptr);
    CHECK(ChapterLayout::layoutPlainText(source, params, scratch, sink) == BookStatus::Ok);
    pieces += sink.pieces;
    wrongGlyphs += sink.wrongGlyphs;
    wrongWidths += sink.wrongWidths;
  }
  std::printf("  %s, a line beginning %s: %d seen, %d runs with another face's glyphs, %d of another width\n", language,
              piece, pieces, wrongGlyphs, wrongWidths);
  CHECK(pieces > 0);
  CHECK(wrongGlyphs == 0);
  CHECK(wrongWidths == 0);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 7) {
    std::fprintf(stderr, "usage: %s <book.epub> <telugu font> <farsi font> <hebrew font> <latin font> <out dir>\n",
                 argv[0]);
    return 2;
  }
  const std::vector<uint8_t> telugu = readFile(argv[2]), farsi = readFile(argv[3]), hebrew = readFile(argv[4]),
                             latin = readFile(argv[5]);
  const char* outDir = argv[6];

  HostFileSource source;
  CHECK(source.open(argv[1]));
  Arena bookArena{bookBuf, sizeof(bookBuf)};
  Arena scratch{scratchBuf, sizeof(scratchBuf)};
  Book book;
  CHECK(book.open(source, bookArena, scratch) == BookStatus::Ok);

  // Each script's font first, its bold from the same variable file, then a Latin font for what
  // the script's lacks
  FtFont teRegular, teBold, faRegular, faBold, heRegular, heBold, latinFace;
  CHECK(teRegular.init(telugu.data(), telugu.size(), kSize, 400));
  CHECK(teBold.init(telugu.data(), telugu.size(), kSize, 700));
  CHECK(faRegular.init(farsi.data(), farsi.size(), kSize, 400));
  CHECK(faBold.init(farsi.data(), farsi.size(), kSize, 700));
  CHECK(heRegular.init(hebrew.data(), hebrew.size(), kSize, 400));
  CHECK(heBold.init(hebrew.data(), hebrew.size(), kSize, 700));
  CHECK(latinFace.init(latin.data(), latin.size(), kSize, 400));

  char out[512];
  FontChain te;
  te.add(&teRegular);
  te.add(&teBold, freeink::font::StyleBold);
  te.add(&latinFace);
  std::snprintf(out, sizeof out, "%s/te.pgm", outDir);
  layOut(book, source, "OEBPS/te.xhtml", te, "te", out, false);

  FontChain fa;
  fa.add(&faRegular);
  fa.add(&faBold, freeink::font::StyleBold);
  fa.add(&latinFace);
  std::snprintf(out, sizeof out, "%s/fa.pgm", outDir);
  layOut(book, source, "OEBPS/fa.xhtml", fa, "fa", out, true);

  FontChain he;
  he.add(&heRegular);
  he.add(&heBold, freeink::font::StyleBold);
  he.add(&latinFace);
  std::snprintf(out, sizeof out, "%s/he.pgm", outDir);
  layOut(book, source, "OEBPS/he.xhtml", he, "he", out, true);

  // A word broken before its dash, a face without the script's letters first. For Farsi that is the
  // Telugu font, with its Latin letters and dashes: DejaVu Sans has Arabic letters of its own
  FontChain reader, readerFa;
  reader.add(&latinFace);
  reader.add(&teRegular);
  readerFa.add(&teRegular);
  readerFa.add(&faRegular);
  std::snprintf(out, sizeof out, "%s/dash-te.pgm", outDir);
  breakAtDash(reader, "te", "రాజు అన్నాడు,— “కథ చెప్పు” అని CalmPilot 2026", "—", false, out);
  breakAtDash(reader, "te", "రాజు కథ చెప్పాడు,—” అని CalmPilot 2026", "—”", false, nullptr);
  breakAtDash(reader, "te", "రాజు కథ చెప్పాడు,—… అని CalmPilot 2026", "—…", false, nullptr);
  std::snprintf(out, sizeof out, "%s/dash-fa.pgm", outDir);
  breakAtDash(readerFa, "fa", "پادشاه گفت،— «بیا» و رفت CalmPilot 2026", "—", true, out);
  breakAtDash(readerFa, "fa", "پادشاه گفت بیا،—» و رفت CalmPilot 2026", "—»", true, nullptr);

  // An interface's titles: the Latin face first, then each script's
  FontChain titles;
  titles.add(&latinFace);
  titles.add(&faRegular);
  titles.add(&teRegular);
  titles.add(&heRegular);
  std::snprintf(out, sizeof out, "%s/titles.pgm", outDir);
  drawTitles(titles, out);

  std::printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
