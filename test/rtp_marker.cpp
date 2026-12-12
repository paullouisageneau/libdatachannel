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

static bool has_marker(const shared_ptr<RtpPacketizationConfig> &config) {
	RtpPacketizer packetizer(config);
	message_vector messages;
	messages.push_back(make_message(4));
	packetizer.outgoing(messages, [](message_ptr) {});
	return messages.size() == 1 &&
	       reinterpret_cast<const RtpHeader *>(messages.front()->data())->marker();
}

TestResult test_rtp_marker_mode() {
	auto config = make_shared<RtpPacketizationConfig>(1234, "video-send", 96, 90000);

	// Default: the marker bit is set on the last (here the only) packet of a frame
	if (!has_marker(config))
		return TestResult(false, "Marker bit is not set by default");

	config->markerMode = 0;
	if (has_marker(config))
		return TestResult(false, "Marker bit is set although disabled");

	config->markerMode = 1;
	if (!has_marker(config))
		return TestResult(false, "Marker bit is not set although forced");

	config->markerMode = -1;
	if (!has_marker(config))
		return TestResult(false, "Marker bit is not set after reverting to default");

	return TestResult(true);
}

#endif
