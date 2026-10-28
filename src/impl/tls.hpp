/**
 * Copyright (c) 2019-2020 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#ifndef RTC_TLS_H
#define RTC_TLS_H

#include "common.hpp"

#include <chrono>

#if USE_GNUTLS

#include <gnutls/gnutls.h>

#include <gnutls/crypto.h>
#include <gnutls/dtls.h>
#include <gnutls/x509.h>

namespace rtc::gnutls {

bool check(int ret, const string &message = "GnuTLS error");

gnutls_certificate_credentials_t *new_credentials();
void free_credentials(gnutls_certificate_credentials_t *creds);

gnutls_x509_crt_t *new_crt();
void free_crt(gnutls_x509_crt_t *crt);

gnutls_x509_privkey_t *new_privkey();
void free_privkey(gnutls_x509_privkey_t *privkey);

gnutls_datum_t make_datum(char *data, size_t size);

} // namespace rtc::gnutls

#elif USE_MBEDTLS

#include "mbedtls/ssl.h"
#include "mbedtls/error.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"

// Mbed TLS version 3, relies on internal states when build with MBEDTLS_USE_PSA_CRYPTO.
// Mbed TLS version 4 always realies on internal states.
// In those scenarios, MBEDTLS_THREADING_C is required when using any Mbed TLS function
// unless all calls comes from the same thread.
#if !defined(MBEDTLS_THREADING_C) && (MBEDTLS_VERSION_MAJOR >= 4 || defined(MBEDTLS_USE_PSA_CRYPTO))
#error "Mbed TLS was not build with threading support (MBEDTLS_THREADING_C)."
#endif

namespace rtc::mbedtls {

void init();

int random_func(void *rng, unsigned char *out, size_t len);

int safe_psa(std::function<int()> func);

bool check(int ret, const string &message = "MbedTLS error");

string format_time(const std::chrono::system_clock::time_point &tp);

std::shared_ptr<mbedtls_pk_context> new_pk_context();
std::shared_ptr<mbedtls_x509_crt> new_x509_crt();

} // namespace rtc::mbedtls

#else // OPENSSL

#ifdef _WIN32
// Include winsock2.h header first since OpenSSL may include winsock.h
#include <winsock2.h>
#endif

#include <openssl/ssl.h>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#ifndef BIO_EOF
#define BIO_EOF -1
#endif

namespace rtc::openssl {

// Key exchange groups for (D)TLS, in OpenSSL group list syntax, most preferred first. As a client,
// they match what Chrome sends: the supported groups are X25519MLKEM768, X25519, P-256 and P-384,
// with key shares ("*") for X25519MLKEM768 and X25519, so that a (D)TLS 1.3 server needs no
// HelloRetryRequest whether or not it supports post-quantum key agreement.
// - X25519MLKEM768 is the hybrid post-quantum group (RFC 10024) that Chrome offers first for
//   WebRTC. It requires (D)TLS 1.3 and is ignored in (D)TLS 1.2.
// - X25519 is a SHOULD for (D)TLS 1.3 (RFC 8446 Section 9.1) and in BCP 195 (RFC 9325 Section
//   4.2.1), and is the classical group browsers prefer.
// - P-256 is a MUST for WebRTC over DTLS 1.2 (RFC 8827 Section 6.5) and for (D)TLS 1.3 (RFC 8446
//   Section 9.1).
// - P-384 is needed in (D)TLS 1.2 with any server whose ECDSA certificate uses it, as the server's
//   certificate MUST respect the client's groups (RFC 8422 Section 5.3), and is a MUST for CNSA
//   (D)TLS connections (RFC 9151 Section 5.1).
// As a (D)TLS 1.3 server, the "/" puts X25519MLKEM768 in a tuple of its own, so it is chosen
// whenever the client supports it, with a HelloRetryRequest if the client sent no key share for
// it. Otherwise, the classical group is the one the client sent a key share for, if any, to avoid
// a HelloRetryRequest.
const char *const KEY_EXCHANGE_GROUPS = "*X25519MLKEM768/*X25519:P-256:P-384";

// Used in order if OpenSSL rejects KEY_EXCHANGE_GROUPS: versions before 3.5 lack X25519MLKEM768
// and the tuple syntax, and providers may lack some groups, X25519 in FIPS mode for instance
const char *const KEY_EXCHANGE_GROUPS_FALLBACKS[] = {"X25519:P-256:P-384", "P-256:P-384"};

void init();
string error_string(unsigned long error);

bool check(int success, const string &message = "OpenSSL error");
bool check_error(int err, const string &message = "OpenSSL error",
                 const SSL *ssl = nullptr);

// Sets KEY_EXCHANGE_GROUPS on ctx, or the first of KEY_EXCHANGE_GROUPS_FALLBACKS that OpenSSL takes
void set_key_exchange_groups(SSL_CTX *ctx);

BIO *BIO_new_from_file(const string &filename);

void SSL_CTX_add_cert_to_store_from_pem(SSL_CTX *ctx, const string &pem);

} // namespace rtc::openssl

#endif

#endif
