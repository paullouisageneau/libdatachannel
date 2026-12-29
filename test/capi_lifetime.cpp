/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * C API object handling:
 *  - the media interceptor must deliver exactly what its callback returns: the original
 *    packet, nothing, or a replacement created with rtcCreateOpaqueMessage();
 *  - rtcCleanup() must destroy objects that still have callbacks set, and those callbacks must
 *    still receive their user pointer.
 */

#include <rtc/rtc.h>
#include <rtc/rtc.hpp> // MSVC: use the vector<byte> exported by the library

#include "test.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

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

// Runs a call that may deadlock on another thread, so a regression fails instead of hanging
template <class Function> bool returnsWithin(Function function, chrono::milliseconds timeout) {
	auto done = make_shared<promise<void>>();
	auto result = done->get_future();
	thread([function, done]() {
		function();
		done->set_value();
	}).detach();
	return result.wait_for(timeout) == future_status::ready;
}

#if RTC_ENABLE_MEDIA

const uint8_t PayloadType = 96;
const uint32_t FirstSsrc = 42;
const int PacketCount = 40;
const byte Replaced = byte(0xEE);

// Interceptor rule by sequence number: n % 4 == 1 is dropped, n % 4 == 3 is replaced by a copy
// whose last byte is Replaced, every other packet is forwarded as it is
bool isRtp(const char *message, int size) {
	return size >= 12 && (uint8_t(message[0]) >> 6) == 2 &&
	       (uint8_t(message[1]) & 0x7F) == PayloadType;
}

uint16_t sequence(const char *message) {
	return uint16_t(uint8_t(message[2]) << 8 | uint8_t(message[3]));
}

uint32_t ssrc(const char *message) {
	return uint32_t(uint8_t(message[8])) << 24 | uint32_t(uint8_t(message[9])) << 16 |
	       uint32_t(uint8_t(message[10])) << 8 | uint32_t(uint8_t(message[11]));
}

void *RTC_API intercept(int, const char *message, int size, void *) {
	if (!isRtp(message, size))
		return const_cast<char *>(message);

	switch (sequence(message) % 4) {
	case 1:
		return nullptr;
	case 3: {
		vector<char> copy(message, message + size);
		copy.back() = char(Replaced);
		return rtcCreateOpaqueMessage(copy.data(), int(copy.size()));
	}
	default:
		return const_cast<char *>(message);
	}
}

struct Peer {
	int pc = 0;
	Peer *remote = nullptr;
	atomic<int> tracks = 0;
	mutex receivedMutex;
	map<pair<uint32_t, uint16_t>, vector<byte>> received; // by SSRC and sequence number
};

void RTC_API onDescription(int, const char *sdp, const char *type, void *ptr) {
	auto peer = static_cast<Peer *>(ptr);
	rtcSetRemoteDescription(peer->remote->pc, sdp, type);
}

void RTC_API onCandidate(int, const char *cand, const char *mid, void *ptr) {
	auto peer = static_cast<Peer *>(ptr);
	rtcAddRemoteCandidate(peer->remote->pc, cand, mid);
}

void RTC_API onTrackMessage(int, const char *message, int size, void *ptr) {
	auto peer = static_cast<Peer *>(ptr);
	if (size > 0 && isRtp(message, size)) {
		lock_guard lock(peer->receivedMutex);
		auto data = reinterpret_cast<const byte *>(message);
		peer->received[{ssrc(message), sequence(message)}] = vector<byte>(data, data + size);
	}
}

void RTC_API onTrack(int, int tr, void *ptr) {
	auto peer = static_cast<Peer *>(ptr);
	rtcSetUserPointer(tr, peer);
	rtcSetMessageCallback(tr, onTrackMessage);
	++peer->tracks;
}

vector<char> rtpPacket(uint16_t seq, uint32_t ssrc) {
	vector<char> packet(12 + 20, char(seq & 0xFF));
	packet[0] = char(0x80);
	packet[1] = char(PayloadType);
	packet[2] = char(seq >> 8);
	packet[3] = char(seq & 0xFF);
	uint32_t timestamp = seq * 3000u;
	for (int i = 0; i < 4; ++i) {
		packet[4 + i] = char(timestamp >> (24 - 8 * i));
		packet[8 + i] = char(ssrc >> (24 - 8 * i));
	}
	return packet;
}

#endif

struct CleanupState {
	atomic<int> peerConnectionClosed = 0;
	atomic<int> channelClosed = 0;
};

void RTC_API onCleanupState(int, rtcState state, void *ptr) {
	auto cleanup = static_cast<CleanupState *>(ptr);
	if (cleanup && state == RTC_CLOSED)
		++cleanup->peerConnectionClosed;
}

void RTC_API onCleanupClosed(int, void *ptr) {
	if (auto cleanup = static_cast<CleanupState *>(ptr))
		++cleanup->channelClosed;
}

} // namespace

#if RTC_ENABLE_MEDIA

