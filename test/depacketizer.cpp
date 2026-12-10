/**
 * Copyright (c) 2026 Henry Ruhs
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

/*
 * Packet loss, reordering, duplication and malformed packet tests for every
 * depacketizer.
 *
 * Frames go through the codec's packetizer, the resulting RTP packets are
 * dropped, reordered, duplicated or damaged following a pattern, and the rest is
 * fed to the codec's depacketizer one packet at a time. Every pattern runs for
 * every codec, so a fix in one depacketizer cannot silently break another.
 *
 * Loss patterns check that:
 *  1. every delivered frame is byte-identical to the frame sent with that
 *     timestamp, and is delivered at most once;
 *  2. every frame the pattern did not touch is delivered.
 * A depacketizer may drop a damaged frame, but must never deliver a broken one.
 *
 * Malformed patterns damage one packet of a frame, or the stream itself, the
 * way a broken or hostile peer would. They check that:
 *  1. no exception escapes the depacketizer;
 *  2. every frame the pattern did not touch is delivered intact, so the stream
 *     recovers;
 *  3. a frame that differs from every sent frame only carries the timestamp of
 *     a damaged frame, and stream anomalies (marker, timestamp, sequence), where
 *     every payload byte is still valid, corrupt nothing.
 */

#include "rtc/rtc.hpp"
#include "test.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <vector>

using namespace rtc;
using namespace std;

