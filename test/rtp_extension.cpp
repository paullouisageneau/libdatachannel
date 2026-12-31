/**
 * Copyright (c) 2026 André Valentin
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "rtc/rtc.hpp"
#include "test.hpp"

#include <cstdint>
#include <cstring>
#include <memory>

#if RTC_ENABLE_MEDIA

using namespace rtc;
using namespace std;

static message_ptr packetize(const shared_ptr<RtpPacketizationConfig> &config,
                             const binary &payload) {
	RtpPacketizer packetizer(config);
	message_vector messages;
	messages.push_back(make_message(payload.begin(), payload.end()));
	packetizer.outgoing(messages, [](message_ptr) {});
	if (messages.size() != 1)
		return nullptr;
	return messages.front();
}

TestResult test_rtp_custom_extension() {
	const binary payload = {byte(0xaa), byte(0xbb), byte(0xcc), byte(0xdd)};
	const uint8_t body[3] = {0x01, 0x02, 0x03};

	auto config = make_shared<RtpPacketizationConfig>(1234, "video-send", 96, 90000);

	// Disabled by default
	auto message = packetize(config, payload);
	if (!message || message->size() != sizeof(RtpHeader) + payload.size())
		return TestResult(false, "Unexpected packet size without extension");
	if (reinterpret_cast<const uint8_t *>(message->data())[0] & 0x10)
		return TestResult(false, "Extension bit set without extension");

	// One-byte header
	config->customExtId = 5;
	config->customExtLen = sizeof(body);
	std::memcpy(config->customExtData, body, sizeof(body));

	message = packetize(config, payload);
	if (!message)
		return TestResult(false, "Packetization failed");

	// RTP header, extension header (4 bytes) with one word of body, payload
	if (message->size() != sizeof(RtpHeader) + 4 + 4 + payload.size())
		return TestResult(false, "Unexpected packet size with one-byte extension");

	auto *data = reinterpret_cast<const uint8_t *>(message->data());
	const uint8_t *ext = data + sizeof(RtpHeader);
	if (!(data[0] & 0x10) || ext[0] != 0xbe || ext[1] != 0xde || ext[2] != 0 || ext[3] != 1)
		return TestResult(false, "Invalid one-byte extension header");
	if (ext[4] != ((5 << 4) | (sizeof(body) - 1)) || std::memcmp(ext + 5, body, sizeof(body)) != 0)
		return TestResult(false, "Invalid one-byte extension element");
	if (std::memcmp(ext + 8, payload.data(), payload.size()) != 0)
		return TestResult(false, "Payload was modified");

	// Two-byte header, required by identifiers over 14
	config->customExtId = 20;
	message = packetize(config, payload);
	if (!message)
		return TestResult(false, "Packetization failed");

	data = reinterpret_cast<const uint8_t *>(message->data());
	ext = data + sizeof(RtpHeader);
	if (!(data[0] & 0x10) || ext[0] != 0x10 || ext[1] != 0x00)
		return TestResult(false, "Invalid two-byte extension header");
	if (ext[4] != 20 || ext[5] != sizeof(body) || std::memcmp(ext + 6, body, sizeof(body)) != 0)
		return TestResult(false, "Invalid two-byte extension element");

	// Disable again
	config->customExtLen = 0;
	message = packetize(config, payload);
	if (!message || message->size() != sizeof(RtpHeader) + payload.size())
		return TestResult(false, "Extension was not disabled");

	return TestResult(true);
}

#endif
