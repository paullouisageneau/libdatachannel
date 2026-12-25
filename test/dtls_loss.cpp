/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * DTLS handshake under packet loss: the two peer connections reach each other only through a
 * local UDP relay, which drops every other DTLS packet in both directions until a few have been
 * lost. The handshake must recover through retransmissions, for a DataChannel (DTLS) and for a
 * media track (DTLS-SRTP). A third test holds every DTLS packet back for a while: a transport
 * waiting for its peer's first flight must not use CPU in the meantime. The relay uses POSIX
 * sockets, so these tests do not run on Windows.
 */

#include "rtc/rtc.hpp"

#include "test.hpp"

#if !defined(_WIN32)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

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

int bindLoopback() {
	int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
	return fd;
}

uint16_t localPort(int fd) {
	sockaddr_in addr = {};
	socklen_t len = sizeof(addr);
	::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len);
	return ntohs(addr.sin_port);
}

// Forwards UDP between two peers that only know the relay's addresses: what arrives on frontA
// (from B) goes to A from frontB, and what arrives on frontB (from A) goes to B from frontA.
// Drops every other DTLS packet (first byte 20 to 63, RFC 7983) in each direction until
// DropsPerDirection have been dropped, or every DTLS packet while held.
class LossyRelay {
public:
	static const int DropsPerDirection = 4;

	LossyRelay() : mFrontA(bindLoopback()), mFrontB(bindLoopback()) {
		mThread = thread([this]() { run(); });
	}

	~LossyRelay() {
		mRunning = false;
		mThread.join();
		::close(mFrontA);
		::close(mFrontB);
	}

