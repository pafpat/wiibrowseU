// Verifie qu'une mise a jour vient bien du PC qui detient la cle privee (voir beta-server/signer.ps1).
// Le texte signe contient le numero de version et l'empreinte du fichier : un ancien fichier signe ne
// peut pas etre resservi sous un numero plus recent.
#include <cstdio>
#include <string>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include "cle_publique.h"

static std::string fileHash(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return "";
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    static unsigned char block[64 * 1024];
    size_t n;
    while ((n = fread(block, 1, sizeof block, f)) > 0) mbedtls_sha256_update_ret(&sha, block, n);
    const bool whole = !ferror(f);
    fclose(f);
    unsigned char hash[32];
    mbedtls_sha256_finish_ret(&sha, hash);
    mbedtls_sha256_free(&sha);
    std::string out;
    for (unsigned char b : hash) {
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return whole ? out : "";
}
static bool signedUpdate(const std::string &file, const std::string &build, const std::string &signature) {
    const std::string hash = fileHash(file);
    if (hash.empty() || signature.empty()) return false;
    const std::string message = "wwwiiu-update:" + build + " " + hash;
    unsigned char digest[32];
    if (mbedtls_sha256_ret((const unsigned char *) message.data(), message.size(), digest, 0) != 0) return false;
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    const bool ok = mbedtls_pk_parse_public_key(&key, (const unsigned char *) PUBLIC_KEY, sizeof PUBLIC_KEY) == 0 &&
        mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest, sizeof digest,
                          (const unsigned char *) signature.data(), signature.size()) == 0;
    mbedtls_pk_free(&key);
    return ok;
}
