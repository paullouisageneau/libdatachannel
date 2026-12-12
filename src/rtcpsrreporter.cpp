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

uint32_t RtcpSrReporter::lastReportedTimestamp() const {
	std::lock_guard lock(mMutex);
	return mLastReportedTimestamp;
}

void RtcpSrReporter::incoming(message_vector &messages, const message_callback &send) {
	for (const auto &message : messages) {
		if (message->type != Message::Control)
			continue;

		size_t offset = 0;
		while (offset + sizeof(RtcpHeader) <= message->size()) {
			auto header = reinterpret_cast<const RtcpHeader *>(message->data() + offset);
			size_t length = header->lengthInBytes();
			if (length == 0 || offset + length > message->size())
				break;

			// RFC 6051 Section 3.2: RTCP-SR-REQ (PT=205 RTPFB, FMT=5)
			if (header->payloadType() == 205 && header->reportCount() == 5 &&
			    length >= sizeof(RtcpFbHeader)) {
				auto fb = reinterpret_cast<const RtcpFbHeader *>(message->data() + offset);
				if (fb->mediaSourceSSRC() == rtpConfig->ssrc) {
					message_ptr sr;
					{
						std::lock_guard lock(mMutex);
						sr = getSenderReport(mLastRtpTimestamp);
						mLastReportedTimestamp = mLastRtpTimestamp;
						mLastReportTime = std::chrono::steady_clock::now();
					}
					send(std::move(sr));
				}
			}

			offset += length;
		}
	}
}

void RtcpSrReporter::outgoing(message_vector &messages, const message_callback &send) {
	if (messages.empty())
		return;

	message_ptr sr;
	{
		std::lock_guard lock(mMutex);
		for (const auto &message : messages) {
			if (message->type == Message::Control)
				continue;

			if (message->size() < sizeof(RtpHeader))
				continue;

			auto header = reinterpret_cast<RtpHeader *>(message->data());
			if (header->ssrc() != rtpConfig->ssrc)
				continue;

			mLastRtpTimestamp = header->timestamp();

			addToReport(header, message->size());
		}

		auto now = std::chrono::steady_clock::now();
		if (now >= mLastReportTime + 1s) {
			sr = getSenderReport(mLastRtpTimestamp);
			mLastReportedTimestamp = mLastRtpTimestamp;
			mLastReportTime = now;
		}
	}

	if (sr)
		send(std::move(sr));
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
