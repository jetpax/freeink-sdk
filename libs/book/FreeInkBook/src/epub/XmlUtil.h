#pragma once

// FreeInkBook -- internal XML helpers shared by the package parsers and the
// SD-backed container catalog builder (not part of the public API).
//
// EPUB documents bind namespace prefixes inconsistently ("dc:title",
// "opf:item", or no prefix at all), so elements and attributes are matched on
// the local part of the qualified name.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "epub/XmlSax.h"

namespace freeink {
namespace book {
namespace xmlutil {

constexpr size_t kMaxTextCapture = 255;

inline const char* localName(const char* qname) {
  const char* colon = strrchr(qname, ':');
  return colon != nullptr ? colon + 1 : qname;
}

inline bool localIs(const char* qname, const char* local) {
  return strcmp(localName(qname), local) == 0;
}

inline const char* attrLocal(const char** atts, const char* local) {
  for (int i = 0; atts != nullptr && atts[i] != nullptr; i += 2) {
    if (localIs(atts[i], local)) return atts[i + 1];
  }
  return nullptr;
}

inline const char* attrExact(const char** atts, const char* qname) {
  for (int i = 0; atts != nullptr && atts[i] != nullptr; i += 2) {
    if (strcmp(atts[i], qname) == 0) return atts[i + 1];
  }
  return nullptr;
}

// True when `value` contains `token` as a whitespace-separated word (for
// attributes like properties="nav scripted").
inline bool hasToken(const char* value, const char* token) {
  if (value == nullptr) return false;
  const size_t tokenLen = strlen(token);
  const char* p = value;
  while (*p != '\0') {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
    const char* start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
    if (static_cast<size_t>(p - start) == tokenLen && strncmp(start, token, tokenLen) == 0) {
      return true;
    }
  }
  return false;
}

// Fixed-capacity accumulator for element text (titles, labels). Content
// beyond the cap is truncated, never overflowed.
struct TextCapture {
  char buf[kMaxTextCapture + 1];
  size_t len = 0;
  bool active = false;

  void begin() {
    active = true;
    len = 0;
    buf[0] = '\0';
  }
  void end() { active = false; }
  void add(const char* text, int textLen) {
    if (!active || textLen <= 0) return;
    size_t n = static_cast<size_t>(textLen);
    if (len + n > kMaxTextCapture) n = kMaxTextCapture - len;
    memcpy(buf + len, text, n);
    len += n;
    buf[len] = '\0';
  }
  // Trims leading/trailing ASCII whitespace in place and returns the string.
  const char* trimmed() {
    size_t start = 0;
    while (start < len && (buf[start] == ' ' || buf[start] == '\t' || buf[start] == '\n' ||
                           buf[start] == '\r')) {
      ++start;
    }
    size_t stop = len;
    while (stop > start && (buf[stop - 1] == ' ' || buf[stop - 1] == '\t' ||
                            buf[stop - 1] == '\n' || buf[stop - 1] == '\r')) {
      --stop;
    }
    buf[stop] = '\0';
    return buf + start;
  }
};

// Takes each entry the encryption manifest lists as AES-CBC content. `path` is the entry's
// path in the container, its percent-escapes undone. `stored` is true where the manifest says
// the content was not deflated before it was encrypted (Compression Method="0"); `sized` where
// it gives the content's own length (OriginalLength).
class ProtectedEntrySink {
 public:
  virtual ~ProtectedEntrySink() = default;
  virtual void onProtectedEntry(const char* path, bool aes256, bool stored, bool sized,
                                uint32_t size) = 0;
};

// META-INF/encryption.xml does NOT always mean DRM: retail EPUBs routinely
// declare only obfuscated embedded fonts (IDPF or Adobe mangling), which the
// engine never reads anyway. Anything beyond the two font-obfuscation
// algorithms is actual content encryption. The standard one, AES-CBC over each
// entry (W3C XML Encryption's aes128-cbc and aes256-cbc, as OCF has it), is
// read as it is opened when the application holds the book's key: each such
// entry goes to `sink`. Any other makes the book unreadable (unsupported).
class EncryptionScan : public XmlHandler {
 public:
  explicit EncryptionScan(ProtectedEntrySink* sink = nullptr) : sink_(sink) {}

