// Host-side tests for a protected container: an EPUB whose content META-INF/encryption.xml
// lists as AES-CBC, read through the application's cipher as it is opened. The fixtures are
// the minimal book and twins of it made by fixtures/gen_protected.py (OpenSSL does the AES
// there; a small AES of this file's own undoes it here), so every entry read through the
// cipher can be held against the plain one. Run with test/host/run.sh.

#include <FreeInkBook.h>

#include <cstdio>
#include <cstring>

namespace {

int checksRun = 0;
int checksFailed = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++checksRun;                                                           \
    if (!(cond)) {                                                         \
      ++checksFailed;                                                      \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
    }                                                                      \
  } while (0)

using namespace freeink::book;

// ── AES, decrypting only: FIPS-197's inverse cipher, its tables worked out at the start ──

uint8_t sbox[256];
uint8_t inverse[256];

uint8_t rotl8(uint8_t x, int n) { return static_cast<uint8_t>((x << n) | (x >> (8 - n))); }

void aesTables() {
  uint8_t p = 1, q = 1;
  do {
    p = static_cast<uint8_t>(p ^ (p << 1) ^ ((p & 0x80) != 0 ? 0x1B : 0));     // p times 3
    q = static_cast<uint8_t>(q ^ (q << 1));                                    // q divided by 3
    q = static_cast<uint8_t>(q ^ (q << 2));
    q = static_cast<uint8_t>(q ^ (q << 4));
    if ((q & 0x80) != 0) q ^= 0x09;
    sbox[p] = static_cast<uint8_t>(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
  } while (p != 1);
  sbox[0] = 0x63;
  for (int i = 0; i < 256; ++i) inverse[sbox[i]] = static_cast<uint8_t>(i);
}

uint8_t gmul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  for (int i = 0; i < 8; ++i) {
    if ((b & 1) != 0) r ^= a;
    const bool high = (a & 0x80) != 0;
    a = static_cast<uint8_t>(a << 1);
    if (high) a ^= 0x1B;
    b >>= 1;
  }
  return r;
}

class Aes : public ContentCipher {
 public:
  Aes(const uint8_t* key, uint32_t len) : len_(len), rounds_(len == 32 ? 14 : 10) {
    const uint32_t nk = len / 4;
    const uint32_t words = 4 * (rounds_ + 1);
    memcpy(w_, key, len);
    uint8_t rcon = 1;
    for (uint32_t i = nk; i < words; ++i) {
      uint8_t t[4];
      memcpy(t, w_ + 4 * (i - 1), 4);
      if (i % nk == 0) {
        const uint8_t first = t[0];
        t[0] = static_cast<uint8_t>(sbox[t[1]] ^ rcon);
        t[1] = sbox[t[2]];
        t[2] = sbox[t[3]];
        t[3] = sbox[first];
        rcon = gmul(rcon, 2);
      } else if (nk > 6 && i % nk == 4) {
        for (int k = 0; k < 4; ++k) t[k] = sbox[t[k]];
      }
      for (int k = 0; k < 4; ++k) w_[4 * i + k] = static_cast<uint8_t>(w_[4 * (i - nk) + k] ^ t[k]);
    }
  }

  uint32_t keyLength() const override { return len_; }

  bool decrypt(const uint8_t iv[16], const uint8_t* in, uint32_t len, uint8_t* out) override {
    if (len % 16 != 0) return false;
    ++calls;
    uint8_t prev[16];
    memcpy(prev, iv, 16);
    for (uint32_t at = 0; at < len; at += 16) {
      uint8_t c[16], s[16];
      memcpy(c, in + at, 16);
      memcpy(s, c, 16);
      block(s);
      for (int i = 0; i < 16; ++i) out[at + i] = static_cast<uint8_t>(s[i] ^ prev[i]);
      memcpy(prev, c, 16);
    }
    return true;
  }

  int calls = 0;

