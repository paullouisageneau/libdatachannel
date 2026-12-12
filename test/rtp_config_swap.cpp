/**
 * Copyright (c) 2026 André Valentin
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "test.hpp"

#include <rtc/rtc.h>

#include <cstring>

#if RTC_ENABLE_MEDIA

TestResult test_rtp_config_swap() {
	rtcConfiguration config;
	memset(&config, 0, sizeof(config));
	int pc = rtcCreatePeerConnection(&config);
	if (pc < 0)
		return TestResult(false, "Could not create the peer connection");

	int tr = rtcAddTrack(pc, "video 9 UDP/TLS/RTP/SAVPF\r\n"
	                         "a=mid:video\r\n"
	                         "a=sendonly\r\n");

	rtcPacketizerInit init;
	memset(&init, 0, sizeof(init));
	init.ssrc = 1234;
	init.cname = "video-send";
	init.payloadType = 96;
	init.clockRate = 90000;
	init.sequenceNumber = 1000;
	init.timestamp = 5000;

	TestResult result(true);
	uint16_t sequenceNumber = 0;
	uint32_t timestamp = 0;

	if (rtcSetH264Packetizer(tr, &init) != RTC_ERR_SUCCESS ||
	    rtcChainRtcpSrReporter(tr) != RTC_ERR_SUCCESS) {
		result = TestResult(false, "Could not set the H264 packetizer");
	} else if (rtcGetTrackRtpSequenceNumber(tr, &sequenceNumber) != RTC_ERR_SUCCESS ||
	           sequenceNumber != 1000) {
		result = TestResult(false, "Unexpected sequence number");
	} else {
		// Replace the packetizer, continuing the stream
		init.payloadType = 97;
		init.sequenceNumber = 1234;
		init.timestamp = 9000;
		if (rtcSetH265Packetizer(tr, &init) != RTC_ERR_SUCCESS ||
		    rtcChainRtcpSrReporter(tr) != RTC_ERR_SUCCESS) {
			result = TestResult(false, "Could not replace the packetizer");
		} else if (rtcGetTrackRtpSequenceNumber(tr, &sequenceNumber) != RTC_ERR_SUCCESS ||
		           sequenceNumber != 1234) {
			result = TestResult(false, "Sequence number of the new packetizer is not used");
		} else if (rtcGetCurrentTrackTimestamp(tr, &timestamp) != RTC_ERR_SUCCESS ||
		           timestamp != 9000) {
			result = TestResult(false, "Timestamp of the new packetizer is not used");
		}
	}

	rtcDeletePeerConnection(pc);
	return result;
}

#endif