	uint16_t portForB() const { return localPort(mFrontA); } // A as B sees it
	uint16_t portForA() const { return localPort(mFrontB); } // B as A sees it
	void setPortA(uint16_t port) { mPortA = port; }
	void setPortB(uint16_t port) { mPortB = port; }
	int dropped() const { return mDropped[0] + mDropped[1]; }
	void hold(bool held) { mHeld = held; }
	bool heldBack() const { return mHeldBack; }

private:
	void run() {
		while (mRunning) {
			pollfd pfds[2] = {{mFrontA, POLLIN, 0}, {mFrontB, POLLIN, 0}};
			if (::poll(pfds, 2, 50) <= 0)
				continue;
			for (int i = 0; i < 2; ++i) {
				if (!(pfds[i].revents & POLLIN))
					continue;
				char buffer[65536];
				ssize_t len = ::recv(pfds[i].fd, buffer, sizeof(buffer), 0);
				uint16_t to = i == 0 ? mPortA.load() : mPortB.load();
				if (len <= 0 || to == 0)
					continue;
				uint8_t first = uint8_t(buffer[0]);
				if (first >= 20 && first <= 63 && mHeld) {
					mHeldBack = true;
					continue;
				}
				if (first >= 20 && first <= 63 && mDropped[i] < DropsPerDirection &&
				    mDtlsSeen[i]++ % 2 == 0) {
					++mDropped[i];
					continue;
				}
				sockaddr_in addr = {};
				addr.sin_family = AF_INET;
				addr.sin_port = htons(to);
				addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
				::sendto(i == 0 ? mFrontB : mFrontA, buffer, size_t(len), 0,
				         reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
			}
		}
	}

	int mFrontA, mFrontB;
	atomic<uint16_t> mPortA = 0, mPortB = 0;
	atomic<int> mDropped[2] = {0, 0};
	int mDtlsSeen[2] = {0, 0};
	atomic<bool> mHeld = false, mHeldBack = false;
	atomic<bool> mRunning = true;
	thread mThread;
};

// Candidate fields: foundation component transport priority address port "typ" type
optional<uint16_t> loopbackPort(const string &candidate) {
	istringstream fields(candidate);
	string foundation, component, transport, priority, address, port;
	fields >> foundation >> component >> transport >> priority >> address >> port;
	if (transport != "UDP" && transport != "udp")
		return nullopt;
	if (address != "127.0.0.1")
		return nullopt;
	return uint16_t(stoi(port));
}

string relayedCandidate(const string &candidate, uint16_t port) {
	istringstream fields(candidate);
	string foundation, component, transport, priority, address, oldPort, rest;
	fields >> foundation >> component >> transport >> priority >> address >> oldPort;
	getline(fields, rest);
	return foundation + " " + component + " " + transport + " " + priority + " 127.0.0.1 " +
	       to_string(port) + rest;
}

string withoutCandidates(const string &sdp) {
	istringstream lines(sdp);
	string line, result;
	while (getline(lines, line))
		if (line.rfind("a=candidate", 0) != 0 && line.rfind("a=end-of-candidates", 0) != 0)
			result += line + "\n";
	return result;
}

// Connects a and b through the relay: descriptions without candidates, and only loopback UDP
// candidates, rewritten to the relay's ports
void connectThroughRelay(PeerConnection &a, PeerConnection &b, LossyRelay &relay) {
	a.onLocalDescription([&b](Description description) {
		b.setRemoteDescription(
		    Description(withoutCandidates(string(description)), description.type()));
	});
	b.onLocalDescription([&a](Description description) {
		a.setRemoteDescription(
		    Description(withoutCandidates(string(description)), description.type()));
	});
	a.onLocalCandidate([&b, &relay](Candidate candidate) {
		if (auto port = loopbackPort(candidate.candidate())) {
			relay.setPortA(*port);
			b.addRemoteCandidate(Candidate(
			    relayedCandidate(candidate.candidate(), relay.portForB()), candidate.mid()));
		}
	});
	b.onLocalCandidate([&a, &relay](Candidate candidate) {
		if (auto port = loopbackPort(candidate.candidate())) {
			relay.setPortB(*port);
			a.addRemoteCandidate(Candidate(
			    relayedCandidate(candidate.candidate(), relay.portForA()), candidate.mid()));
		}
	});
}

double cpuSeconds() {
	rusage usage = {};
	::getrusage(RUSAGE_SELF, &usage);
	return double(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) +
	       double(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
}

Configuration loopbackConfiguration() {
	Configuration config;
	config.bindAddress = "127.0.0.1";
	return config;
}

} // namespace

TestResult test_dtls_handshake_loss() {
	LossyRelay relay;
	PeerConnection a(loopbackConfiguration()), b(loopbackConfiguration());
	connectThroughRelay(a, b, relay);

	atomic<bool> received = false;
	shared_ptr<DataChannel> remote;
	b.onDataChannel([&](shared_ptr<DataChannel> dc) {
		remote = dc;
		dc->onMessage([&](message_variant message) {
			if (holds_alternative<string>(message) && get<string>(message) == "after loss")
				received = true;
		});
	});
	auto dc = a.createDataChannel("loss");
	dc->onOpen([dc]() { dc->send("after loss"); });

	// Retransmissions start after 1 s and double: 4 drops per direction need about 15 s
	bool ok = waitFor([&]() { return received.load(); }, 30s);
	a.close();
	b.close();
	if (relay.dropped() == 0)
		return TestResult(false, "relay did not drop any DTLS packet");
	if (!ok)
		return TestResult(false, "DataChannel did not open after DTLS packets were lost");

	return TestResult(true);
}

TestResult test_dtls_handshake_idle() {
	LossyRelay relay;
	relay.hold(true);
	PeerConnection a(loopbackConfiguration()), b(loopbackConfiguration());
	connectThroughRelay(a, b, relay);

	atomic<bool> received = false;
	shared_ptr<DataChannel> remote;
	b.onDataChannel([&](shared_ptr<DataChannel> dc) {
		remote = dc;
		dc->onMessage([&](message_variant) { received = true; });
	});
	auto dc = a.createDataChannel("idle");
	dc->onOpen([dc]() { dc->send("after waiting"); });

	// Once DTLS has started, both sides wait: the server for the client's first flight, the
	// client for the 1 s retransmission timer
	if (!waitFor([&]() { return relay.heldBack(); }, 10s)) {
		a.close();
		b.close();
		return TestResult(false, "DTLS did not start");
	}
	double before = cpuSeconds();
	this_thread::sleep_for(2s);
	double used = cpuSeconds() - before;
	relay.hold(false);

	bool ok = waitFor([&]() { return received.load(); }, 30s);
	a.close();
	b.close();
	cout << "CPU while waiting for the peer's first flight: " << used << " s in 2 s" << endl;
	if (used > 0.5)
		return TestResult(false, "DTLS transport used CPU while waiting for its peer");
	if (!ok)
		return TestResult(false, "DataChannel did not open after DTLS packets were held back");

	return TestResult(true);
}

#if RTC_ENABLE_MEDIA

TestResult test_dtls_srtp_handshake_loss() {
	LossyRelay relay;
	PeerConnection a(loopbackConfiguration()), b(loopbackConfiguration());
	connectThroughRelay(a, b, relay);

	atomic<bool> opened = false;
	shared_ptr<Track> remote;
	b.onTrack([&](shared_ptr<Track> track) {
		remote = track;
		track->onOpen([&]() { opened = true; });
	});
	Description::Video video("video", Description::Direction::SendOnly);
	video.addVP8Codec(96);
	video.addSSRC(42, "video");
	auto track = a.addTrack(video);
	a.setLocalDescription();

	bool ok = waitFor([&]() { return opened.load() && track->isOpen(); }, 30s);
	a.close();
	b.close();
	if (relay.dropped() == 0)
		return TestResult(false, "relay did not drop any DTLS packet");
	if (!ok)
		return TestResult(false, "track did not open after DTLS-SRTP packets were lost");

	return TestResult(true);
}

#endif

#endif
