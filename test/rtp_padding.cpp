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

#include <memory>

#if RTC_ENABLE_MEDIA

using namespace rtc;
using namespace std;

TestResult test_rtp_padding() {
	auto config = make_shared<RtpPacketizationConfig>(1234, "video-send", 96, 90000);
	RtpPacketizer packetizer(config);

	// Without padding length, an empty message gives an empty packet without padding
	message_vector messages;
	messages.push_back(make_message(size_t(0)));
	packetizer.outgoing(messages, [](message_ptr) {});
	if (messages.size() != 1 || messages[0]->size() != sizeof(RtpHeader) ||
	    reinterpret_cast<const RtpHeader *>(messages[0]->data())->padding())
		return TestResult(false, "Unexpected packet for empty message without padding");
	messages.clear();

	config->padLen = 100;

	messages.push_back(make_message(size_t(0)));
	messages.push_back(make_message(size_t(4)));
	packetizer.outgoing(messages, [](message_ptr) {});
	if (messages.size() != 2)
		return TestResult(false, "Unexpected number of packets");

	// Padding only packet
	auto *padding = reinterpret_cast<const RtpHeader *>(messages[0]->data());
	if (messages[0]->size() != sizeof(RtpHeader) + 100 || !padding->padding() ||
	    uint8_t(messages[0]->back()) != 100)
		return TestResult(false, "Invalid padding only packet");

	// Normal packet is not padded and follows with the next sequence number
	auto *media = reinterpret_cast<const RtpHeader *>(messages[1]->data());
	if (messages[1]->size() != sizeof(RtpHeader) + 4 || media->padding())
		return TestResult(false, "Invalid media packet");

	if (uint16_t(padding->seqNumber() + 1) != media->seqNumber())
		return TestResult(false, "Sequence numbers are not consecutive");

	// The sender report does not count padding octets nor fail on them
	RtcpSrReporter reporter(config);
	for (auto &message : messages)
		message = make_message(message->begin(), message->end());
	reporter.outgoing(messages, [](message_ptr) {});

	return TestResult(true);
}

#endif
