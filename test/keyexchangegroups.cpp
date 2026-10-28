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
// 149. As a (D)TLS 1.3 client, BoringSSL sends a key share for the first group, plus one for the
// first group after it that differs in being post-quantum or not. As a server, it picks the first
// of its own groups that the client supports, whatever the client's order or key shares, and sends
// a HelloRetryRequest if the client sent no key share for that group. Putting each group in its
// own tuple and setting SSL_OP_CIPHER_SERVER_PREFERENCE, which also applies to groups, makes an
// OpenSSL server choose the same way.
struct Peer {
	const char *name;
	const char *groups;       // as a client, and as a server unless serverGroups is set
	const char *serverGroups; // as a server, if different
	bool serverPreference;    // whether the server's order wins over the client's in (D)TLS 1.2
};

const Peer ChromePqc = {"Chrome", "*X25519MLKEM768:*X25519:P-256:P-384",
                        "X25519MLKEM768/X25519/P-256/P-384", true};
const Peer Chrome = {"Chrome without post-quantum", "X25519:P-256:P-384", "X25519/P-256/P-384",
                     true};
const Peer Libdatachannel = {"libdatachannel", rtc::openssl::KEY_EXCHANGE_GROUPS, nullptr, false};
const Peer LibdatachannelP256 = {"libdatachannel 0.25 (P-256 only)", "P-256", nullptr, false};
// A client that supports X25519 but sends a key share for P-256 only
const Peer P256First = {"P-256 first", "P-256:X25519:P-384", nullptr, false};

// Group names as returned by SSL_get0_group_name()
const char *const MLKEM = "X25519MLKEM768";
const char *const X25519 = "x25519";
const char *const P256 = "secp256r1";

struct Case {
	const Peer &client;
	const Peer &server;
	const char *group13; // negotiated group in (D)TLS 1.3
	bool helloRetry13;   // whether (D)TLS 1.3 needs a HelloRetryRequest
	const char *group12; // negotiated group in (D)TLS 1.2, which has no post-quantum groups
};

const Case Cases[] = {
    {ChromePqc, ChromePqc, MLKEM, false, X25519},
    {ChromePqc, Chrome, X25519, false, X25519},
    {ChromePqc, Libdatachannel, MLKEM, false, X25519},
    {ChromePqc, LibdatachannelP256, P256, true, P256},
    {Chrome, ChromePqc, X25519, false, X25519},
    {Chrome, Chrome, X25519, false, X25519},
    {Chrome, Libdatachannel, X25519, false, X25519},
    {Chrome, LibdatachannelP256, P256, true, P256},
    {Libdatachannel, ChromePqc, MLKEM, false, X25519},
    {Libdatachannel, Chrome, X25519, false, X25519},
    {Libdatachannel, Libdatachannel, MLKEM, false, X25519},
    {Libdatachannel, LibdatachannelP256, P256, true, P256},
    {LibdatachannelP256, ChromePqc, P256, false, P256},
    {LibdatachannelP256, Chrome, P256, false, P256},
    {LibdatachannelP256, Libdatachannel, P256, false, P256},
    {LibdatachannelP256, LibdatachannelP256, P256, false, P256},
    // libdatachannel takes the classical key share it is sent, while Chrome asks for X25519
    {P256First, Libdatachannel, P256, false, P256},
    {P256First, ChromePqc, X25519, true, X25519},
};

// In (D)TLS 1.2, the client's groups also restrict the curve of the server's ECDSA certificate
// (RFC 8422 Section 5.3), so a client without P-384 cannot connect to a server with a P-384 one
struct CertificateCase {
	const Peer &client;
	bool failsOn12; // whether (D)TLS 1.2 fails against a server with a P-384 certificate
};

const CertificateCase CertificateCases[] = {
    {ChromePqc, false},
    {Chrome, false},
    {Libdatachannel, false},
    {LibdatachannelP256, true},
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

void runCase(const Case &c, const Protocol &protocol, const Credentials &credentials) {
	const string label =
	    string(protocol.name) + ", client " + c.client.name + ", server " + c.server.name;

	Endpoint client, server;
	setupEndpoint(client, c.client, true, protocol, credentials);
	setupEndpoint(server, c.server, false, protocol, credentials);
	if (!handshake(client, server))
		throw runtime_error(label + ": handshake did not complete");

	if (SSL_version(client.ssl) != protocol.version)
		throw runtime_error(label + ": negotiated " + SSL_get_version(client.ssl));

	const char *name = SSL_get0_group_name(client.ssl);
	const string group = name ? name : "none";
	const char *expectedGroup = protocol.is13 ? c.group13 : c.group12;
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
	setupEndpoint(client, c.client, true, protocol, clientCredentials);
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
	     {&ChromePqc, &Chrome, &Libdatachannel, &LibdatachannelP256, &P256First}) {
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
				run([&] { runCase(c, protocol, p256); });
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
