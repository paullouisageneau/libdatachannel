/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * WebSocket input a remote peer controls:
 *  - a frame with a 64-bit length that has its most significant bit set closes the connection;
 *  - HTTP headers that never end are rejected once they exceed the handshake limit, while large
 *    but complete headers still open;
 *  - the server keeps accepting connections after running out of file descriptors.
 * The raw clients use POSIX sockets, so these tests do not run on Windows.
 */

#include "rtc/rtc.hpp"

#include "test.hpp"

#if RTC_ENABLE_WEBSOCKET && !defined(_WIN32)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace rtc;
using namespace std;
using namespace chrono_literals;

namespace {

template <class Predicate> bool waitFor(Predicate predicate, chrono::milliseconds timeout) {
	auto deadline = chrono::steady_clock::now() + timeout;
	while (!predicate()) {
		if (chrono::steady_clock::now() > deadline)
			return false;
		this_thread::sleep_for(10ms);
	}
	return true;
}

int connectRaw(uint16_t port) {
	int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
		::close(fd);
		return -1;
	}
	return fd;
}

// Sends as much as the peer accepts; a peer that closed the connection is not an error here
void sendRaw(int fd, const void *data, size_t size) {
	auto cur = static_cast<const char *>(data);
	while (size > 0) {
		pollfd pfd = {fd, POLLOUT, 0};
		if (::poll(&pfd, 1, 1000) <= 0)
			return;
		ssize_t len = ::send(fd, cur, size, MSG_NOSIGNAL);
		if (len <= 0)
			return;
		cur += len;
		size -= size_t(len);
	}
}

void sendRaw(int fd, const string &data) { sendRaw(fd, data.data(), data.size()); }

// Reads until the peer closes the connection; returns what was read, or nullopt on timeout
optional<string> readUntilClosed(int fd, chrono::milliseconds timeout) {
	string received;
	auto deadline = chrono::steady_clock::now() + timeout;
	while (true) {
		auto left =
		    chrono::duration_cast<chrono::milliseconds>(deadline - chrono::steady_clock::now());
		if (left.count() <= 0)
			return nullopt;
		pollfd pfd = {fd, POLLIN, 0};
		if (::poll(&pfd, 1, int(left.count())) <= 0)
			continue;
		char buffer[4096];
		ssize_t len = ::recv(fd, buffer, sizeof(buffer), 0);
		if (len <= 0)
			return received;
		received.append(buffer, size_t(len));
	}
}

string readHttpResponse(int fd, chrono::milliseconds timeout) {
	string received;
	auto deadline = chrono::steady_clock::now() + timeout;
	while (received.find("\r\n\r\n") == string::npos) {
		auto left =
		    chrono::duration_cast<chrono::milliseconds>(deadline - chrono::steady_clock::now());
		pollfd pfd = {fd, POLLIN, 0};
		if (left.count() <= 0 || ::poll(&pfd, 1, int(left.count())) <= 0)
			break;
		char buffer[4096];
		ssize_t len = ::recv(fd, buffer, sizeof(buffer), 0);
		if (len <= 0)
			break;
		received.append(buffer, size_t(len));
	}
	return received;
}

string handshakeRequest(const string &extraHeaders = "") {
	return "GET / HTTP/1.1\r\n"
	       "Host: 127.0.0.1\r\n"
	       "Upgrade: websocket\r\n"
	       "Connection: Upgrade\r\n"
	       "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	       "Sec-WebSocket-Version: 13\r\n" +
	       extraHeaders + "\r\n";
}

unique_ptr<WebSocketServer> makeServer() {
	WebSocketServerConfiguration config;
	config.port = 0;
	config.bindAddress = "127.0.0.1";
	auto server = make_unique<WebSocketServer>(config);
	// Keep the accepted sockets alive, so only the server decides when they close
	auto clients = make_shared<vector<shared_ptr<WebSocket>>>();
	server->onClient([clients](shared_ptr<WebSocket> ws) { clients->push_back(ws); });
	return server;
}

} // namespace