namespace {

enum class Codec { VP8, VP9, AV1, H264, H265, Opus };

enum class Pattern {
	None,         // control
	Random,       // drop 5% of packets at random
	Burst,        // drop the last two packets of a frame and the first of the next one
	FirstPacket,  // drop the first packet of a frame
	MiddlePacket, // drop a middle packet of a frame
	LastPacket,   // drop the last packet of a frame (the one with the marker bit)
	WholeFrame,   // drop every packet of a frame
	Reorder,      // swap the first two packets of a frame (the marker still comes last)
	EarlyMarker,  // swap the last two packets of a frame (the marker arrives early)
	LateFrame,    // deliver a frame after the next one
	Duplicate,    // send a packet twice
	WrapLoss,     // drop the packet with sequence number 65535
};

const vector<pair<Pattern, const char *>> Patterns = {
    {Pattern::None, "none"},
    {Pattern::Random, "random"},
    {Pattern::Burst, "burst"},
    {Pattern::FirstPacket, "first packet"},
    {Pattern::MiddlePacket, "middle packet"},
    {Pattern::LastPacket, "last packet"},
    {Pattern::WholeFrame, "whole frame"},
    {Pattern::Reorder, "reorder"},
    {Pattern::EarlyMarker, "early marker"},
    {Pattern::LateFrame, "late frame"},
    {Pattern::Duplicate, "duplicate"},
    {Pattern::WrapLoss, "loss at 65535"},
};

const SSRC Ssrc = 4242;
const uint8_t PayloadType = 96;
const int FrameCount = 50;
const size_t VideoFrameSize = 3500; // 3 or more packets at the default fragment size
const size_t AudioFrameSize = 120;
const size_t Av1FirstObuPayloadSize = 2000;

bool isAudio(Codec codec) { return codec == Codec::Opus; }

uint32_t timestampStep(Codec codec) { return isAudio(codec) ? 960 : 3000; }

// Frames a pattern damages: every fifth from 5 to 44, so clean frames surround each one
bool isTarget(int index) { return index >= 5 && index < FrameCount - 5 && index % 5 == 0; }

// Random bytes without zeros, so H264 and H265 frames hold exactly one NAL unit
binary randomBytes(int seed, size_t size) {
	mt19937 rng(seed);
	uniform_int_distribution<int> dist(1, 255);
	binary data(size);
	for (auto &b : data)
		b = byte(dist(rng));
	return data;
}

void appendAv1Obu(binary &frame, const binary &payload) {
	frame.push_back(byte(0x32)); // OBU_FRAME with a size field
	size_t length = payload.size();
	do {
		byte b = byte(length & 0x7F);
		length >>= 7;
		frame.push_back(length ? (b | byte(0x80)) : b);
	} while (length);
	frame.insert(frame.end(), payload.begin(), payload.end());
}

binary makeFrame(Codec codec, int index) {
	if (isAudio(codec))
		return randomBytes(index, AudioFrameSize);

	binary payload = randomBytes(index, VideoFrameSize);
	binary frame;
	switch (codec) {
	case Codec::H264:
		frame = {byte(0), byte(0), byte(0), byte(1), byte(0x65)}; // IDR slice
		break;
	case Codec::H265:
		frame = {byte(0), byte(0), byte(0), byte(1), byte(0x02), byte(0x01)}; // TRAIL_R
		break;
	case Codec::AV1:
		// Two OBUs, so fragments of both share a packet
		appendAv1Obu(frame, binary(payload.begin(), payload.begin() + Av1FirstObuPayloadSize));
		appendAv1Obu(frame, binary(payload.begin() + Av1FirstObuPayloadSize, payload.end()));
		return frame;
	default:
		break;
	}
	frame.insert(frame.end(), payload.begin(), payload.end());
	return frame;
}

shared_ptr<MediaHandler> makePacketizer(Codec codec, shared_ptr<RtpPacketizationConfig> config) {
	switch (codec) {
	case Codec::VP8:
		return make_shared<VP8RtpPacketizer>(config);
	case Codec::VP9:
		return make_shared<VP9RtpPacketizer>(config);
	case Codec::AV1:
		return make_shared<AV1RtpPacketizer>(AV1RtpPacketizer::Packetization::TemporalUnit, config);
	case Codec::H264:
		return make_shared<H264RtpPacketizer>(H264RtpPacketizer::Separator::LongStartSequence,
		                                      config);
	case Codec::H265:
		return make_shared<H265RtpPacketizer>(H265RtpPacketizer::Separator::LongStartSequence,
		                                      config);
	case Codec::Opus:
		return make_shared<OpusRtpPacketizer>(config);
	}
	return nullptr;
}

shared_ptr<MediaHandler> makeDepacketizer(Codec codec) {
	switch (codec) {
	case Codec::VP8:
		return make_shared<VP8RtpDepacketizer>();
	case Codec::VP9:
		return make_shared<VP9RtpDepacketizer>();
	case Codec::AV1:
		return make_shared<AV1RtpDepacketizer>(AV1RtpDepacketizer::Packetization::TemporalUnit);
	case Codec::H264:
		return make_shared<H264RtpDepacketizer>(H264RtpDepacketizer::Separator::LongStartSequence);
	case Codec::H265:
		return make_shared<H265RtpDepacketizer>(H265RtpDepacketizer::Separator::LongStartSequence);
	case Codec::Opus:
		return make_shared<OpusRtpDepacketizer>();
	}
	return nullptr;
}

uint16_t seqNumber(const message_ptr &packet) {
	return reinterpret_cast<const RtpHeader *>(packet->data())->seqNumber();
}

message_ptr copy(const message_ptr &packet) { return make_message(packet->begin(), packet->end()); }

const message_callback noSend = [](message_ptr) {};

struct Packetized {
	vector<binary> sent;            // frame i was sent with timestamp i * timestampStep(codec)
	vector<message_vector> packets; // the RTP packets of frame i
};

Packetized packetize(Codec codec, uint16_t firstSeqNumber) {
	auto config = make_shared<RtpPacketizationConfig>(
	    Ssrc, "test", PayloadType, isAudio(codec) ? 48000 : VideoRtpDepacketizer::ClockRate);
	config->sequenceNumber = firstSeqNumber;
	auto packetizer = makePacketizer(codec, config);

	Packetized result;
	for (int i = 0; i < FrameCount; ++i) {
		result.sent.push_back(makeFrame(codec, i));
		message_vector messages;
		messages.push_back(
		    make_message(result.sent.back().begin(), result.sent.back().end(),
			             make_shared<FrameInfo>(uint32_t(i) * timestampStep(codec))));
		packetizer->outgoing(messages, noSend);
		result.packets.push_back(std::move(messages));
	}
	return result;
}

// Feeds packets to the depacketizer one at a time, as they would arrive from the network
vector<message_ptr> depacketize(Codec codec, const message_vector &stream, ostringstream &errors) {
	auto depacketizer = makeDepacketizer(codec);
	vector<message_ptr> received;
	for (auto &packet : stream) {
		message_vector messages;
		messages.push_back(copy(packet));
		try {
			depacketizer->incoming(messages, noSend);
		} catch (const exception &e) {
			errors << "exception: " << e.what() << "; ";
			continue;
		}
		for (auto &message : messages)
			received.push_back(message);
	}
	return received;
}

// Runs one loss pattern for one codec, returns an empty string on success
string runLoss(Codec codec, Pattern pattern) {
	// Sequence numbers wrap during the run for WrapLoss, and stay far from the wrap otherwise
	auto [sent, frames] =
	    packetize(codec, pattern == Pattern::WrapLoss ? uint16_t(65535 - 20) : uint16_t(1000));

	// Apply the pattern
	set<int> touched;
	mt19937 rng(7);
	message_vector stream;
	message_vector held;
	int burstRemaining = 0;
	for (int i = 0; i < FrameCount; ++i) {
		auto frame = frames[i];
		const size_t n = frame.size();
		auto drop = [&](size_t k) {
			if (k < n && frame[k]) {
				frame[k] = nullptr;
				touched.insert(i);
			}
		};

		for (size_t k = 0; k < n && burstRemaining > 0; ++k, --burstRemaining)
			drop(k);

		switch (pattern) {
		case Pattern::None:
			break;
		case Pattern::Random:
			if (i >= 5 && i < FrameCount - 5)
				for (size_t k = 0; k < n; ++k)
					if (rng() % 100 < 5)
						drop(k);
			break;
		case Pattern::Burst:
			if (isTarget(i)) {
				burstRemaining = 3;
				for (size_t k = n > 2 ? n - 2 : 0; k < n && burstRemaining > 0;
				     ++k, --burstRemaining)
					drop(k);
			}
			break;
		case Pattern::FirstPacket:
			if (isTarget(i))
				drop(0);
			break;
		case Pattern::MiddlePacket:
			if (isTarget(i))
				drop(n / 2);
			break;
		case Pattern::LastPacket:
			if (isTarget(i))
				drop(n - 1);
			break;
		case Pattern::WholeFrame:
			if (isTarget(i))
				for (size_t k = 0; k < n; ++k)
					drop(k);
			break;
		case Pattern::Reorder:
			// Not damage: every packet arrives and the marker still comes last
			if (isTarget(i) && n >= 3)
				swap(frame[0], frame[1]);
			break;
		case Pattern::EarlyMarker:
			if (isTarget(i) && n >= 2) {
				swap(frame[n - 2], frame[n - 1]);
				touched.insert(i);
			}
			break;
		case Pattern::LateFrame:
			if (isTarget(i)) {
				touched.insert(i);
				held = frame;
				frame.clear();
			}
			break;
		case Pattern::Duplicate:
			// Not damage: the depacketizer must absorb the copy. Audio relies on SRTP replay
			// protection instead, so the pattern is skipped there.
			if (isTarget(i) && !isAudio(codec))
				frame.insert(frame.begin() + n / 2 + 1, copy(frame[n / 2]));
			break;
		case Pattern::WrapLoss:
			for (size_t k = 0; k < n; ++k)
				if (frame[k] && seqNumber(frame[k]) == 65535)
					drop(k);
			break;
		}

		for (auto &packet : frame)
			if (packet)
				stream.push_back(packet);

		if (pattern == Pattern::LateFrame && !isTarget(i)) {
			for (auto &packet : held)
				stream.push_back(packet);
			held.clear();
		}
	}

	ostringstream errors;
	auto received = depacketize(codec, stream, errors);

	// 1. No corruption, no duplicates
	set<int> delivered;
	for (const auto &message : received) {
		if (!message->frameInfo) {
			errors << "frame without info; ";
			continue;
		}
		const uint32_t timestamp = message->frameInfo->timestamp;
		const int index = int(timestamp / timestampStep(codec));
		if (timestamp % timestampStep(codec) != 0 || index >= FrameCount) {
			errors << "unexpected timestamp " << timestamp << "; ";
			continue;
		}
		binary data(message->begin(), message->end());
		if (data != sent[index])
			errors << "frame " << index << " corrupted (" << message->size() << " of "
			       << sent[index].size() << " bytes); ";
		if (!delivered.insert(index).second)
			errors << "frame " << index << " delivered twice; ";
	}

	// 2. No collateral loss. Reordering within a frame must not lose it.
	for (int i = 0; i < FrameCount; ++i)
		if (!touched.count(i) && !delivered.count(i))
			errors << "intact frame " << i << " not delivered; ";

	return errors.str();
}

TestResult test_depacketizer_loss(Codec codec) {
	try {
		string failures;
		for (const auto &[pattern, name] : Patterns) {
			string errors = runLoss(codec, pattern);
			if (!errors.empty())
				failures += string(name) + ": " + errors + "\n";
		}
		if (!failures.empty())
			return TestResult(false, "\n" + failures);

		return TestResult(true);
	} catch (const exception &e) {
		return TestResult(false, e.what());
	}
}

enum class Malform {
	// Header damage on one packet of the frame
	ShortPacket,        // cut to 8 bytes, shorter than an RTP header
	EmptyPayload,       // cut to the header, no payload
	MissingExtension,   // X bit set without an extension header: payload bytes are read as one
	OversizedPadding,   // P bit set with a padding length of 255
	CsrcOverflow,       // CSRC count 15: 60 payload bytes are read as CSRCs
	WrongVersion,       // RTP version 1
	UnknownPayloadType, // payload type 127, not negotiated
	// Payload damage on one packet of the frame
	GarbagePayload, // random payload bytes
	FlipDescriptor, // first payload byte inverted (descriptor, NAL or aggregation header)
	ZeroPayload,    // payload bytes all zero
	ExtraMarker,    // marker bit on the first packet too, splitting the frame
	// Stream anomalies: every payload byte stays valid
	NoMarker,           // marker bit cleared: the frame ends only when the next timestamp arrives
	TimestampBackwards, // the frame's timestamp is 1.5 frames earlier than its own
	TimestampReused,    // the frame reuses the previous frame's timestamp
	SequenceJump,       // sequence numbers jump by 20000 from this frame on
	// Not damage: valid RTP the depacketizer must handle
	ValidPadding, // P bit set with 4 bytes of valid padding on one packet
};

const vector<pair<Malform, const char *>> Malforms = {
    {Malform::ShortPacket, "short packet"},
    {Malform::EmptyPayload, "empty payload"},
    {Malform::MissingExtension, "missing extension"},
    {Malform::OversizedPadding, "oversized padding"},
    {Malform::CsrcOverflow, "CSRC overflow"},
    {Malform::WrongVersion, "wrong version"},
    {Malform::UnknownPayloadType, "unknown payload type"},
    {Malform::GarbagePayload, "garbage payload"},
    {Malform::FlipDescriptor, "flipped descriptor"},
    {Malform::ZeroPayload, "zero payload"},
    {Malform::ExtraMarker, "extra marker"},
    {Malform::NoMarker, "no marker"},
    {Malform::TimestampBackwards, "timestamp backwards"},
    {Malform::TimestampReused, "timestamp reused"},
    {Malform::SequenceJump, "sequence jump"},
    {Malform::ValidPadding, "valid padding"},
};

bool isStreamAnomaly(Malform malform) {
	return malform == Malform::NoMarker || malform == Malform::TimestampBackwards ||
	       malform == Malform::TimestampReused || malform == Malform::SequenceJump;
}

size_t headerSize(const message_ptr &packet) {
	auto header = reinterpret_cast<const RtpHeader *>(packet->data());
	return min(packet->size(), header->getSize() + header->getExtensionHeaderSize(packet->size()));
}

uint32_t timestamp(const message_ptr &packet) {
	return reinterpret_cast<const RtpHeader *>(packet->data())->timestamp();
}

void setMarker(const message_ptr &packet, bool marker) {
	(*packet)[1] = ((*packet)[1] & byte(0x7F)) | (marker ? byte(0x80) : byte(0));
}

void addToSequence(const message_ptr &packet, uint16_t offset) {
	const uint16_t seq = uint16_t(seqNumber(packet) + offset);
	(*packet)[2] = byte(seq >> 8);
	(*packet)[3] = byte(seq & 0xFF);
}

void subtractFromTimestamp(const message_ptr &packet, uint32_t offset) {
	const uint32_t value = timestamp(packet) - offset;
	for (int i = 0; i < 4; ++i)
		(*packet)[4 + i] = byte((value >> (24 - 8 * i)) & 0xFF);
}

void damage(Codec codec, Malform malform, message_vector &frame) {
	const auto &packet = frame[frame.size() / 2];
	const size_t payload = headerSize(packet);
	switch (malform) {
	case Malform::ShortPacket:
		packet->resize(8);
		break;
	case Malform::EmptyPayload:
		packet->resize(payload);
		break;
	case Malform::MissingExtension:
		(*packet)[0] |= byte(0x10);
		break;
	case Malform::OversizedPadding:
		(*packet)[0] |= byte(0x20);
		packet->back() = byte(255);
		break;
	case Malform::CsrcOverflow:
		(*packet)[0] |= byte(0x0F);
		break;
	case Malform::WrongVersion:
		(*packet)[0] = ((*packet)[0] & byte(0x3F)) | byte(0x40);
		break;
	case Malform::UnknownPayloadType:
		(*packet)[1] = ((*packet)[1] & byte(0x80)) | byte(127);
		break;
	case Malform::GarbagePayload: {
		binary garbage = randomBytes(int(packet->size()), packet->size() - payload);
		std::copy(garbage.begin(), garbage.end(), packet->begin() + payload);
		break;
	}
	case Malform::FlipDescriptor:
		if (packet->size() > payload)
			(*packet)[payload] ^= byte(0xFF);
		break;
	case Malform::ZeroPayload:
		fill(packet->begin() + payload, packet->end(), byte(0));
		break;
	case Malform::ExtraMarker:
		setMarker(frame.front(), true);
		break;
	case Malform::NoMarker:
		for (auto &p : frame)
			setMarker(p, false);
		break;
	case Malform::TimestampBackwards:
		for (auto &p : frame)
			subtractFromTimestamp(p, timestampStep(codec) * 3 / 2);
		break;
	case Malform::TimestampReused:
		for (auto &p : frame)
			subtractFromTimestamp(p, timestampStep(codec));
		break;
	case Malform::SequenceJump:
		break; // applied to the whole stream by runMalformed()
	case Malform::ValidPadding:
		(*packet)[0] |= byte(0x20);
		packet->insert(packet->end(), {byte(0), byte(0), byte(0), byte(4)});
		break;
	}
}

// Runs one malformed pattern for one codec, returns an empty string on success
string runMalformed(Codec codec, Malform malform) {
	auto [sent, frames] = packetize(codec, 1000);

	set<int> touched;
	set<uint32_t> damagedTimestamps;
	message_vector stream;
	uint16_t sequenceOffset = 0;
	for (int i = 0; i < FrameCount; ++i) {
		message_vector frame;
		for (auto &packet : frames[i])
			frame.push_back(copy(packet));

		if (malform == Malform::SequenceJump && isTarget(i) && !sequenceOffset)
			sequenceOffset = 20000;
		for (auto &packet : frame)
			addToSequence(packet, sequenceOffset);

		if (isTarget(i) && malform != Malform::SequenceJump) {
			damage(codec, malform, frame);
			if (malform != Malform::ValidPadding) {
				touched.insert(i);
				for (auto &packet : frame)
					damagedTimestamps.insert(timestamp(packet));
			}
		}

		for (auto &packet : frame)
			stream.push_back(packet);
	}

	ostringstream errors;
	auto received = depacketize(codec, stream, errors);

	// Match delivered frames by content: stream anomalies change the timestamp of intact frames
	map<binary, int> sentIndex;
	for (int i = 0; i < FrameCount; ++i)
		sentIndex.emplace(sent[i], i);

	map<int, int> deliveries;
	for (const auto &message : received) {
		binary data(message->begin(), message->end());
		auto it = sentIndex.find(data);
		if (it != sentIndex.end()) {
			++deliveries[it->second];
			continue;
		}
		const uint32_t ts = message->frameInfo ? message->frameInfo->timestamp : 0;
		if (isStreamAnomaly(malform))
			errors << "corrupted frame at timestamp " << ts << " (" << data.size() << " bytes); ";
		else if (!damagedTimestamps.count(ts))
			errors << "corrupted frame at the timestamp " << ts << " of an intact frame; ";
	}

	for (int i = 0; i < FrameCount; ++i)
		if (!touched.count(i) && !deliveries.count(i))
			errors << "intact frame " << i << " not delivered; ";

	for (const auto &[index, count] : deliveries)
		if (count > 1)
			errors << "frame " << index << " delivered " << count << " times; ";

	return errors.str();
}

message_ptr makeRtpPacket(uint16_t seq, uint32_t ts, const binary &payload) {
	binary packet = {byte(0x80),       byte(0x80 | PayloadType), byte(seq >> 8),  byte(seq & 0xFF),
	                 byte(ts >> 24),   byte(ts >> 16),           byte(ts >> 8),   byte(ts),
	                 byte(Ssrc >> 24), byte(Ssrc >> 16),         byte(Ssrc >> 8), byte(Ssrc)};
	packet.insert(packet.end(), payload.begin(), payload.end());
	return make_message(packet.begin(), packet.end());
}

// AV1 allows LEB128 values of up to 8 bytes, including padded encodings like 85 80 80 80 00
string checkAv1PaddedLeb128() {
	const binary obuPayload = {byte(1), byte(2), byte(3), byte(4)};
	binary payload = {byte(0x00)}; // aggregation header: W=0, every element has a length
	// Element length 10, padded to 5 bytes
	payload.insert(payload.end(), {byte(0x8A), byte(0x80), byte(0x80), byte(0x80), byte(0x00)});
	// OBU_FRAME with a size field of 4, padded to 5 bytes
	payload.insert(payload.end(),
	               {byte(0x32), byte(0x84), byte(0x80), byte(0x80), byte(0x80), byte(0x00)});
	payload.insert(payload.end(), obuPayload.begin(), obuPayload.end());

	message_vector stream;
	stream.push_back(makeRtpPacket(1000, 3000, payload));

	ostringstream errors;
	auto received = depacketize(Codec::AV1, stream, errors);

	binary expected = {byte(0x32), byte(0x04)};
	expected.insert(expected.end(), obuPayload.begin(), obuPayload.end());
	if (received.size() != 1)
		errors << "padded LEB128: " << received.size() << " of 1 frame delivered; ";
	else if (binary(received[0]->begin(), received[0]->end()) != expected)
		errors << "padded LEB128: frame corrupted; ";

	return errors.str();
}

// RFC 7798: NAL unit types 0 to 47 may be passed to the decoder, 48 to 63 must not
string checkH265NalUnitTypes() {
	ostringstream errors;
	for (uint8_t type : {uint8_t(1), uint8_t(47), uint8_t(50), uint8_t(63)}) {
		const binary nalUnit = {byte(type << 1), byte(0x01), byte(1), byte(2), byte(3)};
		message_vector stream;
		stream.push_back(makeRtpPacket(1000, 3000, nalUnit));
		auto received = depacketize(Codec::H265, stream, errors);

		binary expected = {byte(0), byte(0), byte(0), byte(1)};
		expected.insert(expected.end(), nalUnit.begin(), nalUnit.end());
		const bool passed =
		    !received.empty() && binary(received[0]->begin(), received[0]->end()) == expected;
		if (passed != (type <= 47))
			errors << "NAL unit type " << int(type) << (passed ? " passed" : " dropped") << "; ";
	}
	return errors.str();
}

TestResult test_depacketizer_malformed(Codec codec) {
	try {
		string failures;
		for (const auto &[malform, name] : Malforms) {
			string errors = runMalformed(codec, malform);
			if (!errors.empty())
				failures += string(name) + ": " + errors + "\n";
		}
		if (codec == Codec::AV1) {
			string errors = checkAv1PaddedLeb128();
			if (!errors.empty())
				failures += errors + "\n";
		}
		if (codec == Codec::H265) {
			string errors = checkH265NalUnitTypes();
			if (!errors.empty())
				failures += errors + "\n";
		}
		if (!failures.empty())
			return TestResult(false, "\n" + failures);

		return TestResult(true);
	} catch (const exception &e) {
		return TestResult(false, e.what());
	}
}

} // namespace

TestResult test_depacketizer_loss_vp8() { return test_depacketizer_loss(Codec::VP8); }
TestResult test_depacketizer_loss_vp9() { return test_depacketizer_loss(Codec::VP9); }
TestResult test_depacketizer_loss_av1() { return test_depacketizer_loss(Codec::AV1); }
TestResult test_depacketizer_loss_h264() { return test_depacketizer_loss(Codec::H264); }
TestResult test_depacketizer_loss_h265() { return test_depacketizer_loss(Codec::H265); }
TestResult test_depacketizer_loss_opus() { return test_depacketizer_loss(Codec::Opus); }
TestResult test_depacketizer_malformed_vp8() { return test_depacketizer_malformed(Codec::VP8); }
TestResult test_depacketizer_malformed_vp9() { return test_depacketizer_malformed(Codec::VP9); }
TestResult test_depacketizer_malformed_av1() { return test_depacketizer_malformed(Codec::AV1); }
TestResult test_depacketizer_malformed_h264() { return test_depacketizer_malformed(Codec::H264); }
TestResult test_depacketizer_malformed_h265() { return test_depacketizer_malformed(Codec::H265); }
TestResult test_depacketizer_malformed_opus() { return test_depacketizer_malformed(Codec::Opus); }
