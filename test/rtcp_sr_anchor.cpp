/**
 * Copyright (c) 2026 André Valentin
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "rtc/rtc.hpp"
#include "rtc/rtp.hpp"
#include "test.hpp"

#include <chrono>
#include <memory>
#include <vector>

#if RTC_ENABLE_MEDIA

using namespace rtc;
using namespace std;
using namespace chrono_literals;

// Send an RTP packet with the given timestamp through the reporter and return the RTP
// timestamps of the sender reports it emitted
static vector<uint32_t> send_packet(RtcpSrReporter &reporter, SSRC ssrc, uint32_t timestamp) {
	auto message = make_message(sizeof(RtpHeader) + 4);
	auto *rtp = reinterpret_cast<RtpHeader *>(message->data());
	rtp->preparePacket();
	rtp->setPayloadType(96);
	rtp->setSeqNumber(1);
	rtp->setTimestamp(timestamp);
	rtp->setSsrc(ssrc);

	vector<uint32_t> reports;
	message_vector messages;
	messages.push_back(message);
	reporter.outgoing(messages, [&reports](message_ptr control) {
		auto *sr = reinterpret_cast<const RtcpSr *>(control->data());
		reports.push_back(sr->rtpTimestamp());
	});
	return reports;
}

TestResult test_rtcp_sr_anchor() {
	const SSRC ssrc = 1234;
	const uint32_t clockRate = 90000;
	auto config = make_shared<RtpPacketizationConfig>(ssrc, "video-send", 96, clockRate);
	RtcpSrReporter reporter(config);

	// Without anchor, the report carries the timestamp of the packet
	auto reports = send_packet(reporter, ssrc, 7000);
	if (reports.size() != 1 || reports[0] != 7000)
		return TestResult(false, "Unexpected sender report without anchor");

	// The report timestamp follows the anchor, whatever the packet timestamp is
	reporter.setAnchor(5000, chrono::steady_clock::now() - 2s, clockRate);
	reports = send_packet(reporter, ssrc, 1);
	if (reports.size() != 1)
		return TestResult(false, "Setting the anchor did not trigger a sender report");

	const uint32_t expected = 5000 + 2 * clockRate;
	if (reports[0] < expected || reports[0] > expected + clockRate / 10)
		return TestResult(false, "Sender report timestamp does not match the anchor");

	// Reports are then sent once per second as usual
	reports = send_packet(reporter, ssrc, 2);
	if (!reports.empty())
		return TestResult(false, "Unexpected additional sender report");

	return TestResult(true);
}

#endif
