/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * A channel the application does not read fills its receive queue, and the thread delivering
 * messages then waits for room. Closing the channel must release that thread, otherwise every
 * other channel served by it stalls for good. A WebSocket must still receive after it has been
 * closed and opened again.
 *
 * The close tests fill one channel beyond the queue limit without reading it, closes it, and checks
 * that a second channel served by the same thread still receives messages. The blocking calls run
 * with a deadline and the full channel is drained on failure, so a regression fails instead of
 * hanging the test run.
 */

#include "rtc/rtc.hpp"
#include "test.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <thread>

using namespace rtc;
using namespace std;

namespace {

const size_t QueueLimit = 1024;              // RECV_QUEUE_LIMIT
const size_t MessageCount = QueueLimit + 76; // enough to block the delivering thread

template <class Predicate> bool waitFor(Predicate predicate, chrono::milliseconds timeout) {
	auto deadline = chrono::steady_clock::now() + timeout;
	while (!predicate()) {
		if (chrono::steady_clock::now() > deadline)
			return false;
		this_thread::sleep_for(10ms);
	}
	return true;
}

// Closes the channel on another thread, so a close() that blocks cannot hang the test
template <class Channel>
bool closeWithin(shared_ptr<Channel> channel, chrono::milliseconds timeout) {
	auto closed = make_shared<promise<void>>();
	auto result = closed->get_future();
	thread([channel, closed]() {
		channel->close();
		closed->set_value();
	}).detach(); // a std::async future would wait for a blocked close() when destroyed
	return result.wait_for(timeout) == future_status::ready;
}

// Reads every queued message, which releases a blocked delivering thread
template <class Channel> size_t drain(Channel &channel) {
	size_t count = 0;
	auto deadline = chrono::steady_clock::now() + 5s;
	while (chrono::steady_clock::now() < deadline) {
		if (channel.receive())
			++count;
		else
			this_thread::sleep_for(10ms);
		if (channel.availableAmount() == 0 && count >= MessageCount)
			break;
	}
	return count;
}

} // namespace

TestResult test_datachannel_receive_queue_close() {
	InitLogger(LogLevel::Info);

	Configuration config;
	config.disableAutoNegotiation = true;
	PeerConnection pc1(config);
	PeerConnection pc2(config);

	pc1.onLocalDescription([&pc2](Description sdp) {
		pc2.setRemoteDescription(string(sdp));
		pc2.setLocalDescription();
	});
	pc1.onLocalCandidate(
	    [&pc2](Candidate candidate) { pc2.addRemoteCandidate(string(candidate)); });
	pc2.onLocalDescription([&pc1](Description sdp) { pc1.setRemoteDescription(string(sdp)); });
	pc2.onLocalCandidate(
	    [&pc1](Candidate candidate) { pc1.addRemoteCandidate(string(candidate)); });

	// Two channels of one peer connection: both are served by its SCTP receive thread
	DataChannelInit initFull;
	initFull.negotiated = true;
	initFull.id = 1;
	DataChannelInit initOther;
	initOther.negotiated = true;
	initOther.id = 2;
	auto full1 = pc1.createDataChannel("full", initFull);
	auto full2 = pc2.createDataChannel("full", initFull);
	auto other1 = pc1.createDataChannel("other", initOther);
	auto other2 = pc2.createDataChannel("other", initOther);

	atomic<bool> otherReceived = false;
	other2->onMessage([&otherReceived](message_variant) { otherReceived = true; });

	pc1.setLocalDescription();

	if (!waitFor(
	        [&]() {
		        return full1->isOpen() && full2->isOpen() && other1->isOpen() && other2->isOpen();
	        },
	        10s))
		return TestResult(false, "DataChannels did not open");

	// full2 has no message callback and is never read, so its receive queue fills up
	for (size_t i = 0; i < MessageCount; ++i)
		full1->send("x");

	if (!waitFor([&]() { return full2->availableAmount() >= QueueLimit; }, 10s))
		return TestResult(false, "Receive queue did not fill up");

	other1->send("ping");

	string failure;
	if (!closeWithin(full2, 5s))
		failure = "close() blocked on a full receive queue";
	else if (!waitFor([&]() { return otherReceived.load(); }, 5s))
		failure = "receive thread still blocked after close(): other channel stalled";
	else if (!full2->receive())
		failure = "messages queued before close() are lost";

	if (!failure.empty()) {
		// Release the blocked receive thread so the peer connections can close
		drain(*full2);
		pc1.close();
		pc2.close();
		return TestResult(false, failure);
	}

	pc1.close();
	pc2.close();
	return TestResult(true);
}

