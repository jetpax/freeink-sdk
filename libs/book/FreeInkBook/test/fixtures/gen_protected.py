#!/usr/bin/env python3
"""Make a protected twin of a staged EPUB folder, as OCF's encryption.xml has one: each content
file deflated, encrypted with AES-CBC under one key, its IV first, and stored in the ZIP; the
package document, the navigation and the container's own files left as they are.

    gen_protected.py <staged folder> <out.epub> <key as hex> [gcm|sized|stored]

The key's length chooses aes128-cbc (16 bytes) or aes256-cbc (32). The entries take turns at the
ways a manifest may describe one, so a reader meets them all: deflated with nothing said of its
length, deflated with its OriginalLength, and (the pictures) stored with and without one. "gcm"
names an algorithm the engine doesn't read; "sized" gives every entry its length, so a reader has
nothing to measure and must still tell a wrong key; "stored" does too, with nothing deflated.
AES is OpenSSL's, by its command line.
"""
import os
import subprocess
import sys
import zipfile
import zlib

stage, out, key_hex = sys.argv[1:4]
how = sys.argv[4] if len(sys.argv) > 4 else ""
gcm = how == "gcm"
sized, all_stored = how in ("sized", "stored"), how == "stored"
key = bytes.fromhex(key_hex)
ALG = "http://www.w3.org/2009/xmlenc11#aes256-gcm" if gcm else \
    "http://www.w3.org/2001/04/xmlenc#aes%d-cbc" % (8 * len(key))
PLAIN = ("mimetype", "META-INF/container.xml")


def encrypt(data):
    iv = os.urandom(16)
    cipher = "-aes-%d-cbc" % (8 * len(key))
    return iv + subprocess.run(["openssl", "enc", cipher, "-K", key_hex, "-iv", iv.hex()], input=data,
                               capture_output=True, check=True).stdout


names = []
for root, _dirs, files in os.walk(stage):
    for f in sorted(files):
        names.append(os.path.relpath(os.path.join(root, f), stage).replace(os.sep, "/"))
names.sort()
blocks = []
turn = 0
with zipfile.ZipFile(out, "w") as z:
    z.write(os.path.join(stage, "mimetype"), "mimetype", zipfile.ZIP_STORED)
    for name in names:
        if name == "mimetype":
            continue
        data = open(os.path.join(stage, name), "rb").read()
        low = name.lower()
        if name in PLAIN or low.endswith((".opf", ".ncx")) or "nav" in os.path.basename(low) or name.startswith("META-INF/"):
            z.writestr(zipfile.ZipInfo(name), data, zipfile.ZIP_DEFLATED)
            continue
        picture = low.endswith((".png", ".jpg", ".jpeg", ".gif"))
        turn += 1
        says = ""
        if picture or all_stored:
            body = data
            says = '<comp:Compression Method="0"%s/>' % (' OriginalLength="%d"' % len(data) if turn % 2 or sized else "")
        else:
            c = zlib.compressobj(9, zlib.DEFLATED, -15)
            body = c.compress(data) + c.flush()
            if turn % 2 or sized:
                says = '<comp:Compression Method="8" OriginalLength="%d"/>' % len(data)
        z.writestr(zipfile.ZipInfo(name), encrypt(body), zipfile.ZIP_STORED)
        uri = name.replace("%", "%25").replace(" ", "%20")
        blocks.append(
            '<enc:EncryptedData><enc:EncryptionMethod Algorithm="%s"/>'
            '<ds:KeyInfo><ds:KeyName>the book</ds:KeyName></ds:KeyInfo>'
            '<enc:CipherData><enc:CipherReference URI="%s"/></enc:CipherData>%s</enc:EncryptedData>'
            % (ALG, uri, '<enc:EncryptionProperties><enc:EncryptionProperty>%s</enc:EncryptionProperty>'
                         '</enc:EncryptionProperties>' % says if says else ""))
    # A key wrapped for someone names its own method: nothing the reader of the content minds
    wrapped = ('<enc:EncryptedKey Id="EK"><enc:EncryptionMethod Algorithm="http://www.w3.org/2001/04/xmlenc#rsa-1_5"/>'
               '<enc:CipherData><enc:CipherValue>AAAA</enc:CipherValue></enc:CipherData></enc:EncryptedKey>')
    z.writestr(zipfile.ZipInfo("META-INF/encryption.xml"),
               '<?xml version="1.0"?>\n<encryption xmlns="urn:oasis:names:tc:opendocument:xmlns:container" '
               'xmlns:enc="http://www.w3.org/2001/04/xmlenc#" xmlns:ds="http://www.w3.org/2000/09/xmldsig#" '
               'xmlns:comp="http://www.idpf.org/2016/encryption#compression">%s%s</encryption>\n'
               % (wrapped, "".join(blocks)), zipfile.ZIP_DEFLATED)
print("%s: %d protected entries (%s)" % (os.path.basename(out), len(blocks), ALG.rsplit("#", 1)[1]))
