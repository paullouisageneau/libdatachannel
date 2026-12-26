/**
 * Copyright (c) 2019-2020 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "tls.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#if USE_GNUTLS

namespace rtc::gnutls {

// Return false on non-fatal error
bool check(int ret, const string &message) {
	if (ret < 0) {
		if (!gnutls_error_is_fatal(ret)) {
			return false;
		}
		throw std::runtime_error(message + ": " + gnutls_strerror(ret));
	}
	return true;
}

gnutls_certificate_credentials_t *new_credentials() {
	auto creds = new gnutls_certificate_credentials_t;
	gnutls::check(gnutls_certificate_allocate_credentials(creds));
	return creds;
}

void free_credentials(gnutls_certificate_credentials_t *creds) {
	gnutls_certificate_free_credentials(*creds);
	delete creds;
}

gnutls_x509_crt_t *new_crt() {
	auto crt = new gnutls_x509_crt_t;
	gnutls::check(gnutls_x509_crt_init(crt));
	return crt;
}

void free_crt(gnutls_x509_crt_t *crt) {
	gnutls_x509_crt_deinit(*crt);
	delete crt;
}

gnutls_x509_privkey_t *new_privkey() {
	auto privkey = new gnutls_x509_privkey_t;
	gnutls::check(gnutls_x509_privkey_init(privkey));
	return privkey;
}

void free_privkey(gnutls_x509_privkey_t *privkey) {
	gnutls_x509_privkey_deinit(*privkey);
	delete privkey;
}

gnutls_datum_t make_datum(char *data, size_t size) {
	gnutls_datum_t datum;
	datum.data = reinterpret_cast<unsigned char *>(data);
	datum.size = size;
	return datum;
}

namespace {

thread_local int transportErrno = 0;

int transport_errno_func(gnutls_transport_ptr_t) { return transportErrno; }

} // namespace

void set_transport_errno_function(gnutls_session_t session) {
	gnutls_transport_set_errno_function(session, transport_errno_func);
}

void set_transport_errno(int err) { transportErrno = err; }

} // namespace rtc::gnutls

#elif USE_MBEDTLS

#include <time.h>

namespace {

// Safe gmtime
int my_gmtime(const time_t *t, struct tm *buf) {
#ifdef _WIN32
	return ::gmtime_s(buf, t) == 0 ? 0 : -1;
#else // POSIX
	return ::gmtime_r(t, buf) != NULL ? 0 : -1;
#endif
}

// Format time_t as UTC
size_t my_strftme(char *buf, size_t size, const char *format, const time_t *t) {
	struct tm g;
	if (my_gmtime(t, &g) != 0)
		return 0;

	return ::strftime(buf, size, format, &g);
}

} // namespace

namespace rtc::mbedtls {

void init() {
	check(psa_crypto_init(), "psa_crypto_init failed.");
}

#if !defined(MBEDTLS_THREADING_C)
std::mutex psa_mutex;

int safe_psa(std::function<int()> func) {
	std::unique_lock<std::mutex> lock(psa_mutex);
	return func();
}

int random_func(void *rng, unsigned char *out, size_t len) {
	std::unique_lock<std::mutex> lock(psa_mutex);
	(void)rng;
	return psa_generate_random(out, len);
}
#else
int safe_psa(std::function<int()> func) {
	return func();
}
int random_func(void *rng, unsigned char *out, size_t len) {
	(void)rng;
	return psa_generate_random(out, len);
}
#endif

// Return false on non-fatal error
bool check(int ret, const string &message) {
	if (ret < 0) {
		if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE ||
		    ret == MBEDTLS_ERR_SSL_ASYNC_IN_PROGRESS || ret == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS ||
		    ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
			return false;

		const size_t bufferSize = 1024;
		char buffer[bufferSize];
		mbedtls_strerror(ret, reinterpret_cast<char *>(buffer), bufferSize);
		throw std::runtime_error(message + ": " + std::string(buffer));
	}
	return true;
}

string format_time(const std::chrono::system_clock::time_point &tp) {
	time_t t = std::chrono::system_clock::to_time_t(tp);
	const size_t bufferSize = 256;
	char buffer[bufferSize];
	if (my_strftme(buffer, bufferSize, "%Y%m%d%H%M%S", &t) == 0)
		throw std::runtime_error("Time conversion failed");

	return {buffer};
};

std::shared_ptr<mbedtls_pk_context> new_pk_context() {
	return std::shared_ptr<mbedtls_pk_context>{[]() {
		                                           auto p = new mbedtls_pk_context;
		                                           mbedtls_pk_init(p);
		                                           return p;
	                                           }(),
	                                           [](mbedtls_pk_context *p) {
		                                           mbedtls_pk_free(p);
		                                           delete p;
	                                           }};
}

const int *cipher_suites(bool dtls) {
	auto make = [](bool forDtls) {
		// Suite names look like TLS1-3-AES-256-GCM-SHA384 or
		// TLS-ECDHE-ECDSA-WITH-AES-256-GCM-SHA384
		const char *const preferred[] = {"AES-256-GCM", "AES-128-GCM", "CHACHA20-POLY1305"};
		std::vector<int> all;
		for (const int *id = mbedtls_ssl_list_ciphersuites(); *id != 0; ++id) {
			const string name = mbedtls_ssl_get_ciphersuite_name(*id);
			if (forDtls) {
				// ECDHE key exchange only, as with OpenSSL: no static RSA or static ECDH, which have
				// no forward secrecy (the latter prefix does not match TLS-ECDHE-), no finite-field
				// DHE, whose parameters the server chooses, and no pre-shared keys
				if (name.rfind("TLS-RSA-", 0) == 0 || name.rfind("TLS-ECDH-", 0) == 0 ||
				    name.rfind("TLS-DHE-", 0) == 0 || name.find("PSK-") != string::npos)
					continue;
				const bool aead = name.find("-GCM") != string::npos ||
				                  name.find("-CCM") != string::npos ||
				                  name.find("CHACHA20-POLY1305") != string::npos;
				if (!aead)
					continue;
			}
			all.push_back(*id);
		}

		auto rank = [&](int id) {
			const string name = mbedtls_ssl_get_ciphersuite_name(id);
			const bool forwardSecret = name.rfind("TLS1-3-", 0) == 0 ||
			                           name.rfind("TLS-ECDHE-ECDSA-", 0) == 0 ||
			                           name.rfind("TLS-ECDHE-RSA-", 0) == 0;
			if (forwardSecret)
				for (size_t i = 0; i < std::size(preferred); ++i)
					if (name.find(preferred[i]) != string::npos)
						return i;
			return std::size(preferred);
		};
		std::stable_sort(all.begin(), all.end(), [&](int a, int b) { return rank(a) < rank(b); });
		all.push_back(0);
		return all;
	};
	static const std::vector<int> tlsSuites = make(false);
	static const std::vector<int> dtlsSuites = make(true);
	return dtls ? dtlsSuites.data() : tlsSuites.data();
}

std::shared_ptr<mbedtls_x509_crt> new_x509_crt() {
	return std::shared_ptr<mbedtls_x509_crt>{[]() {
		                                         auto p = new mbedtls_x509_crt;
		                                         mbedtls_x509_crt_init(p);
		                                         return p;
	                                         }(),
	                                         [](mbedtls_x509_crt *crt) {
		                                         mbedtls_x509_crt_free(crt);
		                                         delete crt;
	                                         }};
}

} // namespace rtc::mbedtls

#else // OPENSSL

namespace rtc::openssl {

void init() {
	static std::mutex mutex;
	static bool done = false;

	std::lock_guard lock(mutex);
	if (!std::exchange(done, true)) {
		uint64_t ssl_opts = OPENSSL_INIT_LOAD_SSL_STRINGS | OPENSSL_INIT_LOAD_CRYPTO_STRINGS;
#ifdef OPENSSL_INIT_NO_ATEXIT
		ssl_opts |= OPENSSL_INIT_NO_ATEXIT;
#endif
		OPENSSL_init_ssl(ssl_opts, nullptr);
		OPENSSL_init_crypto(OPENSSL_INIT_LOAD_CRYPTO_STRINGS, nullptr);
	}
}

string error_string(unsigned long error) {
	const size_t bufferSize = 256;
	char buffer[bufferSize];
	ERR_error_string_n(error, buffer, bufferSize);
	return {buffer};
}

bool check(int success, const string &message) {
	unsigned long last_error = ERR_peek_last_error();
	ERR_clear_error();

	if (success > 0)
		return true;

	throw std::runtime_error(message + (last_error != 0 ? ": " + error_string(last_error) : ""));
}

void set_key_exchange_groups(SSL_CTX *ctx, bool dtls) {
#if RTC_NO_DTLS_LEGACY_KEY_EXCHANGE
	if (dtls) {
		int success = SSL_CTX_set1_groups_list(ctx, NO_LEGACY_DTLS_KEY_EXCHANGE_GROUPS);
		for (const char *groups : NO_LEGACY_DTLS_KEY_EXCHANGE_GROUPS_FALLBACKS) {
			if (success == 1)
				break;
			ERR_clear_error();
			success = SSL_CTX_set1_groups_list(ctx, groups);
		}
		check(success, "Failed to set SSL groups");
		return;
	}
#else
	(void)dtls;
#endif
	int success = SSL_CTX_set1_groups_list(ctx, KEY_EXCHANGE_GROUPS);
	for (const char *groups : KEY_EXCHANGE_GROUPS_FALLBACKS) {
		if (success == 1)
			break;
		ERR_clear_error();
		success = SSL_CTX_set1_groups_list(ctx, groups);
	}
	check(success, "Failed to set SSL groups");
}

namespace {

string want_string(int want) {
	switch (want) {
	case SSL_NOTHING:
		return "nothing";
	case SSL_WRITING:
		return "writing";
	case SSL_READING:
		return "reading";
	case SSL_X509_LOOKUP:
		return "x509_lookup";
#ifdef SSL_RETRY_VERIFY
	case SSL_RETRY_VERIFY:
		return "retry_verify";
#endif
	default:
		return std::to_string(want);
	}
}

} // namespace

// Return false on recoverable error
bool check_error(int err, const string &message, const SSL *ssl) {
	unsigned long last_error = ERR_peek_last_error();
	ERR_clear_error();

	if (err == SSL_ERROR_NONE)
		return true;

	if (err == SSL_ERROR_ZERO_RETURN)
		throw std::runtime_error(message + ": peer closed connection");

	if (err == SSL_ERROR_SYSCALL) {
		// SSL_get_error() returns SSL_ERROR_SYSCALL both for a real I/O failure and as its
		// fall-through: when the SSL object wants I/O but the corresponding BIO's retry flags
		// do not say so, it drops past every branch and lands here with an empty error queue.
		// The transports below feed OpenSSL from memory BIOs, so that fall-through is a likely
		// cause, and a bare "fatal I/O error" does not distinguish it. SSL_want() is the SSL
		// object's own state, so it is meaningful regardless of where any syscall happened.
		string detail = ": fatal I/O error";
		if (ssl)
			detail += " (want=" + want_string(SSL_want(ssl)) + ")";
		throw std::runtime_error(message + detail);
	}

	if (err == SSL_ERROR_SSL)
		throw std::runtime_error(message +
		                         (last_error != 0 ? ": " + error_string(last_error) : ""));

	// SSL_ERROR_WANT_READ and SSL_ERROR_WANT_WRITE end up here
	return false;
}

BIO *BIO_new_from_file(const string &filename) {
	BIO *bio = nullptr;
	try {
		std::ifstream ifs(filename, std::ifstream::in | std::ifstream::binary);
		if (!ifs.is_open())
			return nullptr;

		bio = BIO_new(BIO_s_mem());

		const size_t bufferSize = 4096;
		char buffer[bufferSize];
		while (ifs.good()) {
			ifs.read(buffer, bufferSize);
			BIO_write(bio, buffer, int(ifs.gcount()));
		}
		ifs.close();
		return bio;

	} catch (const std::exception &) {
		BIO_free(bio);
		return nullptr;
	}
}

void SSL_CTX_add_cert_to_store_from_pem(SSL_CTX *ctx, const string &pem) {
	X509_STORE *store = SSL_CTX_get_cert_store(ctx);
	if (!store) {
		throw std::runtime_error("Failed to get certificate store");
	}

	BIO *bio = BIO_new(BIO_s_mem());
	BIO_write(bio, pem.data(), int(pem.size()));
	STACK_OF(X509_INFO) *certs = PEM_X509_INFO_read_bio(bio, nullptr, nullptr, nullptr);
	BIO_free(bio);
	if (!certs) {
		throw std::runtime_error("Failed to load PEM certificate");
	}

	for (int i = 0; i < sk_X509_INFO_num(certs); i++) {
		X509_INFO *value = sk_X509_INFO_value(certs, i);
		if (value->x509) {
			if (!X509_STORE_add_cert(store, value->x509)) {
				unsigned long error = ERR_get_error();
				if (ERR_GET_REASON(error) != X509_R_CERT_ALREADY_IN_HASH_TABLE) {
					sk_X509_INFO_pop_free(certs, X509_INFO_free);
					throw std::runtime_error("Failed to add certificate to store: " +
					                         openssl::error_string(error));
				}
			}
		}
		if (value->crl) {
			if (!X509_STORE_add_crl(store, value->crl)) {
				unsigned long error = ERR_get_error();
				sk_X509_INFO_pop_free(certs, X509_INFO_free);
				throw std::runtime_error("Failed to add CRL to store: " +
				                         openssl::error_string(error));
			}
		}
	}

	sk_X509_INFO_pop_free(certs, X509_INFO_free);
}

} // namespace rtc::openssl

#endif
