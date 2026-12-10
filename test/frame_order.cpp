/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * Delivery order tests for Track::onFrame() and Channel::onMessage().
 *
 * Installing a callback flushes pending messages on the caller's thread. If a
 * backlog exists while more input arrives, that flush runs next to the receive
 * thread's flush. Both threads then pop from the queue and race into the
 * callback, so delivery order must be enforced by holding a lock across
 * pop + callback.
 */

#include "rtc/rtc.hpp"
#include "rtc/rtp.hpp"
#include "test.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

using namespace rtc;
using namespace std;
using namespace std::chrono_literals;

namespace {

const uint32_t BacklogCount = 1000;
const uint32_t TotalCount = 4000;
const uint32_t Ssrc = 4242;

void connect(PeerConnection &pc1, PeerConnection &pc2) {
	pc1.onLocalDescription([&pc2](Description sdp) { pc2.setRemoteDescription(string(sdp)); });
	pc1.onLocalCandidate([&pc2](Candidate candidate) { pc2.addRemoteCandidate(string(candidate)); });
	pc2.onLocalDescription([&pc1](Description sdp) { pc1.setRemoteDescription(string(sdp)); });
	pc2.onLocalCandidate([&pc1](Candidate candidate) { pc1.addRemoteCandidate(string(candidate)); });
}

template <class T> shared_ptr<T> waitOpen(shared_ptr<T> &channel) {
	for (int i = 0; i < 100; ++i) {
		auto current = std::atomic_load(&channel);
		if (current && current->isOpen())
			return current;

		this_thread::sleep_for(100ms);
	}
	return nullptr;
}

// Sends a single-packet VP8 frame carrying the given RTP timestamp
void sendFrame(Track &track, uint32_t timestamp) {
	vector<byte> packet(sizeof(RtpHeader) + 2, byte{0});
	auto *header = reinterpret_cast<RtpHeader *>(packet.data());
	header->preparePacket();
	header->setPayloadType(96);
	header->setSeqNumber(uint16_t(timestamp));
	header->setTimestamp(timestamp);
	header->setSsrc(Ssrc);
	header->setMarker(true);
	packet[sizeof(RtpHeader)] = byte{0x10}; // payload descriptor with S bit set
	track.send(packet.data(), packet.size());
}

} // namespace

TestResult test_track_frame_order() {
	InitLogger(LogLevel::Warning);

	PeerConnection pc1, pc2;
	connect(pc1, pc2);

	shared_ptr<Track> remoteTrack;
	pc2.onTrack([&](shared_ptr<Track> track) {
		track->setMediaHandler(make_shared<VP8RtpDepacketizer>());
		std::atomic_store(&remoteTrack, track);
	});

	Description::Video media("video", Description::Direction::SendOnly);
	media.addVP8Codec(96);
	media.addSSRC(Ssrc, "video-send");
	auto localTrack = pc1.addTrack(media);
	pc1.setLocalDescription();

	auto track = waitOpen(remoteTrack);
	if (!track || !localTrack->isOpen())
		return TestResult(false, "Track is not open");

	for (uint32_t i = 1; i <= BacklogCount; ++i)
		sendFrame(*localTrack, i);

	this_thread::sleep_for(500ms); // let the backlog arrive

	// Flush the backlog from a second thread while the receive thread delivers more frames
	vector<uint32_t> order;
	std::thread installer([&] {
		track->onFrame([&](binary, FrameInfo info) { order.push_back(info.timestamp); });
	});

	for (uint32_t i = BacklogCount + 1; i <= TotalCount; ++i)
		sendFrame(*localTrack, i);

	installer.join();
	this_thread::sleep_for(1s); // let the remaining deliveries finish
	track->resetCallbacks();
	pc1.close();
	pc2.close();

	if (order.empty())
		return TestResult(false, "No frames delivered");

	if (!is_sorted(order.begin(), order.end()))
		return TestResult(false, "Frames delivered out of order");

	return TestResult(true);
}

TestResult test_datachannel_message_order() {
	InitLogger(LogLevel::Warning);

	PeerConnection pc1, pc2;
	connect(pc1, pc2);

	shared_ptr<DataChannel> remoteChannel;
	pc2.onDataChannel([&](shared_ptr<DataChannel> dc) { std::atomic_store(&remoteChannel, dc); });

	auto localChannel = pc1.createDataChannel("order");

	auto dc = waitOpen(remoteChannel);
	if (!dc || !localChannel->isOpen())
		return TestResult(false, "DataChannel is not open");

	for (uint32_t i = 1; i <= BacklogCount; ++i)
		localChannel->send(to_string(i));

	this_thread::sleep_for(500ms); // let the backlog arrive

	// Flush the backlog from a second thread while the receive thread delivers more messages
	vector<uint32_t> order;
	std::thread installer([&] {
		dc->onMessage(nullptr, [&](string message) { order.push_back(stoul(message)); });
	});

	for (uint32_t i = BacklogCount + 1; i <= TotalCount; ++i)
		localChannel->send(to_string(i));

	installer.join();
	this_thread::sleep_for(1s); // let the remaining deliveries finish
	dc->resetCallbacks();
	pc1.close();
	pc2.close();

	if (order.empty())
		return TestResult(false, "No messages delivered");

	if (!is_sorted(order.begin(), order.end()))
		return TestResult(false, "Messages delivered out of order");

	return TestResult(true);
}
