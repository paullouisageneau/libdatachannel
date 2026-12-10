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

#if GNUTLS_VERSION_NUMBER >= 0x030600
// Priorities to append to a priority string, as with OpenSSL: key exchange groups P-384, then
// P-256, then X25519; ciphers AES-256-GCM, then AES-128-GCM, then ChaCha20-Poly1305, then the rest
// of SECURE128's; and as a server our order wins over the client's (%SERVER_PRECEDENCE). GnuTLS
// before 3.6 has no group priorities, so it keeps its defaults.
const char *const PRIORITIES =
    "-GROUP-ALL:+GROUP-SECP384R1:+GROUP-SECP256R1:+GROUP-X25519:"
    "-CIPHER-ALL:+AES-256-GCM:+AES-128-GCM:+CHACHA20-POLY1305:+AES-256-CCM:+AES-128-CCM:"
    "+AES-256-CBC:+AES-128-CBC:%SERVER_PRECEDENCE";
#endif

// Appended last for DTLS, as with OpenSSL: AEAD cipher suites only, which drops the CBC ones,
// and ECDHE key exchange only, so no static RSA, which has no forward secrecy, and no
// finite-field DHE, whose parameters the server chooses
const char *const DTLS_RESTRICTIONS = "-MAC-ALL:+AEAD:-RSA:-DHE-RSA:-DHE-DSS";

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

#if MBEDTLS_VERSION_NUMBER >= 0x03010000
// Key exchange groups, most preferred first: P-384, then P-256, then X25519, as with OpenSSL. As a
// server, Mbed TLS always follows its own order.
const uint16_t KEY_EXCHANGE_GROUPS[] = {
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
    MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
    MBEDTLS_SSL_IANA_TLS_GROUP_NONE,
};
#endif

void init();

int random_func(void *rng, unsigned char *out, size_t len);

int safe_psa(std::function<int()> func);

bool check(int ret, const string &message = "MbedTLS error");

string format_time(const std::chrono::system_clock::time_point &tp);

std::shared_ptr<mbedtls_pk_context> new_pk_context();
std::shared_ptr<mbedtls_x509_crt> new_x509_crt();

// Mbed TLS's supported cipher suites, reordered as with OpenSSL: the TLS 1.3 and ECDHE suites with
// AES-256-GCM, then with AES-128-GCM, then with ChaCha20-Poly1305, then all others in Mbed TLS's
// order. Its default puts ChaCha20-Poly1305 first, and as a server Mbed TLS follows its own order.
// For DTLS, as with OpenSSL, only AEAD suites with ECDHE key exchange are kept: none with static
// RSA or static ECDH, which have no forward secrecy, finite-field DHE, or pre-shared keys. The
// list is zero-terminated and lives until exit, for mbedtls_ssl_conf_ciphersuites().
const int *cipher_suites(bool dtls = false);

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

// Key exchange groups for (D)TLS, in OpenSSL group list syntax, most preferred first: the hybrid
// post-quantum groups SecP384r1MLKEM1024 and X25519MLKEM768, then the classical groups P-384, P-256
// and X25519. As a (D)TLS 1.3 client, key shares ("*") are sent for SecP384r1MLKEM1024,
// X25519MLKEM768 and P-384, which fits the ClientHello in three records at the usual WebRTC MTU, so
// that a server that has any of them needs no HelloRetryRequest. This includes Chrome and Firefox,
// as Firefox takes an X25519MLKEM768 key share in place of the X25519 it prefers. A server that
// only takes X25519, like Chrome without post-quantum, asks for it with a HelloRetryRequest. P-256
// and X25519 are only meant for peers that lack P-384.
// - SecP384r1MLKEM1024 is the hybrid post-quantum group (RFC 10024) built on ML-KEM-1024 and P-384,
//   the strongest that OpenSSL offers.
// - X25519MLKEM768 is the hybrid post-quantum group (RFC 10024) that Chrome offers first for
//   WebRTC.
// - Both require (D)TLS 1.3 and are ignored in (D)TLS 1.2.
// - P-384 is the strongest classical group, a MUST for CNSA (D)TLS connections (RFC 9151 Section
//   5.1), and is needed in (D)TLS 1.2 with any server whose ECDSA certificate uses it, as the
//   server's certificate MUST respect the client's groups (RFC 8422 Section 5.3).
// - P-256 is a MUST for WebRTC over DTLS 1.2 (RFC 8827 Section 6.5) and for (D)TLS 1.3 (RFC 8446
//   Section 9.1).
// - X25519 is a SHOULD for (D)TLS 1.3 (RFC 8446 Section 9.1) and in BCP 195 (RFC 9325 Section
//   4.2.1).
// As a (D)TLS 1.3 server, the "/" puts each group in a tuple of its own, so the first one the
// client supports is chosen, with a HelloRetryRequest if the client sent no key share for it. In
// (D)TLS 1.2, which has no post-quantum groups, the transports set SSL_OP_CIPHER_SERVER_PREFERENCE
// so that the server picks P-384, then P-256, then X25519 as well.
const char *const KEY_EXCHANGE_GROUPS = "*SecP384r1MLKEM1024/*X25519MLKEM768/*P-384/P-256/X25519";

// Used in order if OpenSSL rejects KEY_EXCHANGE_GROUPS: versions before 3.5 lack the hybrid groups,
// DTLS 1.3 and the tuple syntax, and providers may lack some groups, X25519 in FIPS mode for
// instance. Without the tuple syntax, a (D)TLS 1.3 client sends a key share for the first group.
const char *const KEY_EXCHANGE_GROUPS_FALLBACKS[] = {"*X25519MLKEM768/*P-384/P-256/X25519",
                                                     "P-384:P-256:X25519", "P-384:P-256"};

void init();
string error_string(unsigned long error);

bool check(int success, const string &message = "OpenSSL error");
bool check_error(int err, const string &message = "OpenSSL error",
                 const SSL *ssl = nullptr);

// Sets KEY_EXCHANGE_GROUPS on ctx, or the first of KEY_EXCHANGE_GROUPS_FALLBACKS that OpenSSL
// takes.
void set_key_exchange_groups(SSL_CTX *ctx);

// Cipher suites, most preferred first, for the server preference that the transports set:
// AES-256-GCM, then AES-128-GCM, then ChaCha20-Poly1305. CIPHERS_PREFIX leads the (D)TLS 1.2 cipher
// lists, and TLS13_CIPHER_SUITES replaces OpenSSL's (D)TLS 1.3 default, which puts
// ChaCha20-Poly1305 second.
const char *const CIPHERS_PREFIX = "ECDHE+AESGCM+AES256:ECDHE+AESGCM:ECDHE+CHACHA20:";
const char *const TLS13_CIPHER_SUITES =
    "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_SHA256";

BIO *BIO_new_from_file(const string &filename);

void SSL_CTX_add_cert_to_store_from_pem(SSL_CTX *ctx, const string &pem);

} // namespace rtc::openssl

#endif

#endif
