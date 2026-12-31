/**
 * Copyright (c) 2020 Filip Klembara (in2core)
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#ifndef RTC_RTCP_SR_REPORTER_H
#define RTC_RTCP_SR_REPORTER_H

#if RTC_ENABLE_MEDIA

#include "mediahandler.hpp"
#include "rtp.hpp"
#include "rtppacketizationconfig.hpp"

#include <chrono>
#include <mutex>

namespace rtc {

class RTC_CPP_EXPORT RtcpSrReporter final : public MediaHandler {
public:
	RtcpSrReporter(shared_ptr<RtpPacketizationConfig> rtpConfig);
	~RtcpSrReporter();

	uint32_t lastReportedTimestamp() const;
	[[deprecated]] void setNeedsToReport();

	/// Set the anchor mapping the media timeline to the local clock: the RTP timestamp rtpTimestamp
	/// corresponds to the time point time on the steady clock. Sender reports then carry the
	/// RTP timestamp matching the time they are sent instead of the one of the last sent packet,
	/// which lets the receiver synchronize tracks even if the source delivers frames late or
	/// in bursts. A sender report is sent with the next packet.
	/// @param rtpTimestamp RTP timestamp
	/// @param time Time point of the steady clock matching the RTP timestamp
	/// @param clockRate Clock rate of the RTP timestamps
	void setAnchor(uint32_t rtpTimestamp, std::chrono::steady_clock::time_point time,
	               uint32_t clockRate);

	void outgoing(message_vector &messages, const message_callback &send) override;

	// TODO: remove this
	const shared_ptr<RtpPacketizationConfig> rtpConfig;

private:
	void addToReport(RtpHeader *header, size_t size);
	message_ptr getSenderReport(uint32_t timestamp);

	std::mutex mAnchorMutex;
	bool mAnchored = false;
	bool mForceReport = false;
	uint32_t mAnchorRtpTimestamp = 0;
	std::chrono::steady_clock::time_point mAnchorTime;
	uint32_t mAnchorClockRate = 0;

	uint32_t mPacketCount = 0;
	uint32_t mPayloadOctets = 0;
	uint32_t mLastReportedTimestamp = 0;
	std::chrono::steady_clock::time_point mLastReportTime;
};

} // namespace rtc

#endif /* RTC_ENABLE_MEDIA */

#endif /* RTC_RTCP_SR_REPORTER_H */
