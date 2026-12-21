/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * RTCP parsing of variable-length packets: SDES chunks are counted against the source count of
 * the header, an oversized SDES packet is rejected in linear time, and sender and receiver
 * reports only return report blocks that lie inside the packet. The last test sends such an SDES
 * packet to a peer connection with two tracks and checks that media keeps flowing.
 */

#include "rtc/rtc.hpp"
#include "rtc/rtp.hpp"

#include "test.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

using namespace rtc;
using namespace std;
using namespace chrono_literals;

namespace {

// An SDES packet of `count` chunks, each with one CNAME item of `textLength` bytes, whose header
// claims `sourceCount` sources. The chunks have the SSRCs firstSsrc, firstSsrc + 1, and so on.
binary makeSdes(unsigned int count, uint8_t sourceCount, uint8_t textLength = 0,
                SSRC firstSsrc = 1000) {
	vector<vector<uint8_t>> lengths(count, textLength > 0 ? vector<uint8_t>{textLength}
	                                                      : vector<uint8_t>{});
	binary packet(RtcpSdes::Size(lengths), byte{0});
	auto sdes = reinterpret_cast<RtcpSdes *>(packet.data());
	size_t offset = sizeof(RtcpHeader);
	for (unsigned int i = 0; i < count; ++i) {
		auto chunk = reinterpret_cast<RtcpSdesChunk *>(packet.data() + offset);
		chunk->setSSRC(firstSsrc + i);
		if (textLength > 0) {
			auto item = chunk->getItem(0);
			item->type = 1; // CNAME
			item->setText(string(textLength, 'x'));
		}
		offset += RtcpSdesChunk::Size(lengths[i]);
	}
	sdes->header.prepareHeader(202, sourceCount, uint16_t(packet.size() / 4 - 1));
	return packet;
}

// A sender or receiver report of `length` bytes claiming `reportCount` report blocks
template <class Report> binary makeReport(uint8_t payloadType, size_t length, uint8_t reportCount) {
	binary packet(max(length, sizeof(Report)), byte{0});
	auto report = reinterpret_cast<Report *>(packet.data());
	report->header.prepareHeader(payloadType, reportCount, uint16_t(length / 4 - 1));
	return packet;
}

} // namespace

TestResult test_rtcp_sdes_chunk_count() {
	for (unsigned int count : {0u, 1u, 2u, 31u}) {
		for (uint8_t textLength : {uint8_t(0), uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(17)}) {
			auto packet = makeSdes(count, uint8_t(count), textLength);
			auto sdes = reinterpret_cast<const RtcpSdes *>(packet.data());
			string what =
			    to_string(count) + " chunks with " + to_string(textLength) + " bytes of text";
			if (!sdes->isValid())
				return TestResult(false, "SDES with " + what + " is invalid");
			if (sdes->chunksCount() != count)
				return TestResult(false, "SDES with " + what + " counts " +
				                             to_string(sdes->chunksCount()) + " chunks");
			for (unsigned int i = 0; i < count; ++i)
				if (sdes->getChunk(int(i))->ssrc() != 1000 + i)
					return TestResult(false, "SDES with " + what + ": wrong SSRC in chunk " +
					                             to_string(i));
		}
	}

	// The source count must match the chunks in the packet (RFC 3550 6.5)
	auto more = makeSdes(3, 2);
	if (reinterpret_cast<const RtcpSdes *>(more.data())->isValid())
		return TestResult(false, "SDES with more chunks than its source count is valid");
	auto fewer = makeSdes(2, 3);
	if (reinterpret_cast<const RtcpSdes *>(fewer.data())->isValid())
		return TestResult(false, "SDES with fewer chunks than its source count is valid");
	if (reinterpret_cast<const RtcpSdes *>(fewer.data())->chunksCount() != 0)
		return TestResult(false, "invalid SDES has a chunk count");

	return TestResult(true);
}

TestResult test_rtcp_sdes_oversized() {
	// 8000 chunks of 8 bytes in one 64 KB packet, far more than the 31 the source count allows.
	// The parsing runs in a thread, so a slow implementation fails the test instead of hanging it.
	auto packet = make_shared<binary>(makeSdes(8000, 31));
	auto result = make_shared<promise<pair<bool, unsigned int>>>();
	auto future = result->get_future();
	auto start = chrono::steady_clock::now();
	thread([packet, result]() {
		auto sdes = reinterpret_cast<const RtcpSdes *>(packet->data());
		bool valid = sdes->isValid();
		result->set_value({valid, sdes->chunksCount()});
	}).detach();

	if (future.wait_for(100ms) != future_status::ready)
		return TestResult(false, "parsing a 64 KB SDES packet took more than 100 ms");
	auto [valid, count] = future.get();
	auto elapsed = chrono::duration<double, milli>(chrono::steady_clock::now() - start).count();
	cout << "Parsing a 64 KB SDES packet of 8000 chunks took " << elapsed << " ms" << endl;
	if (valid || count != 0)
		return TestResult(false, "SDES with 8000 chunks and a source count of 31 is valid");

	return TestResult(true);
}