// With one track, every packet goes to it; with several, the peer connection dispatches by SSRC
TestResult test_capi_media_interceptor(int trackCount) {
	Peer sender, receiver;
	sender.remote = &receiver;
	receiver.remote = &sender;

	rtcConfiguration config = {};
	sender.pc = rtcCreatePeerConnection(&config);
	receiver.pc = rtcCreatePeerConnection(&config);
	for (Peer *peer : {&sender, &receiver}) {
		rtcSetUserPointer(peer->pc, peer);
		rtcSetLocalDescriptionCallback(peer->pc, onDescription);
		rtcSetLocalCandidateCallback(peer->pc, onCandidate);
	}
	rtcSetTrackCallback(receiver.pc, onTrack);
	rtcSetMediaInterceptorCallback(receiver.pc, intercept);

	vector<int> tracks;
	for (int i = 0; i < trackCount; ++i) {
		string mid = "video" + to_string(i);
		rtcTrackInit init = {};
		init.direction = RTC_DIRECTION_SENDONLY;
		init.codec = RTC_CODEC_VP8;
		init.payloadType = PayloadType;
		init.ssrc = FirstSsrc + i;
		init.mid = mid.c_str();
		tracks.push_back(rtcAddTrackEx(sender.pc, &init));
	}
	rtcSetLocalDescription(sender.pc, "offer");

	string failure;
	auto opened = [&]() {
		for (int track : tracks)
			if (!rtcIsOpen(track))
				return false;
		return receiver.tracks == trackCount;
	};
	if (!waitFor(opened, 10s)) {
		failure = "tracks did not open";
	} else {
		for (uint16_t seq = 0; seq < PacketCount; ++seq) {
			for (int i = 0; i < trackCount; ++i) {
				auto packet = rtpPacket(seq, FirstSsrc + i);
				rtcSendMessage(tracks[i], packet.data(), int(packet.size()));
			}
			this_thread::sleep_for(5ms);
		}

		// Every packet that the interceptor lets through must arrive
		const size_t expected = (PacketCount - PacketCount / 4) * trackCount;
		waitFor(
		    [&]() {
			    lock_guard lock(receiver.receivedMutex);
			    return receiver.received.size() >= expected;
		    },
		    5s);
		this_thread::sleep_for(200ms); // let a wrongly forwarded packet arrive too

		lock_guard lock(receiver.receivedMutex);
		for (int i = 0; i < trackCount * PacketCount && failure.empty(); ++i) {
			uint16_t seq = uint16_t(i % PacketCount);
			auto sent = rtpPacket(seq, FirstSsrc + i / PacketCount);
			auto it = receiver.received.find({FirstSsrc + i / PacketCount, seq});
			if (seq % 4 == 1) {
				if (it != receiver.received.end())
					failure =
					    "packet " + to_string(seq) + " was dropped by the interceptor but arrived";
			} else if (it == receiver.received.end()) {
				failure = "packet " + to_string(seq) +
				          " was let through by the interceptor but did not arrive";
			} else if (seq % 4 == 3 ? it->second.back() != Replaced
			                        : memcmp(it->second.data(), sent.data(), sent.size()) != 0) {
				failure =
				    "packet " + to_string(seq) + " does not match what the interceptor returned";
			}
		}
	}

	rtcDeletePeerConnection(sender.pc);
	rtcDeletePeerConnection(receiver.pc);
	return failure.empty() ? TestResult(true) : TestResult(false, failure);
}

TestResult test_capi_media_interceptor_one_track() { return test_capi_media_interceptor(1); }

TestResult test_capi_media_interceptor_two_tracks() { return test_capi_media_interceptor(2); }

#endif

TestResult test_capi_cleanup_live_callbacks() {
	// Objects with callbacks set, left alive for rtcCleanup() to destroy. The state is static
	// because a deadlocked cleanup may still fire callbacks after the test has returned.
	static CleanupState cleanupState;
	auto state = &cleanupState;
	rtcConfiguration config = {};
	int pc = rtcCreatePeerConnection(&config);
	rtcSetUserPointer(pc, state);
	rtcSetStateChangeCallback(pc, onCleanupState);
	int dc = rtcCreateDataChannel(pc, "cleanup");
	rtcSetUserPointer(dc, state);
	rtcSetClosedCallback(dc, onCleanupClosed);
	rtcSetLocalDescription(pc, "offer");

#if RTC_ENABLE_WEBSOCKET
	rtcWsServerConfiguration serverConfig = {};
	serverConfig.bindAddress = "127.0.0.1";
	int server = rtcCreateWebSocketServer(&serverConfig, nullptr);
	string url = "ws://127.0.0.1:" + to_string(rtcGetWebSocketServerPort(server)) + "/";
	int ws = rtcCreateWebSocket(url.c_str());
	rtcSetUserPointer(ws, state);
	rtcSetClosedCallback(ws, onCleanupClosed);
	waitFor([&]() { return rtcIsOpen(ws); }, 5s);
#endif

	if (!returnsWithin([]() { rtcCleanup(); }, 20s))
		return TestResult(false, "rtcCleanup() deadlocked with live objects that have callbacks");

	if (state->peerConnectionClosed == 0)
		return TestResult(false,
		                  "state callback did not receive the closed state with its user pointer");

	return TestResult(true);
}
