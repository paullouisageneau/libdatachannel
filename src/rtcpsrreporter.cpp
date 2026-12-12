/**
 * Copyright (c) 2020 Filip Klembara (in2core)
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#if RTC_ENABLE_MEDIA

#include "rtcpsrreporter.hpp"
#include "impl/utils.hpp"

#include <cassert>
#include <chrono>
#include <cmath>

using namespace std::chrono_literals;

namespace rtc {

RtcpSrReporter::RtcpSrReporter(shared_ptr<RtpPacketizationConfig> rtpConfig) : rtpConfig(rtpConfig) {}

RtcpSrReporter::~RtcpSrReporter() {}

void RtcpSrReporter::setNeedsToReport() {
	// Dummy
}

uint32_t RtcpSrReporter::lastReportedTimestamp() const { return mLastReportedTimestamp; }

void RtcpSrReporter::setAnchor(uint32_t rtpTimestamp, std::chrono::steady_clock::time_point time,
                               uint32_t clockRate) {
	std::lock_guard lock(mAnchorMutex);
	mAnchored = true;
	mForceReport = true;
	mAnchorRtpTimestamp = rtpTimestamp;
	mAnchorTime = time;
	mAnchorClockRate = clockRate;
}

void RtcpSrReporter::outgoing(message_vector &messages, const message_callback &send) {
	if (messages.empty())
		return;

	uint32_t timestamp = 0;
	bool hasPacket = false;
	for (const auto &message : messages) {
		if (message->type == Message::Control)
			continue;

		if (message->size() < sizeof(RtpHeader))
			continue;

		auto header = reinterpret_cast<RtpHeader *>(message->data());
		if(header->ssrc() != rtpConfig->ssrc)
			continue;

		timestamp = header->timestamp();
		hasPacket = true;

		addToReport(header, message->size());
	}

	auto now = std::chrono::steady_clock::now();
	bool force = false;
	{
		std::lock_guard lock(mAnchorMutex);
		if (mAnchored) {
			auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(now - mAnchorTime);
			timestamp = mAnchorRtpTimestamp +
			            uint32_t(int64_t(elapsed.count()) * int64_t(mAnchorClockRate) / 1000000);
		}
		if (mForceReport && hasPacket) {
			mForceReport = false;
			force = true;
		}
	}

	if (force || now >= mLastReportTime + 1s) {
		send(getSenderReport(timestamp));
		mLastReportedTimestamp = timestamp;
		mLastReportTime = now;
	}
}

void RtcpSrReporter::addToReport(RtpHeader *header, size_t size) {
	mPacketCount += 1;
	assert(!header->padding());
	mPayloadOctets += uint32_t(size - header->getSize());
}

message_ptr RtcpSrReporter::getSenderReport(uint32_t timestamp) {
	auto srSize = RtcpSr::Size(0);
	auto msg = make_message(srSize + RtcpSdes::Size({{uint8_t(rtpConfig->cname.size())}}),
	                        Message::Control);
	auto sr = reinterpret_cast<RtcpSr *>(msg->data());
	sr->setNtpTimestamp(impl::utils::ntp_time());
	sr->setRtpTimestamp(timestamp);
	sr->setPacketCount(mPacketCount);
	sr->setOctetCount(mPayloadOctets);
	sr->preparePacket(rtpConfig->ssrc, 0);

	auto sdes = reinterpret_cast<RtcpSdes *>(msg->data() + srSize);
	auto chunk = sdes->getChunk(0);
	chunk->setSSRC(rtpConfig->ssrc);
	auto item = chunk->getItem(0);
	item->type = 1;
	item->setText(rtpConfig->cname);
	sdes->preparePacket(1);

	return msg;
}

} // namespace rtc

#endif /* RTC_ENABLE_MEDIA */