  void onStartElement(const char* name, const char** atts) override {
    if (localIs(name, "EncryptedData")) {
      inData_ = true;
      aes_ = aes256_ = stored_ = sized_ = false;
      size_ = 0;
      path_[0] = '\0';
      return;
    }
    // A key wrapped for someone (EncryptedKey) names its own method and reference: not ours
    if (localIs(name, "EncryptedKey")) {
      ++inKey_;
      return;
    }
    if (inKey_ > 0) return;
    if (localIs(name, "EncryptionMethod")) {
      const char* alg = attrLocal(atts, "Algorithm");
      if (alg == nullptr) return;
      const bool fontObfuscation = strcmp(alg, "http://www.idpf.org/2008/embedding") == 0 ||
                                   strcmp(alg, "http://ns.adobe.com/pdf/enc#RC") == 0;
      if (fontObfuscation) return;
      contentEncrypted = true;
      if (strcmp(alg, "http://www.w3.org/2001/04/xmlenc#aes128-cbc") == 0) {
        aes_ = true;
      } else if (strcmp(alg, "http://www.w3.org/2001/04/xmlenc#aes256-cbc") == 0) {
        aes_ = aes256_ = true;
      } else {
        unsupported = true;
      }
    } else if (inData_ && localIs(name, "CipherReference")) {
      const char* uri = attrLocal(atts, "URI");
      if (uri != nullptr) unescape(uri);
    } else if (inData_ && localIs(name, "Compression")) {
      const char* method = attrLocal(atts, "Method");
      const char* length = attrLocal(atts, "OriginalLength");
      if (method != nullptr) stored_ = strcmp(method, "0") == 0;
      if (length != nullptr && *length >= '0' && *length <= '9') {
        sized_ = true;
        size_ = 0;
        for (const char* c = length; *c >= '0' && *c <= '9'; ++c) {
          size_ = size_ * 10 + static_cast<uint32_t>(*c - '0');
        }
      }
    }
  }

  void onEndElement(const char* name) override {
    if (localIs(name, "EncryptedKey")) {
      if (inKey_ > 0) --inKey_;
    } else if (localIs(name, "EncryptedData")) {
      if (aes_ && path_[0] != '\0') {
        ++protectedCount;
        if (aes256_) aes256 = true; else aes128 = true;
        if (sink_ != nullptr) sink_->onProtectedEntry(path_, aes256_, stored_, sized_, size_);
      } else if (aes_) {
        unsupported = true;         // content with no entry named, or a name too long to keep
      }
      inData_ = false;
    }
  }

  bool contentEncrypted = false;
  bool unsupported = false;         // content encrypted some way this engine doesn't read
  bool aes128 = false;
  bool aes256 = false;
  uint32_t protectedCount = 0;

 private:
  // A URI reference as a container path: %XX undone, anything after ? or # dropped.
  void unescape(const char* uri) {
    size_t n = 0;
    for (const char* c = uri; *c != '\0' && *c != '?' && *c != '#'; ++c) {
      char ch = *c;
      if (ch == '%' && hex(c[1]) >= 0 && hex(c[2]) >= 0) {
        ch = static_cast<char>(hex(c[1]) * 16 + hex(c[2]));
        c += 2;
      }
      if (n + 1 >= sizeof(path_)) {
        path_[0] = '\0';
        return;
      }
      path_[n++] = ch;
    }
    path_[n] = '\0';
  }
  static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  ProtectedEntrySink* sink_;
  bool inData_ = false;
  int inKey_ = 0;
  bool aes_ = false;
  bool aes256_ = false;
  bool stored_ = false;
  bool sized_ = false;
  uint32_t size_ = 0;
  char path_[1024] = "";
};

}  // namespace xmlutil
}  // namespace book
}  // namespace freeink
