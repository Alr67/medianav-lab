/* SPDX-License-Identifier: MIT */
/* Test adapter: the one BearSSL RSA call update.c makes, implemented in permanent_host.c. */
#pragma once
#include <stddef.h>

typedef struct {
    unsigned char *n;
    size_t nlen;
    unsigned char *e;
    size_t elen;
} br_rsa_public_key;

#define BR_HASH_OID_SHA256 ((const unsigned char *)"sha256")
int br_rsa_i31_pkcs1_vrfy(const unsigned char *x, size_t xlen, const unsigned char *oid,
                          size_t hash_len, const br_rsa_public_key *pk, unsigned char *out);