 private:
  void addKey(uint8_t* s, uint32_t round) const {
    for (int i = 0; i < 16; ++i) s[i] ^= w_[16 * round + i];
  }
  void block(uint8_t* s) const {
    addKey(s, rounds_);
    for (uint32_t round = rounds_; round-- > 0;) {
      uint8_t t[16];
      for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) t[4 * ((c + r) % 4) + r] = inverse[s[4 * c + r]];   // rows back, bytes back
      }
      memcpy(s, t, 16);
      addKey(s, round);
      if (round == 0) break;
      for (int c = 0; c < 4; ++c) {
        const uint8_t a0 = s[4 * c], a1 = s[4 * c + 1], a2 = s[4 * c + 2], a3 = s[4 * c + 3];
        s[4 * c] = static_cast<uint8_t>(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
        s[4 * c + 1] = static_cast<uint8_t>(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
        s[4 * c + 2] = static_cast<uint8_t>(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
        s[4 * c + 3] = static_cast<uint8_t>(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
      }
    }
  }

  uint32_t len_;
  uint32_t rounds_;
  uint8_t w_[240];
};

// ── A book file, with or without the cipher for it ──

class HostFileSource : public BookSource {
 public:
  ~HostFileSource() override {
    if (file_ != nullptr) std::fclose(file_);
  }
  bool open(const char* dir, const char* name) {
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/%s", dir, name);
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
  ContentCipher* cipher() override { return key; }

  ContentCipher* key = nullptr;

 private:
  std::FILE* file_ = nullptr;
  uint64_t size_ = 0;
};

uint8_t bookMem[512 * 1024];
uint8_t plainMem[512 * 1024];
uint8_t scratchMem[512 * 1024];

// Every byte of an item, FNV-1a hashed, and how many there were; false if it couldn't be read.
bool digest(const Book& book, const ManifestItem& item, Arena& scratch, uint32_t* hash, uint32_t* size) {
  ZipEntryReader reader;
  const size_t marked = scratch.mark();
  bool ok = book.openItem(item, &reader, scratch) == BookStatus::Ok;
  uint32_t h = 2166136261u, total = 0;
  uint8_t buf[777];                 // an odd size, so reads fall across blocks and chunks
  while (ok) {
    const int32_t n = reader.read(buf, sizeof(buf));
    if (n < 0) ok = false;
    if (n <= 0) break;
    for (int32_t i = 0; i < n; ++i) h = (h ^ buf[i]) * 16777619u;
    total += static_cast<uint32_t>(n);
  }
  scratch.release(marked);
  *hash = h;
  *size = total;
  return ok;
}

const uint8_t KEY16[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
const uint8_t KEY32[32] = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f,
                           0x1f, 0x2e, 0x3d, 0x4c, 0x5b, 0x6a, 0x79, 0x88, 0x97, 0xa6, 0xb5, 0xc4, 0xd3, 0xe2, 0xf1, 0x00};

// A protected twin, opened with `key`, read entry for entry against the plain book.
void sameAsPlain(const char* fixtures, const char* twin, ContentCipher* key, bool wantDeflated = true) {
  HostFileSource plainFile, file;
  CHECK(plainFile.open(fixtures, "minimal.epub"));
  CHECK(file.open(fixtures, twin));
  file.key = key;
  Arena plainArena(plainMem, sizeof(plainMem)), bookArena(bookMem, sizeof(bookMem)), scratch(scratchMem, sizeof(scratchMem));
  Book plain, book;
  CHECK(plain.open(plainFile, plainArena, scratch) == BookStatus::Ok);
  const BookStatus opened = book.open(file, bookArena, scratch);
  CHECK(opened == BookStatus::Ok);
  if (opened != BookStatus::Ok) return;
  CHECK(std::strcmp(book.metadata().title, plain.metadata().title) == 0);
  CHECK(book.spineCount() == plain.spineCount());
  CHECK(book.tocCount() == plain.tocCount());
  CHECK(book.manifestCount() == plain.manifestCount());
  size_t protectedItems = 0, deflated = 0, stored = 0;
  for (size_t i = 0; i < book.manifestCount() && i < plain.manifestCount(); ++i) {
    const ManifestItem* a = plain.manifestItem(i);
    const ManifestItem* b = book.manifestItem(i);
    const ZipEntry* ea = plain.zip().find(a->href);
    const ZipEntry* eb = book.zip().find(b->href);
    CHECK(ea != nullptr && eb != nullptr);
    if (ea == nullptr || eb == nullptr) continue;
    if (eb->method == kMethodAesDeflate) ++deflated;
    if (eb->method == kMethodAesStored) ++stored;
    if (eb->method == kMethodAesDeflate || eb->method == kMethodAesStored) ++protectedItems;
    // Its length is the content's own, whether the manifest gave it or it was measured
    CHECK(eb->uncompressedSize == ea->uncompressedSize);
    uint32_t ha = 0, hb = 0, na = 0, nb = 0;
    CHECK(digest(plain, *a, scratch, &ha, &na));
    CHECK(digest(book, *b, scratch, &hb, &nb));
    CHECK(na == nb);
    CHECK(ha == hb);
    CHECK(nb == eb->uncompressedSize);
  }
  CHECK(protectedItems >= 10);
  if (wantDeflated) CHECK(deflated >= 8);             // the chapters and the stylesheet
  CHECK(stored >= 1);               // the pictures
  std::printf("  %s: %zu protected items read the same as the plain book's (%zu deflated, %zu stored)\n", twin,
              protectedItems, deflated, stored);
}

BookStatus opens(const char* fixtures, const char* name, ContentCipher* key) {
  HostFileSource file;
  if (!file.open(fixtures, name)) return BookStatus::IoError;
  file.key = key;
  Arena bookArena(bookMem, sizeof(bookMem)), scratch(scratchMem, sizeof(scratchMem));
  Book book;
  return book.open(file, bookArena, scratch);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: test_protected <fixtures dir>\n");
    return 2;
  }
  const char* fixtures = argv[1];
  aesTables();
  Aes key16(KEY16, 16), key32(KEY32, 32);
  uint8_t wrong[16];
  memcpy(wrong, KEY16, 16);
  wrong[5] ^= 1;
  Aes wrongKey(wrong, 16);

  // Without its key a protected book stays shut, as before
  CHECK(opens(fixtures, "protected.epub", nullptr) == BookStatus::Encrypted);
  CHECK(opens(fixtures, "protected256.epub", nullptr) == BookStatus::Encrypted);
  // With it, every entry reads as the plain book's does
  sameAsPlain(fixtures, "protected.epub", &key16);
  sameAsPlain(fixtures, "protected256.epub", &key32);
  CHECK(key16.calls > 0 && key32.calls > 0);
  // The wrong key, or one of the wrong length, doesn't open it
  CHECK(opens(fixtures, "protected.epub", &wrongKey) == BookStatus::Encrypted);
  CHECK(opens(fixtures, "protected.epub", &key32) == BookStatus::Encrypted);
  CHECK(opens(fixtures, "protected256.epub", &key16) == BookStatus::Encrypted);
  // Where the manifest gives every length there is nothing to measure, and the key is tried
  // all the same, on deflated content and on content that was only stored
  sameAsPlain(fixtures, "protected-sized.epub", &key16);
  sameAsPlain(fixtures, "protected-stored.epub", &key16, false);
  CHECK(opens(fixtures, "protected-sized.epub", &wrongKey) == BookStatus::Encrypted);
  CHECK(opens(fixtures, "protected-stored.epub", &wrongKey) == BookStatus::Encrypted);
  // An algorithm this doesn't read stays shut whatever the key
  CHECK(opens(fixtures, "protected-gcm.epub", &key32) == BookStatus::Encrypted);
  // A plain book doesn't care that a cipher is on offer
  const int before = key16.calls;
  CHECK(opens(fixtures, "minimal.epub", &key16) == BookStatus::Ok);
  CHECK(key16.calls == before);

  std::printf("%d checks, %d failed\n", checksRun, checksFailed);
  return checksFailed == 0 ? 0 : 1;
}
