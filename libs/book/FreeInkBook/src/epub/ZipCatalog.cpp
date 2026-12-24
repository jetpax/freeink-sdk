// FreeInkBook — ZIP central-directory catalog and streaming entry reader.

#include "epub/ZipCatalog.h"

#include <string.h>

#include "epub/MinizConfig.h"

namespace freeink {
namespace book {

// readAt may legally return fewer bytes than asked (SD adapters often pass
// through one FsFile::read); loop to the exact count.
static bool readFully(BookSource& source, uint64_t off, void* dst, uint32_t len) {
  uint8_t* p = static_cast<uint8_t*>(dst);
  uint32_t got = 0;
  while (got < len) {
    const int32_t n = source.readAt(off + got, p + got, len - got);
    if (n <= 0) return false;
    got += static_cast<uint32_t>(n);
  }
  return true;
}


namespace {

constexpr uint32_t kEocdSig = 0x06054b50;   // end of central directory
constexpr uint32_t kCentralSig = 0x02014b50;
constexpr uint32_t kLocalSig = 0x04034b50;
constexpr size_t kEocdMinSize = 22;
constexpr size_t kMaxCommentScan = 65535 + kEocdMinSize;
constexpr size_t kMaxNameLen = 1024;
// Compressed-input staging for the inflate loop. 2 KB doubles the number of
// source reads versus 4 KB but sequential SD reads at this size stay cheap,
// and on small-tier hosts every scratch KB decides whether a deflated
// chapter's build fits at all.
constexpr uint32_t kInBufSize = 2048;
constexpr uint16_t kMethodStored = 0;
constexpr uint16_t kMethodDeflate = 8;
// Ciphertext read and decrypted at a time for a protected entry: whole AES blocks.
constexpr uint32_t kCipherBufSize = 2048;
constexpr uint32_t kAesBlock = 16;

bool isAes(uint16_t method) { return method == kMethodAesStored || method == kMethodAesDeflate; }

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

uint32_t le32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// Buffered forward reader over a BookSource, used to walk the central
// directory without one readAt() per field.
class SeqReader {
 public:
  SeqReader(BookSource& source, uint64_t offset) : source_(source), pos_(offset) {}

  bool read(void* dst, uint32_t len) {
    uint8_t* out = static_cast<uint8_t*>(dst);
    while (len > 0) {
      if (avail_ == 0 && !refill()) return false;
      const uint32_t take = avail_ < len ? avail_ : len;
      memcpy(out, buf_ + bufPos_, take);
      out += take;
      bufPos_ += take;
      avail_ -= take;
      len -= take;
    }
    return true;
  }

  void skip(uint32_t len) {
    const uint32_t buffered = avail_ < len ? avail_ : len;
    bufPos_ += buffered;
    avail_ -= buffered;
    pos_ += len - buffered;
  }

 private:
  bool refill() {
    const int32_t n = source_.readAt(pos_, buf_, sizeof(buf_));
    if (n <= 0) return false;
    avail_ = static_cast<uint32_t>(n);
    bufPos_ = 0;
    pos_ += static_cast<uint32_t>(n);
    return true;
  }

