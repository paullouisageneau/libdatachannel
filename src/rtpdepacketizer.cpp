/**
 * Copyright (c) 2024 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#if RTC_ENABLE_MEDIA

#include "rtpdepacketizer.hpp"
#include "rtp.hpp"

#include "impl/logcounter.hpp"

namespace rtc {

namespace {

// A frame is complete when its sequence numbers are contiguous and its last packet carries the
// marker bit. Packets lost before the first one should be detected by each depacketizer.
template <typename Buffer> bool isComplete(const Buffer &buffer) {
	if (buffer.empty())
		return false;

	uint16_t expectedSeqNumber =
	    reinterpret_cast<const RtpHeader *>((*buffer.begin())->data())->seqNumber();
	for (const auto &message : buffer) {
		auto rtpHeader = reinterpret_cast<const RtpHeader *>(message->data());
		if (rtpHeader->seqNumber() != expectedSeqNumber)
			return false; // missing packet(s)

		expectedSeqNumber = uint16_t(expectedSeqNumber + 1);
	}

	return reinterpret_cast<const RtpHeader *>((*buffer.rbegin())->data())->marker();
}

} // namespace

RtpDepacketizer::RtpDepacketizer() : mClockRate(0) {}

RtpDepacketizer::RtpDepacketizer(uint32_t clockRate) : mClockRate(clockRate) {}

RtpDepacketizer::~RtpDepacketizer() {}

void RtpDepacketizer::incoming(message_vector &messages,
                               [[maybe_unused]] const message_callback &send) {
	message_vector result;
	for (auto &message : messages) {
		if (message->type == Message::Control) {
			result.push_back(std::move(message));
			continue;
		}

		if (message->size() < sizeof(RtpHeader)) {
			PLOG_VERBOSE << "RTP packet is too small, size=" << message->size();
			continue;
		}

		auto header = reinterpret_cast<const rtc::RtpHeader *>(message->data());
		if (message->size() < header->getSize())
			continue; // truncated header

		auto totalHeaderSize = header->getSize() + header->getExtensionHeaderSize(message->size());
		if (message->size() < totalHeaderSize)
			continue; // truncated header

		size_t paddingSize = 0;
		if (header->padding())
			paddingSize = std::to_integer<uint8_t>(message->back());

		if (message->size() < totalHeaderSize + paddingSize)
			continue; // invalid padding

		result.push_back(make_message(message->begin() + totalHeaderSize,
		                              message->end() - paddingSize,
		                              createFrameInfo(header->timestamp(), header->payloadType())));
	}

	messages.swap(result);
}

shared_ptr<FrameInfo> RtpDepacketizer::createFrameInfo(uint32_t timestamp,
                                                       uint8_t payloadType) const {
	auto frameInfo = std::make_shared<FrameInfo>(timestamp);
	if (mClockRate > 0)
		frameInfo->timestampSeconds =
		    std::chrono::duration<double>(double(timestamp) / double(mClockRate));
	frameInfo->payloadType = payloadType;
	return frameInfo;
}

VideoRtpDepacketizer::VideoRtpDepacketizer() : RtpDepacketizer(ClockRate) {}

VideoRtpDepacketizer::~VideoRtpDepacketizer() {}

void VideoRtpDepacketizer::incoming(message_vector &messages,
                                    [[maybe_unused]] const message_callback &send) {
	message_vector result;
	for (auto message : messages) {
		if (message->type == Message::Control) {
			result.push_back(std::move(message));
			continue;
		}

		if (message->size() < sizeof(RtpHeader)) {
			PLOG_VERBOSE << "RTP packet is too small, size=" << message->size();
			continue;
		}

		auto header = reinterpret_cast<const RtpHeader *>(message->data());
		if (message->size() < header->getSize())
			continue; // truncated header

		if (!mBuffer.empty()) {
			auto first = *mBuffer.begin();
			auto firstHeader = reinterpret_cast<const RtpHeader *>(first->data());
			if (firstHeader->timestamp() != header->timestamp())
				flush(result);
		}

		mBuffer.insert(std::move(message));

		if (header->marker())
			flush(result);
	};

	messages.swap(result);
}

void VideoRtpDepacketizer::flush(message_vector &result) {
	if (!isComplete(mBuffer)) {
		PLOG_VERBOSE << "Dropping incomplete video frame";
	} else {
		try {
			if (auto frame = reassemble(mBuffer))
				result.push_back(std::move(frame));
		} catch (const std::exception &e) {
			// A malformed packet must not stop the stream: drop the frame and go on
			PLOG_WARNING << "Dropping malformed video frame: " << e.what();
		}
	}

	mBuffer.clear();
}

bool VideoRtpDepacketizer::sequence_cmp::operator()(message_ptr a, message_ptr b) const {
	assert(a->size() >= sizeof(RtpHeader) && b->size() >= sizeof(RtpHeader));
	auto ha = reinterpret_cast<const rtc::RtpHeader *>(a->data());
	auto hb = reinterpret_cast<const rtc::RtpHeader *>(b->data());
	int16_t d = int16_t(hb->seqNumber() - ha->seqNumber());
	return d > 0;
}

} // namespace rtc

#endif /* RTC_ENABLE_MEDIA */
