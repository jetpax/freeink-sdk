// Host test: a Telugu chapter, a Farsi one and a Hebrew one laid out and drawn as a board would,
// with FtFont faces that shape with HarfBuzz (built HB_TINY). Their words must come out as shaped
// runs that stay inside the page (Hebrew's only where it has points: its letters don't join),
// right-to-left paragraphs must keep to the right margin, and each chapter's first page is drawn
// into a greyscale PGM to look at.
//
//   test_shaping <book.epub> <telugu font> <farsi font> <hebrew font> <latin font> <out dir>
//
// run_shaping.sh builds it, makes the book, and turns the pages into PNGs.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <FreeInkBook.h>
#include <FtFont.h>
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

  std::printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
