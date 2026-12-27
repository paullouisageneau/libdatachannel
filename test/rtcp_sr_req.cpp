/**
 * Copyright (c) 2026 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#if RTC_ENABLE_MEDIA

#include "test.hpp"
#include <rtc/rtc.hpp>

#include <vector>

using namespace rtc;

namespace {

message_ptr makeRtcpSrReq(SSRC senderSsrc, SSRC mediaSourceSsrc) {
	auto msg = make_message(sizeof(RtcpFbHeader), Message::Control);
	auto fb = reinterpret_cast<RtcpFbHeader *>(msg->data());
	// RFC 6051 Section 3.2: PT=205 (RTPFB), FMT=5 (RTCP-SR-REQ), length=2 (12 bytes)
	fb->header.prepareHeader(205, 5, 2);
	fb->setPacketSenderSSRC(senderSsrc);
	fb->setMediaSourceSSRC(mediaSourceSsrc);
	return msg;
}

} // namespace

TestResult test_rtcp_sr_req() {
	const SSRC localSsrc = 0x12345678;
	const SSRC otherSsrc = 0x87654321;
	const SSRC remoteSsrc = 0x11223344;

	auto rtpConfig = std::make_shared<RtpPacketizationConfig>(localSsrc, "test-cname", 96, 90000);
	RtcpSrReporter reporter(rtpConfig);

	std::vector<message_ptr> sent;
	auto send = [&](message_ptr msg) { sent.push_back(std::move(msg)); };

	// Send an outgoing RTP packet to populate counters and timestamp (and trigger initial SR)
	auto rtpMsg = make_message(sizeof(RtpHeader) + 10, Message::Binary);
	auto rtp = reinterpret_cast<RtpHeader *>(rtpMsg->data());
	rtp->preparePacket();
	rtp->setPayloadType(96);
	rtp->setSeqNumber(1);
	rtp->setTimestamp(123456);
	rtp->setSsrc(localSsrc);
	message_vector out{rtpMsg};
	reporter.outgoing(out, send);

	if (sent.size() != 1)
		return TestResult(false, "Expected 1 initial SR from outgoing()");
	sent.clear();

	// RTCP-SR-REQ for a different SSRC must be ignored
	message_vector wrongSsrc{makeRtcpSrReq(remoteSsrc, otherSsrc)};
	reporter.incoming(wrongSsrc, send);
	if (!sent.empty())
		return TestResult(false, "Expected no SR for non-matching mediaSourceSSRC");

	// RTCP-SR-REQ for localSsrc must immediately emit an SR with matching SSRC and timestamp
	message_vector matchingReq{makeRtcpSrReq(remoteSsrc, localSsrc)};
	reporter.incoming(matchingReq, send);
	if (sent.size() != 1)
		return TestResult(false, "Expected 1 SR in response to matching RTCP-SR-REQ");

	if (sent[0]->size() < sizeof(RtcpSr))
		return TestResult(false, "Generated SR message is too small");

	auto sr = reinterpret_cast<const RtcpSr *>(sent[0]->data());
	if (!sr->header.payloadType() || sr->header.payloadType() != 200)
		return TestResult(false, "Expected RTCP SR payload type 200");
	if (sr->senderSSRC() != localSsrc)
		return TestResult(false, "Expected SR senderSSRC to match localSsrc");
	if (sr->rtpTimestamp() != 123456)
		return TestResult(false, "Expected SR rtpTimestamp to match last outgoing RTP timestamp");
	if (sr->packetCount() != 1 || sr->octetCount() != 10)
		return TestResult(false, "Expected SR packetCount=1 and octetCount=10");

	return TestResult(true);
}

#endif