#if RTC_ENABLE_WEBSOCKET

TestResult test_websocket_receive_queue_close() {
	InitLogger(LogLevel::Info);

	WebSocketServer::Configuration serverConfig;
	serverConfig.port = 48081;
	serverConfig.bindAddress = "127.0.0.1";
	WebSocketServer server(std::move(serverConfig));

	// Two server-side sockets: both are served by the shared poll thread
	mutex clientsMutex;
	vector<shared_ptr<WebSocket>> clients;
	atomic<bool> otherReceived = false;
	server.onClient([&](shared_ptr<WebSocket> incoming) {
		lock_guard lock(clientsMutex);
		if (!clients.empty()) // the second socket is read, the first one is not
			incoming->onMessage([&otherReceived](message_variant) { otherReceived = true; });
		clients.push_back(std::move(incoming));
	});

	auto connect = [](WebSocket &ws) {
		ws.open("ws://127.0.0.1:48081/");
		return waitFor([&ws]() { return ws.isOpen(); }, 5s);
	};

	WebSocket wsFull;
	if (!connect(wsFull))
		return TestResult(false, "First WebSocket did not open");
	WebSocket wsOther;
	if (!connect(wsOther))
		return TestResult(false, "Second WebSocket did not open");

	shared_ptr<WebSocket> full;
	{
		lock_guard lock(clientsMutex);
		if (clients.size() != 2)
			return TestResult(false, "Server did not accept both clients");
		full = clients[0];
	}

	for (size_t i = 0; i < MessageCount; ++i)
		wsFull.send("x");

	if (!waitFor([&]() { return full->availableAmount() >= QueueLimit; }, 10s))
		return TestResult(false, "Receive queue did not fill up");

	wsOther.send("ping");

	string failure;
	if (!closeWithin(full, 5s))
		failure = "close() blocked on a full receive queue";
	// close() still accepts messages until the peer has answered. The blocked thread cannot read
	// that answer, so the close timeout of 10s has to release it.
	else if (!waitFor([&]() { return otherReceived.load(); }, 20s))
		failure = "poll thread still blocked after close(): other WebSocket stalled";
	else if (!full->receive())
		failure = "messages queued before close() are lost";

	if (!failure.empty())
		drain(*full); // release the blocked poll thread so the sockets can close

	wsFull.close();
	wsOther.close();
	waitFor([&]() { return wsFull.isClosed() && wsOther.isClosed(); }, 5s);
	server.stop();

	return failure.empty() ? TestResult(true) : TestResult(false, failure);
}

TestResult test_websocket_reopen() {
	InitLogger(LogLevel::Info);

	WebSocketServer::Configuration serverConfig;
	serverConfig.port = 48081;
	serverConfig.bindAddress = "127.0.0.1";
	WebSocketServer server(std::move(serverConfig));

	shared_ptr<WebSocket> client;
	server.onClient([&client](shared_ptr<WebSocket> incoming) {
		client = incoming;
		incoming->onOpen([weak = weak_ptr<WebSocket>(incoming)]() {
			if (auto locked = weak.lock())
				locked->send("hello");
		});
	});

	WebSocket ws;
	atomic<int> received = 0;
	ws.onMessage([&received](message_variant) { ++received; });

	string failure;
	for (int i = 1; i <= 2 && failure.empty(); ++i) {
		ws.open("ws://127.0.0.1:48081/");
		if (!waitFor([&]() { return received.load() == i; }, 5s))
			failure = i == 1 ? "no message received" : "no message received after reopening";

		ws.close();
		if (!waitFor([&ws]() { return ws.isClosed(); }, 15s) && failure.empty())
			failure = "WebSocket did not close";
	}
	server.stop();

	return failure.empty() ? TestResult(true) : TestResult(false, failure);
}

#endif