  BookSource& source_;
  uint64_t pos_;
  uint8_t buf_[1024];
  uint32_t bufPos_ = 0;
  uint32_t avail_ = 0;
};

}  // namespace

uint32_t ZipCatalog::hashPath(const char* path) {
  uint32_t hash = 2166136261u;  // FNV-1a
  while (*path != '\0') {
    hash ^= static_cast<uint8_t>(*path++);
    hash *= 16777619u;
  }
  return hash;
}

BookStatus ZipCatalog::locateCentralDirectory(BookSource& source, uint32_t* dirOffsetOut,
                                              uint32_t* dirSizeOut, uint16_t* entryCountOut) {
  const uint64_t fileSize = source.size();
  if (fileSize < kEocdMinSize) return BookStatus::NotZip;

  // Find the end-of-central-directory record: scan backward from the end of
  // the file (the ZIP comment can push it up to 64 KB in) using a small
  // stack window with 3 bytes of overlap so the signature can straddle reads.
  const uint64_t maxBack = fileSize < kMaxCommentScan ? fileSize : kMaxCommentScan;
  uint64_t eocdPos = UINT64_MAX;
  uint64_t lowest = fileSize;  // lowest file offset scanned so far
  uint8_t window[4096 + 3];
  while (eocdPos == UINT64_MAX && (fileSize - lowest) < maxBack) {
    const uint64_t remain = maxBack - (fileSize - lowest);
    const uint32_t chunk = remain < 4096 ? static_cast<uint32_t>(remain) : 4096;
    const uint64_t off = lowest - chunk;
    const uint32_t overlap = (fileSize - lowest) < 3 ? static_cast<uint32_t>(fileSize - lowest) : 3;
    const uint32_t len = chunk + overlap;
    if (!readFully(source, off, window, len)) return BookStatus::IoError;
    for (int64_t i = static_cast<int64_t>(len) - 4; i >= 0; --i) {
      if (le32(window + i) == kEocdSig) {
        eocdPos = off + static_cast<uint64_t>(i);
        break;
      }
    }
    lowest = off;
  }
  if (eocdPos == UINT64_MAX || eocdPos + kEocdMinSize > fileSize) return BookStatus::NotZip;

  uint8_t eocd[kEocdMinSize];
  if (!readFully(source, eocdPos, eocd, kEocdMinSize)) {
    return BookStatus::IoError;
  }
  const uint16_t totalEntries = le16(eocd + 10);
  const uint32_t dirSize = le32(eocd + 12);
  const uint32_t dirOffset = le32(eocd + 16);
  if (totalEntries == 0xFFFF || dirOffset == 0xFFFFFFFFu || dirSize == 0xFFFFFFFFu) {
    return BookStatus::Unsupported;  // zip64
  }
  if (static_cast<uint64_t>(dirOffset) + dirSize > fileSize) return BookStatus::Truncated;
  *dirOffsetOut = dirOffset;
  *dirSizeOut = dirSize;
  *entryCountOut = totalEntries;
  return BookStatus::Ok;
}

BookStatus ZipCatalog::open(BookSource& source, Arena& arena) {
  source_ = &source;
  entries_ = nullptr;
  count_ = 0;

  uint32_t dirOffset = 0;
  uint32_t dirSize = 0;
  uint16_t totalEntries = 0;
  const BookStatus located = locateCentralDirectory(source, &dirOffset, &dirSize, &totalEntries);
  if (located != BookStatus::Ok) return located;

  ZipEntry* entries = arena.allocArray<ZipEntry>(totalEntries);
  if (entries == nullptr && totalEntries != 0) return BookStatus::OutOfMemory;

  SeqReader reader(source, dirOffset);
  for (uint16_t i = 0; i < totalEntries; ++i) {
    uint8_t hdr[46];
    if (!reader.read(hdr, sizeof(hdr))) return BookStatus::Truncated;
    if (le32(hdr) != kCentralSig) return BookStatus::NotZip;
    const uint16_t method = le16(hdr + 10);
    const uint32_t compressedSize = le32(hdr + 20);
    const uint32_t uncompressedSize = le32(hdr + 24);
    const uint16_t nameLen = le16(hdr + 28);
    const uint16_t extraLen = le16(hdr + 30);
    const uint16_t commentLen = le16(hdr + 32);
    const uint32_t localOffset = le32(hdr + 42);
    if (nameLen == 0 || nameLen > kMaxNameLen) return BookStatus::Unsupported;

    char* name = static_cast<char*>(arena.alloc(static_cast<size_t>(nameLen) + 1, 1));
    if (name == nullptr) return BookStatus::OutOfMemory;
    if (!reader.read(name, nameLen)) return BookStatus::Truncated;
    name[nameLen] = '\0';
    reader.skip(static_cast<uint32_t>(extraLen) + commentLen);

    ZipEntry& entry = entries[i];
    entry.name = name;
    entry.nameHash = hashPath(name);
    entry.method = method;
    entry.compressedSize = compressedSize;
    entry.uncompressedSize = uncompressedSize;
    entry.localHeaderOffset = localOffset;
  }

  entries_ = entries;
  count_ = totalEntries;
  return BookStatus::Ok;
}

namespace {

// Two paths the same but for the case of their ASCII letters
bool sameIgnoringCase(const char* a, const char* b) {
  for (;; ++a, ++b) {
    char x = *a, y = *b;
    if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
    if (x != y) return false;
    if (x == '\0') return true;
  }
}

}  // namespace

const ZipEntry* ZipCatalog::find(const char* path) const {
  if (path == nullptr) return nullptr;
  const uint32_t hash = hashPath(path);
  for (size_t i = 0; i < count_; ++i) {
    if (entries_[i].nameHash == hash && strcmp(entries_[i].name, path) == 0) {
      return &entries_[i];
    }
  }
  // A book made where file names don't mind case (Windows, macOS) can name a file
  // "Text/cover.xhtml" that the zip holds as "Text/Cover.xhtml": what its maker's reader found
  // is found here too
  for (size_t i = 0; i < count_; ++i) {
    if (sameIgnoringCase(entries_[i].name, path)) return &entries_[i];
  }
  return nullptr;
}

const ZipEntry* ZipCatalog::findByHash(const uint32_t nameHash) const {
  for (size_t i = 0; i < count_; ++i) {
    if (entries_[i].nameHash == nameHash) return &entries_[i];
  }
  return nullptr;
}

ZipEntry* ZipCatalog::mutableEntryByHash(const uint32_t nameHash) {
  for (size_t i = 0; i < count_; ++i) {
    if (entries_[i].nameHash == nameHash) return &entries_[i];
  }
  return nullptr;
}

BookStatus ZipEntryReader::open(BookSource& source, const ZipEntry& entry, Arena& scratch) {
  source_ = &source;
  entry_ = &entry;
  produced_ = 0;
  inPos_ = inAvail_ = compConsumed_ = 0;
  windowPos_ = pendingPos_ = pendingLen_ = 0;
  done_ = false;
  inflate_ = false;
  decompressor_ = nullptr;
  window_ = nullptr;
  inBuf_ = nullptr;
  cipher_ = nullptr;
  cipherBuf_ = nullptr;
  cipherPos_ = cipherLen_ = cipherLeft_ = 0;
  cipherOffset_ = 0;

  // Raw (headerless) synthetic entries — see rawEntry(): the source IS the
  // stored data, starting at offset 0.
  if (entry.localHeaderOffset == kRawHeaderOffset) {
    if (entry.method != kMethodStored || entry.compressedSize != entry.uncompressedSize) {
      return BookStatus::Unsupported;
    }
    dataOffset_ = 0;
    return BookStatus::Ok;
  }

  // The central directory and the local header may disagree on name/extra
  // lengths (some writers add extra fields locally), so the local header is
  // authoritative for where the data starts.
  uint8_t local[30];
  if (!readFully(source, entry.localHeaderOffset, local, sizeof(local))) {
    return BookStatus::IoError;
  }
  if (le32(local) != kLocalSig) return BookStatus::NotZip;
  const uint16_t nameLen = le16(local + 26);
  const uint16_t extraLen = le16(local + 28);
  dataOffset_ = static_cast<uint64_t>(entry.localHeaderOffset) + sizeof(local) + nameLen + extraLen;

  if (isAes(entry.method)) {
    // A protected entry: its IV, then whole blocks, the last of them padded. Without the
    // book's key it stays shut.
    cipher_ = source.cipher();
    if (cipher_ == nullptr) return BookStatus::Encrypted;
    if (entry.compressedSize < 2 * kAesBlock || (entry.compressedSize % kAesBlock) != 0) {
      return BookStatus::Truncated;
    }
    if (!readFully(source, dataOffset_, iv_, kAesBlock)) return BookStatus::IoError;
    cipherOffset_ = dataOffset_ + kAesBlock;
    cipherLeft_ = entry.compressedSize - kAesBlock;
    cipherBuf_ = static_cast<uint8_t*>(scratch.alloc(kCipherBufSize, 16));
    if (cipherBuf_ == nullptr) return BookStatus::OutOfMemory;
    if (entry.method == kMethodAesStored) return BookStatus::Ok;
  } else if (entry.method == kMethodStored) {
    if (entry.compressedSize != entry.uncompressedSize) return BookStatus::Truncated;
    return BookStatus::Ok;
  } else if (entry.method != kMethodDeflate) {
    return BookStatus::Unsupported;
  }

  inflate_ = true;
  decompressor_ = scratch.alloc(sizeof(tinfl_decompressor), alignof(uint64_t));
  window_ = static_cast<uint8_t*>(scratch.alloc(TINFL_LZ_DICT_SIZE, 16));
  inBuf_ = static_cast<uint8_t*>(scratch.alloc(kInBufSize, 16));
  if (decompressor_ == nullptr || window_ == nullptr || inBuf_ == nullptr) {
    return BookStatus::OutOfMemory;
  }
  tinfl_init(static_cast<tinfl_decompressor*>(decompressor_));
  return BookStatus::Ok;
}

int32_t ZipEntryReader::read(void* dst, uint32_t len) {
  if (source_ == nullptr || entry_ == nullptr) return -1;
  if (len == 0) return 0;
  return inflate_ ? readDeflated(static_cast<uint8_t*>(dst), len)
                  : readStored(static_cast<uint8_t*>(dst), len);
}

bool ZipEntryReader::moreInput() const {
  if (cipher_ != nullptr) return cipherLeft_ > 0 || cipherLen_ > 0;
  return compConsumed_ < entry_->compressedSize;
}

int32_t ZipEntryReader::decrypted(uint8_t* dst, uint32_t want) {
  uint32_t out = 0;
  while (out < want) {
    if (cipherLen_ == 0) {
      if (cipherLeft_ == 0) break;
      const uint32_t take = cipherLeft_ < kCipherBufSize ? cipherLeft_ : kCipherBufSize;
      if (!readFully(*source_, cipherOffset_, cipherBuf_, take)) return -1;
      // CBC: each block is unmasked with the ciphertext block before it, so the last one of
      // this read is kept for the next
      uint8_t next[kAesBlock];
      memcpy(next, cipherBuf_ + take - kAesBlock, kAesBlock);
      if (!cipher_->decrypt(iv_, cipherBuf_, take, cipherBuf_)) return -1;
      memcpy(iv_, next, kAesBlock);
      cipherOffset_ += take;
      cipherLeft_ -= take;
      cipherPos_ = 0;
      cipherLen_ = take;
      if (cipherLeft_ == 0) {
        // The last block's last byte says how many bytes of it are padding
        const uint8_t pad = cipherBuf_[take - 1];
        if (pad == 0 || pad > kAesBlock) return -1;
        cipherLen_ -= pad;
      }
      continue;
    }
    const uint32_t n = cipherLen_ < (want - out) ? cipherLen_ : (want - out);
    memcpy(dst + out, cipherBuf_ + cipherPos_, n);
    cipherPos_ += n;
    cipherLen_ -= n;
    out += n;
  }
  return static_cast<int32_t>(out);
}

BookStatus ZipEntryReader::measure(BookSource& source, const ZipEntry& entry, Arena& scratch,
                                   uint32_t* sizeOut) {
  *sizeOut = 0;
  ZipEntryReader reader;
  const size_t marked = scratch.mark();
  BookStatus status = reader.open(source, entry, scratch);
  if (status == BookStatus::Ok && entry.method == kMethodAesStored) {
    // The content is all but the IV and the padding: the last block says how much that is
    uint8_t tail[2 * kAesBlock];
    const uint64_t at = reader.dataOffset_ + entry.compressedSize - sizeof(tail);
    if (!readFully(source, at, tail, sizeof(tail))) {
      status = BookStatus::IoError;
    } else if (!reader.cipher_->decrypt(tail, tail + kAesBlock, kAesBlock, tail + kAesBlock) ||
               tail[sizeof(tail) - 1] == 0 || tail[sizeof(tail) - 1] > kAesBlock) {
      status = BookStatus::Encrypted;
    } else {
      *sizeOut = entry.compressedSize - kAesBlock - tail[sizeof(tail) - 1];
    }
  } else if (status == BookStatus::Ok) {
    uint8_t* buf = static_cast<uint8_t*>(scratch.alloc(1024, 1));
    if (buf == nullptr) {
      status = BookStatus::OutOfMemory;
    } else {
      for (;;) {
        const int32_t n = reader.read(buf, 1024);
        if (n < 0) {
          // What a wrong key makes of it is no deflate stream
          status = isAes(entry.method) ? BookStatus::Encrypted : BookStatus::Truncated;
          break;
        }
        if (n == 0) break;
      }
      *sizeOut = reader.totalProduced();
    }
  }
  scratch.release(marked);
  return status;
}

int32_t ZipEntryReader::readStored(uint8_t* dst, uint32_t len) {
  if (cipher_ != nullptr) {
    const int32_t n = decrypted(dst, len);
    if (n > 0) produced_ += static_cast<uint32_t>(n);
    return n;
  }
  const uint32_t remaining = entry_->uncompressedSize - produced_;
  const uint32_t want = remaining < len ? remaining : len;
  if (want == 0) return 0;
  const int32_t n = source_->readAt(dataOffset_ + produced_, dst, want);
  if (n <= 0) return -1;
  produced_ += static_cast<uint32_t>(n);
  return n;
}

int32_t ZipEntryReader::readDeflated(uint8_t* dst, uint32_t len) {
  tinfl_decompressor* decomp = static_cast<tinfl_decompressor*>(decompressor_);
  uint32_t out = 0;
  while (out < len) {
    if (pendingLen_ > 0) {
      const uint32_t take = pendingLen_ < (len - out) ? pendingLen_ : (len - out);
      memcpy(dst + out, window_ + pendingPos_, take);
      pendingPos_ += take;
      pendingLen_ -= take;
      out += take;
      continue;
    }
    if (done_) break;

    if (inAvail_ == 0 && cipher_ != nullptr && moreInput()) {
      // A protected entry's deflate stream comes out of the cipher, not straight off the card
      const int32_t n = decrypted(inBuf_, kInBufSize);
      if (n < 0) return -1;
      inAvail_ = static_cast<uint32_t>(n);
      inPos_ = 0;
      compConsumed_ += static_cast<uint32_t>(n);
    } else if (inAvail_ == 0 && cipher_ == nullptr && compConsumed_ < entry_->compressedSize) {
      const uint32_t left = entry_->compressedSize - compConsumed_;
      const uint32_t want = left < kInBufSize ? left : kInBufSize;
      const int32_t n = source_->readAt(dataOffset_ + compConsumed_, inBuf_, want);
      if (n <= 0) return -1;
      inAvail_ = static_cast<uint32_t>(n);
      inPos_ = 0;
      compConsumed_ += static_cast<uint32_t>(n);
    }

    size_t inBytes = inAvail_;
    size_t outBytes = TINFL_LZ_DICT_SIZE - windowPos_;
    const mz_uint32 flags = moreInput() ? TINFL_FLAG_HAS_MORE_INPUT : 0;
    const tinfl_status status = tinfl_decompress(decomp, inBuf_ + inPos_, &inBytes, window_,
                                                 window_ + windowPos_, &outBytes, flags);
    inPos_ += static_cast<uint32_t>(inBytes);
    inAvail_ -= static_cast<uint32_t>(inBytes);
    pendingPos_ = windowPos_;
    pendingLen_ = static_cast<uint32_t>(outBytes);
    windowPos_ = (windowPos_ + static_cast<uint32_t>(outBytes)) & (TINFL_LZ_DICT_SIZE - 1);

    if (status == TINFL_STATUS_DONE) {
      done_ = true;
    } else if (status < TINFL_STATUS_DONE) {
      return -1;  // corrupt stream
    } else if (inBytes == 0 && outBytes == 0) {
      // No progress: needing input we cannot supply means truncation.
      if (status == TINFL_STATUS_NEEDS_MORE_INPUT && !moreInput()) {
        return -1;
      }
      if (status != TINFL_STATUS_NEEDS_MORE_INPUT && status != TINFL_STATUS_HAS_MORE_OUTPUT) {
        return -1;
      }
    }
  }
  produced_ += out;
  return static_cast<int32_t>(out);
}

const char* bookStatusName(BookStatus status) {
  switch (status) {
    case BookStatus::Ok: return "Ok";
    case BookStatus::IoError: return "IoError";
    case BookStatus::NotZip: return "NotZip";
    case BookStatus::NotEpub: return "NotEpub";
    case BookStatus::Encrypted: return "Encrypted";
    case BookStatus::Truncated: return "Truncated";
    case BookStatus::Unsupported: return "Unsupported";
    case BookStatus::OutOfMemory: return "OutOfMemory";
    case BookStatus::ParseError: return "ParseError";
    case BookStatus::NotFound: return "NotFound";
    case BookStatus::Stale: return "Stale";
  }
  return "Unknown";
}

}  // namespace book
}  // namespace freeink