TestResult test_websocket_frame_length() {
	auto server = makeServer();

	// A 64-bit length with the most significant bit set, which RFC 6455 forbids. The first
	// makes the frame end exactly at its own start when added to the header size, the second
	// is larger than any frame that can follow.
	for (uint64_t length : {uint64_t(0xFFFFFFFFFFFFFFF2), uint64_t(0x8000000000000000)}) {
		int fd = connectRaw(server->port());
		if (fd < 0)
			return TestResult(false, "raw client could not connect");

		sendRaw(fd, handshakeRequest());
		if (readHttpResponse(fd, 5s).rfind("HTTP/1.1 101", 0) != 0) {
			::close(fd);
			return TestResult(false, "handshake failed");
		}

		vector<uint8_t> frame = {0x82, 0xFF}; // binary, masked, 64-bit length follows
		for (int i = 7; i >= 0; --i)
			frame.push_back(uint8_t(length >> (8 * i)));
		frame.insert(frame.end(), {0, 0, 0, 0}); // masking key
		sendRaw(fd, frame.data(), frame.size());
		vector<uint8_t> payload(512 * 1024, 0x41);
		sendRaw(fd, payload.data(), payload.size());

		bool closed = readUntilClosed(fd, 3s).has_value();
		::close(fd);
		if (!closed)
			return TestResult(false, "connection still open after a frame with an invalid length");
	}

	return TestResult(true);
}

TestResult test_websocket_large_message() {
	// A message over 65535 bytes is sent with a 64-bit length, in both directions
	auto server = make_unique<WebSocketServer>([]() {
		WebSocketServerConfiguration config;
		config.port = 0;
		config.bindAddress = "127.0.0.1";
		return config;
	}());

	binary message(70000);
	for (size_t i = 0; i < message.size(); ++i)
		message[i] = byte(i * 7);

	shared_ptr<WebSocket> serverSide;
	atomic<bool> serverReceived = false;
	server->onClient([&](shared_ptr<WebSocket> ws) {
		serverSide = ws;
		ws->onMessage([&, weak_ws = weak_ptr<WebSocket>(ws)](variant<binary, string> received) {
			auto ws = weak_ws.lock();
			if (ws && holds_alternative<binary>(received) && get<binary>(received) == message) {
				serverReceived = true;
				ws->send(message);
			}
		});
	});

	WebSocket client;
	atomic<bool> clientReceived = false;
	client.onOpen([&]() { client.send(message); });
	client.onMessage([&](variant<binary, string> received) {
		if (holds_alternative<binary>(received) && get<binary>(received) == message)
			clientReceived = true;
	});
	client.open("ws://127.0.0.1:" + to_string(server->port()) + "/");

	bool ok = waitFor([&]() { return clientReceived.load(); }, 10s);
	client.close();
	if (!serverReceived)
		return TestResult(false, "server did not receive the 70000-byte message intact");
	if (!ok)
		return TestResult(false, "client did not receive the 70000-byte message intact");

	return TestResult(true);
}

TestResult test_websocket_handshake_limit() {
	auto server = makeServer();

	// Large but complete headers, like a request with many cookies, still open
	int fd = connectRaw(server->port());
	sendRaw(fd, handshakeRequest("Cookie: " + string(8000, 'c') + "\r\n"));
	string response = readHttpResponse(fd, 5s);
	::close(fd);
	if (response.rfind("HTTP/1.1 101", 0) != 0)
		return TestResult(false, "handshake with 8 KB of headers did not open");

	// Headers that never end are rejected once they exceed the limit
	fd = connectRaw(server->port());
	sendRaw(fd, "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n");
	for (int i = 0; i < 1024; ++i)
		sendRaw(fd, "X-Filler-" + to_string(i) + ": " + string(54, 'f') + "\r\n");
	auto received = readUntilClosed(fd, 3s);
	::close(fd);
	if (!received)
		return TestResult(false, "connection still open after 64 KB of unfinished headers");
	if (received->rfind("HTTP/1.1 431", 0) != 0)
		return TestResult(false, "unfinished headers were not answered with 431");

	return TestResult(true);
}

TestResult test_websocket_server_descriptor_exhaustion() {
	auto server = makeServer();

	// Lower the descriptor limit to the lowest free descriptor, so the server's next accept()
	// fails with EMFILE while a connection is pending
	rlimit original = {};
	getrlimit(RLIMIT_NOFILE, &original);
	int pending = ::socket(AF_INET, SOCK_STREAM, 0);
	int lowestFree = ::dup(0);
	::close(lowestFree);
	rlimit lowered = original;
	lowered.rlim_cur = rlim_t(lowestFree);
	setrlimit(RLIMIT_NOFILE, &lowered);

	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(server->port());
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	::connect(pending, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
	this_thread::sleep_for(300ms);

	setrlimit(RLIMIT_NOFILE, &original);
	::close(pending);

	// Once descriptors are available again, the server must still accept
	WebSocket client;
	atomic<bool> opened = false;
	client.onOpen([&]() { opened = true; });
	client.open("ws://127.0.0.1:" + to_string(server->port()) + "/");
	bool ok = waitFor([&]() { return opened.load(); }, 5s);
	client.close();
	if (!ok)
		return TestResult(false, "server stopped accepting after running out of descriptors");

	return TestResult(true);
}

#endif
