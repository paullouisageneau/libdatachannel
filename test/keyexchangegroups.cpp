/**
 * Copyright (c) 2026 Apple Inc.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "test.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

#if TEST_OPENSSL
#include "impl/tls.hpp"
#endif

using namespace std;

// Modelling Chrome needs X25519MLKEM768 and the group tuple syntax, both new in OpenSSL 3.5
#if TEST_OPENSSL && OPENSSL_VERSION_NUMBER >= 0x30500000

namespace {

// Key exchange groups of each peer, in preference order, and how it picks a group as a server.
//
// Chrome runs BoringSSL with libwebrtc's groups: X25519, P-256 and P-384, preceded by
// X25519MLKEM768 when post-quantum key agreement is enabled, which it is by default since Chrome
// 149. A future Chrome may also prefer SecP384r1MLKEM1024, which BoringSSL does not support yet.
// As a (D)TLS 1.3 client, BoringSSL sends a key share for the first group, plus one for the first
// group after it that differs in being post-quantum or not. As a server, it picks the first
// of its own groups that the client supports, whatever the client's order or key shares, and sends
// a HelloRetryRequest if the client sent no key share for that group. Putting each group in its
// own tuple and setting SSL_OP_CIPHER_SERVER_PREFERENCE, which also applies to groups, makes an
// OpenSSL server choose the same way.
//
// Firefox runs NSS with X25519, X25519MLKEM768 (with DTLS 1.3), P-256, P-384, ffdhe2048 and
// ffdhe3072, and by default sends a key share for X25519 only. As a server, NSS picks the first of
// its own groups that the client supports, but takes a key share for the next one instead if it is
// about as strong, as X25519MLKEM768 is rated next to X25519. Putting these two in one tuple, the
// other groups in tuples of their own, and setting server preference models this.
// With media.webrtc.send_mlkem_keyshare, which is off by default, Firefox puts X25519MLKEM768 first
// and also sends a key share for X25519. As a server, NSS then rates X25519 next to X25519MLKEM768
// and P-256 next to X25519. Tuples cannot express these overlapping pairs exactly, but one tuple of
// all three chooses as NSS does with every client below.
//
// Safari runs the libwebrtc and BoringSSL embedded in WebKit, without post-quantum key agreement:
// it offers X25519, P-256 and P-384, with a key share for X25519. Its BoringSSL predates the change
// that made servers prefer their own groups, so as a server it picks the first of the client's
// groups that it supports. One tuple without server preference models this. Once WebKit updates
// BoringSSL, Safari will behave like Chrome without post-quantum.
struct Peer {
	const char *name;
	const char *groups;       // as a client, and as a server unless serverGroups is set
	const char *serverGroups; // as a server, if different
	bool serverPreference;    // whether the server's order wins over the client's in (D)TLS 1.2
	bool p384Certificate = false;     // whether its certificate uses P-384 rather than P-256
	bool noLegacyKeyExchange = false; // whether it refuses legacy key exchange, see below
};

const Peer ChromePqc2 = {"Chrome preferring SecP384r1MLKEM1024",
                         "*SecP384r1MLKEM1024:X25519MLKEM768:*X25519:P-256:P-384",
                         "SecP384r1MLKEM1024/X25519MLKEM768/X25519/P-256/P-384", true};
const Peer ChromePqc = {"Chrome", "*X25519MLKEM768:*X25519:P-256:P-384",
                        "X25519MLKEM768/X25519/P-256/P-384", true};
const Peer Chrome = {"Chrome without post-quantum", "X25519:P-256:P-384", "X25519/P-256/P-384",
                     true};
const Peer Firefox = {"Firefox", "*X25519:X25519MLKEM768:P-256:P-384:ffdhe2048:ffdhe3072",
                      "X25519:X25519MLKEM768/P-256/P-384/ffdhe2048/ffdhe3072", true};
const Peer FirefoxPqc = {"Firefox sending an ML-KEM key share",
                         "*X25519MLKEM768:*X25519:P-256:P-384:ffdhe2048:ffdhe3072",
                         "X25519MLKEM768:X25519:P-256/P-384/ffdhe2048/ffdhe3072", true};
const Peer Safari = {"Safari", "*X25519:P-256:P-384", "X25519:P-256:P-384", false};
// With DTLS 1.3 support, libdatachannel generates a P-384 certificate by default
#ifdef DTLS1_3_VERSION
const bool DefaultP384Certificate = true;
#else
const bool DefaultP384Certificate = false;
#endif
const Peer Libdatachannel = {"libdatachannel", rtc::openssl::KEY_EXCHANGE_GROUPS, nullptr, true,
                             DefaultP384Certificate};
// libdatachannel built with NO_DTLS_LEGACY_KEY_EXCHANGE
const Peer LibdatachannelNoLegacy = {"libdatachannel without legacy key exchange",
                                     rtc::openssl::NO_LEGACY_DTLS_KEY_EXCHANGE_GROUPS,
                                     nullptr,
                                     true,
                                     true,
                                     true};
const Peer LibdatachannelP256 = {"libdatachannel 0.25 (P-256 only)", "P-256", nullptr, false};
// A client that supports X25519 but sends a key share for P-256 only
const Peer P256First = {"P-256 first", "P-256:X25519:P-384", nullptr, false};

// Group names as returned by SSL_get0_group_name()
const char *const MLKEM1024 = "SecP384r1MLKEM1024";
const char *const MLKEM = "X25519MLKEM768";
const char *const X25519 = "x25519";
const char *const P384 = "secp384r1";
const char *const P256 = "secp256r1";

struct Case {
	const Peer &client;
	const Peer &server;
	const char *group13; // negotiated group in (D)TLS 1.3, or nullptr if the handshake must fail
	bool helloRetry13;   // whether (D)TLS 1.3 needs a HelloRetryRequest
	const char *group12; // negotiated group in (D)TLS 1.2, which has no post-quantum groups, or
	                     // nullptr if the handshake must fail
};

// Fails a handshake, as libdatachannel built with NO_DTLS_LEGACY_KEY_EXCHANGE does
const char *const FAILS = nullptr;

// libdatachannel 0.25 offers P-256 only, so in (D)TLS 1.2 it refuses a P-384 certificate, which
// libdatachannel generates by default with DTLS 1.3 support
const char *const P256_UNLESS_P384_CERTIFICATE = DefaultP384Certificate ? FAILS : P256;

const Case Cases[] = {
    {ChromePqc2, ChromePqc2, MLKEM1024, false, X25519},
    {ChromePqc2, ChromePqc, MLKEM, true, X25519},
    {ChromePqc2, Chrome, X25519, false, X25519},
    {ChromePqc2, Firefox, X25519, false, X25519},
    {ChromePqc2, FirefoxPqc, X25519, false, X25519},
    {ChromePqc2, Safari, X25519, false, X25519},
    {ChromePqc2, Libdatachannel, MLKEM1024, false, P384},
    {ChromePqc2, LibdatachannelP256, P256, true, P256},
    {ChromePqc, ChromePqc2, MLKEM, false, X25519},
    {ChromePqc, ChromePqc, MLKEM, false, X25519},
    {ChromePqc, Chrome, X25519, false, X25519},
    {ChromePqc, Firefox, X25519, false, X25519},
    {ChromePqc, FirefoxPqc, MLKEM, false, X25519},
    {ChromePqc, Safari, X25519, false, X25519},
    {ChromePqc, Libdatachannel, MLKEM, false, P384},
    {ChromePqc, LibdatachannelP256, P256, true, P256},
    {Chrome, ChromePqc2, X25519, false, X25519},
    {Chrome, ChromePqc, X25519, false, X25519},
    {Chrome, Chrome, X25519, false, X25519},
    {Chrome, Firefox, X25519, false, X25519},
    {Chrome, FirefoxPqc, X25519, false, X25519},
    {Chrome, Safari, X25519, false, X25519},
    {Chrome, Libdatachannel, P384, true, P384},
    {Chrome, LibdatachannelP256, P256, true, P256},
    {Firefox, ChromePqc2, MLKEM, true, X25519},
    {Firefox, ChromePqc, MLKEM, true, X25519},
    {Firefox, Chrome, X25519, false, X25519},
    {Firefox, Firefox, X25519, false, X25519},
    {Firefox, FirefoxPqc, X25519, false, X25519},
    {Firefox, Safari, X25519, false, X25519},
    {Firefox, Libdatachannel, MLKEM, true, P384},
    {Firefox, LibdatachannelP256, P256, true, P256},
    {FirefoxPqc, ChromePqc2, MLKEM, false, X25519},
    {FirefoxPqc, ChromePqc, MLKEM, false, X25519},
    {FirefoxPqc, Chrome, X25519, false, X25519},
    {FirefoxPqc, Firefox, X25519, false, X25519},
    {FirefoxPqc, FirefoxPqc, MLKEM, false, X25519},
    {FirefoxPqc, Safari, X25519, false, X25519},
    {FirefoxPqc, Libdatachannel, MLKEM, false, P384},
    {FirefoxPqc, LibdatachannelP256, P256, true, P256},
    {Safari, ChromePqc2, X25519, false, X25519},
    {Safari, ChromePqc, X25519, false, X25519},
    {Safari, Chrome, X25519, false, X25519},
    {Safari, Firefox, X25519, false, X25519},
    {Safari, FirefoxPqc, X25519, false, X25519},
    {Safari, Safari, X25519, false, X25519},
    {Safari, Libdatachannel, P384, true, P384},
    {Safari, LibdatachannelP256, P256, true, P256},
    {Libdatachannel, ChromePqc2, MLKEM1024, false, X25519},
    {Libdatachannel, ChromePqc, MLKEM, false, X25519},
    {Libdatachannel, Chrome, X25519, true, X25519},
    {Libdatachannel, Firefox, MLKEM, false, X25519},
    {Libdatachannel, FirefoxPqc, MLKEM, false, X25519},
    {Libdatachannel, Safari, P384, false, P384},
    {Libdatachannel, Libdatachannel, MLKEM1024, false, P384},
    {Libdatachannel, LibdatachannelP256, P256, true, P256_UNLESS_P384_CERTIFICATE},
    {LibdatachannelP256, ChromePqc2, P256, false, P256},
    {LibdatachannelP256, ChromePqc, P256, false, P256},
    {LibdatachannelP256, Chrome, P256, false, P256},
    {LibdatachannelP256, Firefox, P256, false, P256},
    {LibdatachannelP256, FirefoxPqc, P256, false, P256},
    {LibdatachannelP256, Safari, P256, false, P256},
    {LibdatachannelP256, Libdatachannel, P256, false, P256_UNLESS_P384_CERTIFICATE},
    {LibdatachannelP256, LibdatachannelP256, P256, false, P256},
    // libdatachannel asks for P-384 and Chrome for X25519
    {P256First, Libdatachannel, P384, true, P384},
    {P256First, ChromePqc2, X25519, true, X25519},
    {P256First, ChromePqc, X25519, true, X25519},
    {P256First, Firefox, X25519, true, X25519},
    {P256First, FirefoxPqc, P256, false, X25519},
    {P256First, Safari, P256, false, P256},
    // Without legacy key exchange, (D)TLS 1.3 must be post-quantum, and (D)TLS 1.2 must use P-384.
    // P-256 is listed too, only so that peers' P-256 certificates are accepted in (D)TLS 1.2, as
    // the groups restrict both certificates there. Servers that prefer P-256 over P-384 in (D)TLS
    // 1.2, like Chrome and Firefox, are refused.
    {LibdatachannelNoLegacy, ChromePqc2, MLKEM1024, false, FAILS},
    {LibdatachannelNoLegacy, ChromePqc, MLKEM, false, FAILS},
    {LibdatachannelNoLegacy, Chrome, FAILS, false, FAILS},
    {LibdatachannelNoLegacy, Firefox, MLKEM, false, FAILS},
    {LibdatachannelNoLegacy, FirefoxPqc, MLKEM, false, FAILS},
    {LibdatachannelNoLegacy, Safari, FAILS, false, P384},
    {LibdatachannelNoLegacy, Libdatachannel, MLKEM1024, false, P384},
    {LibdatachannelNoLegacy, LibdatachannelNoLegacy, MLKEM1024, false, P384},
    {LibdatachannelNoLegacy, LibdatachannelP256, FAILS, false, FAILS},
    {LibdatachannelNoLegacy, P256First, FAILS, false, P384},
    {ChromePqc2, LibdatachannelNoLegacy, MLKEM1024, false, P384},
    {ChromePqc, LibdatachannelNoLegacy, MLKEM, false, P384},
    {Chrome, LibdatachannelNoLegacy, FAILS, false, P384},
    {Firefox, LibdatachannelNoLegacy, MLKEM, true, P384},
    {FirefoxPqc, LibdatachannelNoLegacy, MLKEM, false, P384},
    {Safari, LibdatachannelNoLegacy, FAILS, false, P384},
    {Libdatachannel, LibdatachannelNoLegacy, MLKEM1024, false, P384},
    {LibdatachannelP256, LibdatachannelNoLegacy, FAILS, false, FAILS},
    {P256First, LibdatachannelNoLegacy, FAILS, false, P384},
};

// In (D)TLS 1.2, the client's groups also restrict the curve of the server's ECDSA certificate
// (RFC 8422 Section 5.3), so a client without P-384 cannot connect to a server with a P-384 one
struct CertificateCase {
	const Peer &client;
	bool failsOn12; // whether (D)TLS 1.2 fails against a server with a P-384 certificate
};

const CertificateCase CertificateCases[] = {
    {ChromePqc2, false},     {ChromePqc, false},         {Chrome, false},
    {Firefox, false},        {FirefoxPqc, false},        {Safari, false},
    {Libdatachannel, false}, {LibdatachannelP256, true}, {LibdatachannelNoLegacy, false},
};

struct Protocol {
	const char *name;
	bool datagram;
	int version;
	bool is13;
};

const Protocol Protocols[] = {
    {"TLS 1.2", false, TLS1_2_VERSION, false},
#ifndef OPENSSL_NO_TLS1_3
    {"TLS 1.3", false, TLS1_3_VERSION, true},
#endif
    {"DTLS 1.2", true, DTLS1_2_VERSION, false},
#if defined(DTLS1_3_VERSION) && !defined(OPENSSL_NO_DTLS1_3)
    {"DTLS 1.3", true, DTLS1_3_VERSION, true},
#endif
};

struct Credentials {
	EVP_PKEY *pkey = nullptr;
	X509 *cert = nullptr;

	explicit Credentials(const char *curve) {
		pkey = EVP_EC_gen(curve);
		cert = X509_new();
		if (!pkey || !cert)
			throw runtime_error("Failed to create key or certificate");

		X509_set_version(cert, 2);
		ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
		X509_gmtime_adj(X509_getm_notBefore(cert), 0);
		X509_gmtime_adj(X509_getm_notAfter(cert), 3600);
		X509_set_pubkey(cert, pkey);
		// X509_get_subject_name() returns a const name since OpenSSL 4.0, so build one and set it
		X509_NAME *name = X509_NAME_new();
		X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
		                           reinterpret_cast<const unsigned char *>("test"), -1, -1, 0);
		X509_set_subject_name(cert, name);
		X509_set_issuer_name(cert, name);
		X509_NAME_free(name);
		if (!X509_sign(cert, pkey, EVP_sha256()))
			throw runtime_error("Failed to sign certificate");
	}

	~Credentials() {
		X509_free(cert);
		EVP_PKEY_free(pkey);
	}

	Credentials(const Credentials &) = delete;
	Credentials &operator=(const Credentials &) = delete;
};

struct Endpoint {
	SSL_CTX *ctx = nullptr;
	SSL *ssl = nullptr;
	int serverHellosSent = 0;

	~Endpoint() {
		SSL_free(ssl);
		SSL_CTX_free(ctx);
	}
};

void MessageCallback(int writeP, int, int contentType, const void *buf, size_t len, SSL *,
                     void *arg) {
	if (writeP && contentType == SSL3_RT_HANDSHAKE && len > 0 &&
	    static_cast<const unsigned char *>(buf)[0] == SSL3_MT_SERVER_HELLO)
		++static_cast<Endpoint *>(arg)->serverHellosSent;
}

int AcceptAnyCertificate(int, X509_STORE_CTX *) { return 1; }

void setupEndpoint(Endpoint &endpoint, const Peer &peer, bool isClient, const Protocol &protocol,
                   const Credentials &credentials) {
	endpoint.ctx = SSL_CTX_new(protocol.datagram ? DTLS_method() : TLS_method());
	if (!endpoint.ctx)
		throw runtime_error("SSL_CTX_new failed");

	SSL_CTX_set_options(endpoint.ctx, SSL_OP_NO_TICKET);
	SSL_CTX_set_min_proto_version(endpoint.ctx,
	                              protocol.datagram ? DTLS1_2_VERSION : TLS1_2_VERSION);
	SSL_CTX_set_max_proto_version(endpoint.ctx, protocol.version);
	if (protocol.datagram) {
		SSL_CTX_set_options(endpoint.ctx, SSL_OP_NO_QUERY_MTU);
		SSL_CTX_set_read_ahead(endpoint.ctx, 1);
	}
	const char *groups = !isClient && peer.serverGroups ? peer.serverGroups : peer.groups;
	if (SSL_CTX_set1_groups_list(endpoint.ctx, groups) != 1)
		throw runtime_error(string("Failed to set groups ") + groups);
	if (!isClient && peer.serverPreference)
		SSL_CTX_set_options(endpoint.ctx, SSL_OP_CIPHER_SERVER_PREFERENCE);

	SSL_CTX_set_verify(endpoint.ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
	                   AcceptAnyCertificate);
	SSL_CTX_use_certificate(endpoint.ctx, credentials.cert);
	SSL_CTX_use_PrivateKey(endpoint.ctx, credentials.pkey);
	SSL_CTX_set_msg_callback(endpoint.ctx, MessageCallback);
	SSL_CTX_set_msg_callback_arg(endpoint.ctx, &endpoint);

	endpoint.ssl = SSL_new(endpoint.ctx);
	if (!endpoint.ssl)
		throw runtime_error("SSL_new failed");

	BIO *in = BIO_new(BIO_s_mem());
	BIO *out = BIO_new(BIO_s_mem());
	BIO_set_mem_eof_return(in, BIO_EOF);
	SSL_set_bio(endpoint.ssl, in, out);
	if (protocol.datagram)
		SSL_set_mtu(endpoint.ssl, 1200);

	if (isClient)
		SSL_set_connect_state(endpoint.ssl);
	else
		SSL_set_accept_state(endpoint.ssl);
}

// Moves everything pending from one endpoint to the other
void transfer(Endpoint &from, Endpoint &to) {
	char buffer[4096];
	int len;
	while ((len = BIO_read(SSL_get_wbio(from.ssl), buffer, sizeof(buffer))) > 0)
		BIO_write(SSL_get_rbio(to.ssl), buffer, len);
}

// Returns whether the handshake completed on both sides
bool handshake(Endpoint &client, Endpoint &server) {
	bool clientDone = false, serverDone = false;
	for (int i = 0; i < 16 && !(clientDone && serverDone); ++i) {
		if (!clientDone)
			clientDone = SSL_do_handshake(client.ssl) == 1;
		transfer(client, server);
		if (!serverDone)
			serverDone = SSL_do_handshake(server.ssl) == 1;
		transfer(server, client);
	}
	ERR_clear_error();
	return clientDone && serverDone;
}

void runCase(const Case &c, const Protocol &protocol, const Credentials &p256,
             const Credentials &p384) {
	const string label =
	    string(protocol.name) + ", client " + c.client.name + ", server " + c.server.name;

	Endpoint client, server;
	setupEndpoint(client, c.client, true, protocol, c.client.p384Certificate ? p384 : p256);
	setupEndpoint(server, c.server, false, protocol, c.server.p384Certificate ? p384 : p256);
	bool completed = handshake(client, server);

	// A peer without legacy key exchange refuses (D)TLS 1.3 without a post-quantum group, and
	// (D)TLS 1.2 without P-384, as libdatachannel does
	if (completed && (c.client.noLegacyKeyExchange || c.server.noLegacyKeyExchange) &&
	    !rtc::openssl::uses_no_legacy_key_exchange(client.ssl))
		completed = false;

	const char *expectedGroup = protocol.is13 ? c.group13 : c.group12;
	if (!expectedGroup) {
		if (completed)
			throw runtime_error(label + ": handshake unexpectedly completed with " +
			                    SSL_get0_group_name(client.ssl));

		cout << label << ": failed as expected" << endl;
		return;
	}
	if (!completed)
		throw runtime_error(label + ": handshake did not complete");

	if (SSL_version(client.ssl) != protocol.version)
		throw runtime_error(label + ": negotiated " + SSL_get_version(client.ssl));

	const char *name = SSL_get0_group_name(client.ssl);
	const string group = name ? name : "none";
	if (OPENSSL_strcasecmp(group.c_str(), expectedGroup) != 0)
		throw runtime_error(label + ": negotiated group " + group + ", expected " + expectedGroup);

	const bool helloRetry = server.serverHellosSent > 1;
	const bool expectedHelloRetry = protocol.is13 && c.helloRetry13;
	if (helloRetry != expectedHelloRetry)
		throw runtime_error(label + ": negotiated group " + group +
		                    (helloRetry ? " after an unexpected HelloRetryRequest"
		                                : " without the expected HelloRetryRequest"));

	cout << label << ": " << group << (helloRetry ? " after HelloRetryRequest" : "") << endl;
}

void runCertificateCase(const CertificateCase &c, const Protocol &protocol,
                        const Credentials &clientCredentials,
                        const Credentials &serverCredentials) {
	const string label = string(protocol.name) + ", client " + c.client.name +
	                     ", server libdatachannel with a P-384 certificate";

	Endpoint client, server;
	setupEndpoint(client, c.client, true, protocol,
	              c.client.p384Certificate ? serverCredentials : clientCredentials);
	setupEndpoint(server, Libdatachannel, false, protocol, serverCredentials);
	const bool completed = handshake(client, server);
	const bool expectedCompleted = protocol.is13 || !c.failsOn12;
	if (completed != expectedCompleted)
		throw runtime_error(label + (completed ? ": handshake unexpectedly completed"
		                                       : ": handshake did not complete"));

	cout << label << ": " << (completed ? "connected" : "failed as expected") << endl;
}

} // namespace

TestResult test_key_exchange_groups() {
	// OpenSSL may be built without some groups, ML-KEM for instance, or lack them in FIPS mode
	for (const Peer *peer :
	     {&ChromePqc2, &ChromePqc, &Chrome, &Firefox, &FirefoxPqc, &Safari, &Libdatachannel,
	      &LibdatachannelNoLegacy, &LibdatachannelP256, &P256First}) {
		for (const char *groups : {peer->groups, peer->serverGroups}) {
			if (!groups)
				continue;
			SSL_CTX *ctx = SSL_CTX_new(TLS_method());
			const bool available = ctx && SSL_CTX_set1_groups_list(ctx, groups) == 1;
			SSL_CTX_free(ctx);
			ERR_clear_error();
			if (!available) {
				cout << "Skipped: OpenSSL lacks some of " << groups << endl;
				return TestResult(true);
			}
		}
	}

	// Run every case and report all mismatches, not only the first one
	int failures = 0;
	string firstFailure;
	auto run = [&](const auto &f) {
		try {
			f();
		} catch (const exception &e) {
			cout << "Failed: " << e.what() << endl;
			if (failures++ == 0)
				firstFailure = e.what();
		}
	};

	try {
		const Credentials p256("P-256"), p384("P-384");
		for (const auto &protocol : Protocols) {
			for (const auto &c : Cases)
				run([&] { runCase(c, protocol, p256, p384); });
			for (const auto &c : CertificateCases)
				run([&] { runCertificateCase(c, protocol, p256, p384); });
		}
	} catch (const exception &e) {
		return TestResult(false, e.what());
	}

	if (failures > 0)
		return TestResult(false, to_string(failures) + " cases failed, first: " + firstFailure);

	return TestResult(true);
}

#else

TestResult test_key_exchange_groups() {
#if TEST_OPENSSL
	cout << "Skipped: modelling Chrome's key exchange groups needs OpenSSL 3.5 or later" << endl;
#else
	cout << "Skipped: key exchange groups are only configured with OpenSSL" << endl;
#endif
	return TestResult(true);
}

#endif
