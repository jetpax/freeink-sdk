// FreeInkBook — book opening: ZIP catalog → container.xml → OPF → TOC.

#include "FreeInkBook.h"

#include <string.h>

#include "epub/MinizConfig.h"
#include "epub/PackageParsers.h"
#include "epub/XmlSax.h"
#include "epub/XmlUtil.h"

#include <stdio.h>

#include <expat.h>

namespace freeink {
namespace book {

using xmlutil::EncryptionScan;

namespace {

constexpr uint32_t kSizeUnknown = 0xFFFFFFFFu;

// Marks each entry the encryption manifest lists as protected: its method says how it is
// read, and its size is the content's own where the manifest gives it.
class ProtectedEntries : public xmlutil::ProtectedEntrySink {
 public:
  explicit ProtectedEntries(ZipCatalog& zip) : zip_(zip) {}

  void onProtectedEntry(const char* path, bool aes256, bool stored, bool sized,
                        uint32_t size) override {
    (void)aes256;
    ZipEntry* e = zip_.mutableEntryByHash(ZipCatalog::hashPath(path));
    if (e == nullptr) return;       // listed, but not in the container: nothing to read
    // OCF has a protected entry stored in the ZIP: one deflated again over its cipher is
    // not something this reads
    if (e->method != 0) {
      if (e->method != kMethodAesStored && e->method != kMethodAesDeflate) failed = true;
      return;
    }
    e->method = stored ? kMethodAesStored : kMethodAesDeflate;
    e->uncompressedSize = sized ? size : kSizeUnknown;
  }

  bool failed = false;

 private:
  ZipCatalog& zip_;
};

}  // namespace

const char* vendorVersions() {
  static char buf[96];
  snprintf(buf, sizeof(buf), "miniz %s expat %d.%d.%d", MZ_VERSION, XML_MAJOR_VERSION,
           XML_MINOR_VERSION, XML_MICRO_VERSION);
  return buf;
}

BookStatus Book::open(BookSource& source, Arena& bookArena, Arena& scratch) {
  source_ = &source;
  manifest_ = nullptr;
  manifestCount_ = 0;
  spine_ = nullptr;
  spineCount_ = 0;
  toc_ = nullptr;
  tocCount_ = 0;
  metadata_ = BookMetadata{};

  BookStatus status = zip_.open(source, bookArena);
  if (status != BookStatus::Ok) return status;

  const ZipEntry* encryption = zip_.find("META-INF/encryption.xml");
  if (encryption != nullptr) {
    ProtectedEntries marks(zip_);
    EncryptionScan scan(&marks);
    const size_t encMark = scratch.mark();
    const BookStatus encStatus = XmlSax::parseEntry(source, *encryption, scratch, scan);
    scratch.release(encMark);
    // Unparseable encryption manifest: assume the worst rather than render
    // garbage.
    if (encStatus != BookStatus::Ok) return BookStatus::Encrypted;
    if (scan.contentEncrypted) {
      // Its entries are read through the application's cipher, if it has the book's key and
      // the manifest is one this engine reads: AES-CBC, with one length of key throughout.
      ContentCipher* cipher = source.cipher();
      if (cipher == nullptr || scan.unsupported || marks.failed || (scan.aes128 && scan.aes256) ||
          cipher->keyLength() != (scan.aes256 ? 32u : 16u)) {
        return BookStatus::Encrypted;
      }
      // What each holds is longer or shorter than the ZIP says of it; where the manifest
      // doesn't say either, it is found now, once, so every reader of an entry has it
      // Measuring one also shows whether the key is the book's: a wrong one leaves no
      // deflate stream and no padding. Where every length was given, the smallest entry is
      // measured for that alone (a deflated one for choice: it tells a wrong key surely), so
      // a book opened with a key that isn't its own says so here, not a chapter in.
      bool keyTried = false;
      const ZipEntry* smallest = nullptr;
      for (size_t i = 0; i < zip_.entryCount(); ++i) {
        ZipEntry* e = zip_.mutableEntry(i);
        if (e->method != kMethodAesStored && e->method != kMethodAesDeflate) continue;
        if (e->uncompressedSize != kSizeUnknown) {
          if (smallest == nullptr || (e->method == kMethodAesDeflate && smallest->method != kMethodAesDeflate) ||
              (e->method == smallest->method && e->compressedSize < smallest->compressedSize)) {
            smallest = e;
          }
          continue;
        }
        uint32_t size = 0;
        const BookStatus measured = ZipEntryReader::measure(source, *e, scratch, &size);
        if (measured != BookStatus::Ok) return measured;
        e->uncompressedSize = size;
        keyTried = true;
      }
      if (!keyTried && smallest != nullptr) {
        ZipEntry probe = *smallest;
        probe.uncompressedSize = kSizeUnknown;
        uint32_t size = 0;
        const BookStatus measured = ZipEntryReader::measure(source, probe, scratch, &size);
        if (measured != BookStatus::Ok) return measured;
        if (size != smallest->uncompressedSize) return BookStatus::Encrypted;
      }
    }
  }

  const ZipEntry* container = zip_.find("META-INF/container.xml");
  if (container == nullptr) return BookStatus::NotEpub;

  const char* opfPath = nullptr;
  status = parseContainer(source, *container, bookArena, scratch, &opfPath);
  if (status != BookStatus::Ok) return status;

  const ZipEntry* opfEntry = zip_.find(opfPath);
  if (opfEntry == nullptr) return BookStatus::NotEpub;

  char opfDir[512];
  if (!dirName(opfPath, opfDir, sizeof(opfDir))) return BookStatus::Unsupported;

  PackageResult package;
  status = parsePackage(source, *opfEntry, opfDir, bookArena, scratch, &package);
  if (status != BookStatus::Ok) return status;

  metadata_ = package.metadata;
  manifest_ = package.manifest;
  manifestCount_ = package.manifestCount;
  spine_ = package.spine;
  spineCount_ = package.spineCount;

  // Prefer the EPUB 3 nav document; fall back to the EPUB 2 NCX. A book
  // without any TOC still opens — the spine is the authoritative reading
  // order and paging must not depend on navigation data.
  const int tocIndex = package.navIndex >= 0 ? package.navIndex : package.ncxIndex;
  if (tocIndex >= 0) {
    const ManifestItem& tocItem = manifest_[tocIndex];
    const ZipEntry* tocZipEntry = zip_.find(tocItem.href);
    if (tocZipEntry != nullptr) {
      char tocDir[512];
      if (!dirName(tocItem.href, tocDir, sizeof(tocDir))) return BookStatus::Unsupported;
      status = package.navIndex >= 0
                   ? parseNavToc(source, *tocZipEntry, tocDir, bookArena, scratch, &toc_,
                                 &tocCount_)
                   : parseNcxToc(source, *tocZipEntry, tocDir, bookArena, scratch, &toc_,
                                 &tocCount_);
      if (status != BookStatus::Ok) return status;
    }
  }
  return BookStatus::Ok;
}

BookStatus Book::openItem(const ManifestItem& item, ZipEntryReader* reader,
                          Arena& scratch) const {
  if (source_ == nullptr) return BookStatus::NotFound;
  const ZipEntry* entry = zip_.find(item.href);
  if (entry == nullptr) return BookStatus::NotFound;
  return reader->open(*source_, *entry, scratch);
}

}  // namespace book
}  // namespace freeink
