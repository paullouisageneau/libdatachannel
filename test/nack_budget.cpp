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

static const SSRC SSRC_VALUE = 1234;
static const size_t PACKET_SIZE = sizeof(RtpHeader) + 100;

// Send a NACK for the given sequence number to the responder and return the
// number of retransmitted packets
static int nack(RtcpNackResponder &responder, uint16_t sequenceNumber) {
	auto message = make_message(RtcpNack::Size(1), Message::Control);
	auto *nack = reinterpret_cast<RtcpNack *>(message->data());
	nack->preparePacket(SSRC_VALUE, 1);
	unsigned int fciCount = 0;
	uint16_t fciPID = 0;
	nack->addMissingPacket(&fciCount, &fciPID, sequenceNumber);

	int count = 0;
	message_vector messages;
	messages.push_back(message);
	responder.incoming(messages, [&count](message_ptr) { ++count; });
	return count;
}

TestResult test_nack_responder_budget() {
	RtcpNackResponder responder(100);

	// Store packets with sequence numbers 0 to 49
	message_vector messages;
	for (uint16_t i = 0; i < 50; ++i) {
		auto message = make_message(PACKET_SIZE);
		auto *rtp = reinterpret_cast<RtpHeader *>(message->data());
		rtp->preparePacket();
		rtp->setPayloadType(96);
		rtp->setSeqNumber(i);
		rtp->setSsrc(SSRC_VALUE);
		messages.push_back(message);
	}
	responder.outgoing(messages, [](message_ptr) {});

	// No limit by default
	if (nack(responder, 0) != 1 || nack(responder, 0) != 1)
		return TestResult(false, "Packet was not retransmitted without limit");

	// A packet is not retransmitted twice within 100 ms with a limit
	responder.setBudget(10'000'000);
	if (nack(responder, 1) != 1)
		return TestResult(false, "Packet was not retransmitted within the budget");
	if (nack(responder, 1) != 0)
		return TestResult(false, "Packet was retransmitted twice in a row");

	// The budget limits the number of retransmissions: 80 kbit/s hold 2000 bytes at most
	responder.setBudget(80'000);
	int retransmitted = 0;
	for (uint16_t i = 10; i < 50; ++i)
		retransmitted += nack(responder, i);
	if (retransmitted == 0 || retransmitted * PACKET_SIZE > 2500)
		return TestResult(false, "Retransmissions are not limited by the budget");

	// Unlimited again
	responder.setBudget(0);
	if (nack(responder, 1) != 1 || nack(responder, 1) != 1)
		return TestResult(false, "Packet was not retransmitted after removing the limit");

	return TestResult(true);
}

#endif
