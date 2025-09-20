#include "../include/sha_utils.h"
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

void sha256_buffer(const uint8_t *data, size_t len, char out_hex[HASH_HEX_LEN]) {
    
    unsigned char hash[EVP_MAX_MD_SIZE];
    unsigned int hash_len = 0;
    out_hex[0] = '\0';

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) {
        memset(out_hex, '0', 64);
        out_hex[64] = '\0';
        return;
    }

    if (EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) != 1) {
        EVP_MD_CTX_free(ctx);
        memset(out_hex, '0', 64);
        out_hex[64] = '\0';
        return;
    }

    if (len > 0 && data) {
        if (EVP_DigestUpdate(ctx, data, len) != 1) {
            EVP_MD_CTX_free(ctx);
            memset(out_hex, '0', 64);
            out_hex[64] = '\0';
            return;
        }
    }

    if (EVP_DigestFinal_ex(ctx, hash, &hash_len) != 1) {
        EVP_MD_CTX_free(ctx);
        memset(out_hex, '0', 64);
        out_hex[64] = '\0';
        return;
    }

    EVP_MD_CTX_free(ctx);

    for (unsigned int i = 0; i < hash_len; ++i) {
        sprintf(out_hex + (i * 2), "%02x", hash[i]);
    }
    out_hex[hash_len * 2] = '\0';
}