TestResult test_rtcp_report_block_bounds() {
	const size_t srBlocks = offsetof(RtcpSr, _reportBlocks); // 28
	const size_t rrBlocks = offsetof(RtcpRr, _reportBlocks); // 8
	const size_t block = sizeof(RtcpReportBlock);            // 24

	struct Case {
		const char *name;
		binary packet;
		bool sender;
		int blocks; // report blocks that fit
	};
	const Case cases[] = {
	    {"SR without blocks", makeReport<RtcpSr>(200, srBlocks, 1), true, 0},
	    {"SR 4 bytes short of one block", makeReport<RtcpSr>(200, srBlocks + block - 4, 1), true,
		 0},
	    {"SR with one block", makeReport<RtcpSr>(200, srBlocks + block, 1), true, 1},
	    {"SR with two blocks", makeReport<RtcpSr>(200, srBlocks + 2 * block, 2), true, 2},
	    {"SR shorter than its sender info", makeReport<RtcpSr>(200, 8, 1), true, 0},
	    {"RR without blocks", makeReport<RtcpRr>(201, rrBlocks, 1), false, 0},
	    {"RR 4 bytes short of one block", makeReport<RtcpRr>(201, rrBlocks + block - 4, 1), false,
		 0},
	    {"RR with one block", makeReport<RtcpRr>(201, rrBlocks + block, 1), false, 1},
	    {"RR with two blocks", makeReport<RtcpRr>(201, rrBlocks + 2 * block, 2), false, 2},
	};
	for (const auto &c : cases) {
		for (int i = 0; i < 3; ++i) {
			const RtcpReportBlock *found =
			    c.sender ? reinterpret_cast<const RtcpSr *>(c.packet.data())->getReportBlock(i)
				         : reinterpret_cast<const RtcpRr *>(c.packet.data())->getReportBlock(i);
			if ((found != nullptr) != (i < c.blocks))
				return TestResult(false, string(c.name) + ": report block " + to_string(i) +
				                             (found ? " is returned" : " is missing"));
			auto header = reinterpret_cast<const RtcpHeader *>(c.packet.data());
			if (found && reinterpret_cast<const byte *>(found + 1) >
			                 c.packet.data() + header->lengthInBytes())
				return TestResult(false, string(c.name) + ": report block " + to_string(i) +
				                             " ends after the packet");
		}
	}

	return TestResult(true);
}

TestResult test_rtcp_sdes_media() {
	// The receiver has two tracks, so its peer connection parses incoming RTCP to find the tracks
	// it belongs to. One SDES packet with 497 chunks of a 1-byte CNAME each, the most that fit in a
	// 4 KB datagram, is sent while RTP flows on the first track: the RTP must keep arriving.
	Configuration config;
	config.bindAddress = "127.0.0.1";
	PeerConnection pc1(config), pc2(config);
	pc1.onLocalDescription([&pc2](Description sdp) { pc2.setRemoteDescription(string(sdp)); });
	pc1.onLocalCandidate([&pc2](Candidate cand) { pc2.addRemoteCandidate(string(cand)); });
	pc2.onLocalDescription([&pc1](Description sdp) { pc1.setRemoteDescription(string(sdp)); });
	pc2.onLocalCandidate([&pc1](Candidate cand) { pc1.addRemoteCandidate(string(cand)); });

	atomic<int> received = 0;
	atomic<int> sdesReceived = 0;
	vector<shared_ptr<Track>> remote;
	mutex remoteMutex;
	pc2.onTrack([&](shared_ptr<Track> track) {
		track->onMessage(
		    [&](binary message) {
			    // RTP only: byte 1 of RTCP is its packet type, 200 to 206
			    if (message.size() >= 12 &&
				    (uint8_t(message[1]) < 200 || uint8_t(message[1]) > 206))
				    ++received;
			    else if (message.size() >= 4 && uint8_t(message[1]) == 202)
				    ++sdesReceived;
		    },
		    nullptr);
		lock_guard lock(remoteMutex);
		remote.push_back(track);
	});

	Description::Video first("video1", Description::Direction::SendOnly);
	first.addH264Codec(96);
	first.addSSRC(1, "first");
	auto t1 = pc1.addTrack(first);
	Description::Video second("video2", Description::Direction::SendOnly);
	second.addH264Codec(96);
	second.addSSRC(2, "second");
	auto t2 = pc1.addTrack(second);
	pc1.setLocalDescription();

	int attempts = 10;
	while ((!t1->isOpen() || !t2->isOpen() || received == 0) && attempts--) {
		if (t1->isOpen()) {
			binary rtp(20, byte{0});
			auto header = reinterpret_cast<RtpHeader *>(rtp.data());
			header->preparePacket();
			header->setPayloadType(96);
			header->setSsrc(1);
			t1->send(rtp);
		}
		this_thread::sleep_for(1s);
	}
	if (!t1->isOpen() || received == 0) {
		pc1.close();
		pc2.close();
		return TestResult(false, "track did not open or receive RTP");
	}

	atomic<bool> sending = true;
	thread rtpSender([&]() {
		uint16_t seq = 0;
		while (sending) {
			binary rtp(20, byte{0});
			auto header = reinterpret_cast<RtpHeader *>(rtp.data());
			header->preparePacket();
			header->setPayloadType(96);
			header->setSsrc(1);
			header->setSeqNumber(seq++);
			try {
				t1->send(rtp);
			} catch (...) {
			}
			this_thread::sleep_for(10ms);
		}
	});

	this_thread::sleep_for(500ms);
	// The first chunk has the SSRC of the first track, so the packet is forwarded to it once parsed
	auto sdes = makeSdes(497, 31, 1, 1);
	t1->send(sdes);
	int before = received;
	this_thread::sleep_for(3s);
	int after = received;

	sending = false;
	rtpSender.join();
	pc1.close();
	pc2.close();
	this_thread::sleep_for(1s);

	cout << "RTP packets received in the 3 s after the SDES packet: " << (after - before)
	     << ", SDES packets forwarded to the track: " << sdesReceived << endl;
	if (after - before < 100)
		return TestResult(false, "RTP stalled after an oversized SDES packet: " +
		                             to_string(after - before) + " packets in 3 s");

	return TestResult(true);
}
