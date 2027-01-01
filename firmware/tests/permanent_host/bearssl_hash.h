/* SPDX-License-Identifier: MIT */
/* Test adapter: BearSSL hash names over the host OpenSSL SHA-256. */
#pragma once
#include <openssl/sha.h>

typedef SHA256_CTX br_sha256_context;
#define br_sha256_init(c) SHA256_Init(c)
#define br_sha256_update(c, data, size) SHA256_Update(c, data, size)
#define br_sha256_out(c, out) \
    do { SHA256_CTX copy = *(c); SHA256_Final(out, &copy); } while (0)
