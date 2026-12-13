/**
 * Copyright (c) 2020 Staz Modrzynski
 * Copyright (c) 2020 Paul-Louis Ageneau
 * Copyright (c) 2020 Filip Klembara (in2core)
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#ifndef RTC_RTP_HPP
#define RTC_RTP_HPP

#include "common.hpp"

#include <array>
#include <vector>

namespace rtc {

typedef uint32_t SSRC;

RTC_CPP_EXPORT bool IsRtcp(const binary &data);

#pragma pack(push, 1)

struct RTC_CPP_EXPORT RtpExtensionHeader {
	uint16_t _profileSpecificId;
	uint16_t _headerLength;

	[[nodiscard]] uint16_t profileSpecificId() const;
	[[nodiscard]] uint16_t headerLength() const;

	[[nodiscard]] size_t getSize() const;
	[[nodiscard]] const char *getBody() const;
	[[nodiscard]] char *getBody();

	void setProfileSpecificId(uint16_t profileSpecificId);
	void setHeaderLength(uint16_t headerLength);

	void clearBody();
	size_t writeCurrentVideoOrientation(bool twoByteHeader, size_t offset, uint8_t id,
	                                    uint8_t value);
	size_t writeOneByteHeader(size_t offset, uint8_t id, const byte *value, size_t size);
	size_t writeTwoByteHeader(size_t offset, uint8_t id, const byte *value, size_t size);
	size_t writeHeader(bool twoByteHeader, size_t offset, uint8_t id, const byte *value,
	                   size_t size);
};

struct RTC_CPP_EXPORT RtpHeader {
	uint8_t _first;
	uint8_t _payloadType;
	uint16_t _seqNumber;
	uint32_t _timestamp;
	SSRC _ssrc;
	// The following field is SSRC _csrc[]

	[[nodiscard]] uint8_t version() const;
	[[nodiscard]] bool padding() const;
	[[nodiscard]] bool extension() const;
	[[nodiscard]] uint8_t csrcCount() const;
	[[nodiscard]] uint8_t marker() const;
	[[nodiscard]] uint8_t payloadType() const;
	[[nodiscard]] uint16_t seqNumber() const;
	[[nodiscard]] uint32_t timestamp() const;
	[[nodiscard]] uint32_t ssrc() const;

	[[nodiscard]] size_t getSize() const;
	[[nodiscard]] size_t getSize(size_t totalSize) const;

	[[nodiscard]] const RtpExtensionHeader *getExtensionHeader(size_t totalSize) const;
	[[nodiscard]] RtpExtensionHeader *getExtensionHeader(size_t totalSize);
	[[nodiscard]] size_t getExtensionHeaderSize(size_t totalSize) const;

	[[nodiscard]] const char *getBody(size_t totalSize) const;
	[[nodiscard]] char *getBody(size_t totalSize);
	[[nodiscard]] size_t getBodySize(size_t totalSize) const;

	// Deprecated unsafe methods, do not use
	[[deprecated("Use getExtensionHeaderSize(size_t totalSize) instead")]] [[nodiscard]] size_t getExtensionHeaderSize() const;
	[[deprecated("Use getExtensionHeader(size_t totalSize) instead")]] [[nodiscard]] const RtpExtensionHeader *getExtensionHeader() const;
	[[deprecated("Use getExtensionHeader(size_t totalSize) instead")]] [[nodiscard]] RtpExtensionHeader *getExtensionHeader();
	[[deprecated("Use getBody(size_t totalSize) instead")]] [[nodiscard]] const char *getBody() const;
	[[deprecated("Use getBody(size_t totalSize) instead")]] [[nodiscard]] char *getBody();

	void log() const;

	void preparePacket();
	void setSeqNumber(uint16_t newSeqNo);
	void setPayloadType(uint8_t newPayloadType);
	void setSsrc(uint32_t in_ssrc);
	void setMarker(bool marker);
	void setTimestamp(uint32_t i);
	void setExtension(bool extension);
};

struct RTC_CPP_EXPORT RtcpReportBlock {
	SSRC _ssrc;
	uint32_t _fractionLostAndPacketsLost; // fraction lost is 8-bit, packets lost is 24-bit
	uint16_t _seqNoCycles;
	uint16_t _highestSeqNo;
	uint32_t _jitter;
	uint32_t _lastReport;
	uint32_t _delaySinceLastReport;

	[[nodiscard]] uint16_t seqNoCycles() const;
	[[nodiscard]] uint16_t highestSeqNo() const;
	[[nodiscard]] uint32_t extendedHighestSeqNo() const;
	[[nodiscard]] uint32_t jitter() const;
	[[nodiscard]] uint32_t delaySinceSR() const;

	[[nodiscard]] SSRC getSSRC() const;
	[[nodiscard]] uint64_t getNTPOfSR() const;
	[[nodiscard]] uint8_t getFractionLost() const;
	[[nodiscard]] unsigned int getPacketsLostCount() const;

	void preparePacket(SSRC in_ssrc, uint8_t fraction, unsigned int totalPacketsLost,
	                   uint16_t highestSeqNo, uint16_t seqNoCycles, uint32_t jitter,
	                   uint64_t lastSR_NTP, uint64_t lastSR_DELAY);
	void setSSRC(SSRC in_ssrc);
	void setPacketsLost(uint8_t fractionLost, unsigned int packetsLostCount);
	void setSeqNo(uint16_t highestSeqNo, uint16_t seqNoCycles);
	void setJitter(uint32_t jitter);
	void setNTPOfSR(uint64_t ntp);
	void setDelaySinceSR(uint32_t sr);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpHeader {
	uint8_t _first;
	uint8_t _payloadType;
	uint16_t _length;

	[[nodiscard]] uint8_t version() const;
	[[nodiscard]] bool padding() const;
	[[nodiscard]] uint8_t reportCount() const;
	[[nodiscard]] uint8_t payloadType() const;
	[[nodiscard]] uint16_t length() const;
	[[nodiscard]] size_t lengthInBytes() const;

	void prepareHeader(uint8_t payloadType, uint8_t reportCount, uint16_t length);
	void setPayloadType(uint8_t type);
	void setReportCount(uint8_t count);
	void setLength(uint16_t length);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpFbHeader {
	RtcpHeader header;

	SSRC _packetSender;
	SSRC _mediaSource;

	[[nodiscard]] SSRC packetSenderSSRC() const;
	[[nodiscard]] SSRC mediaSourceSSRC() const;

	void setPacketSenderSSRC(SSRC ssrc);
	void setMediaSourceSSRC(SSRC ssrc);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpSr {
	RtcpHeader header;

	SSRC _senderSSRC;
	uint64_t _ntpTimestamp;
	uint32_t _rtpTimestamp;
	uint32_t _packetCount;
	uint32_t _octetCount;

	RtcpReportBlock _reportBlocks;

	[[nodiscard]] static unsigned int Size(unsigned int reportCount);

	[[nodiscard]] uint64_t ntpTimestamp() const;
	[[nodiscard]] uint32_t rtpTimestamp() const;
	[[nodiscard]] uint32_t packetCount() const;
	[[nodiscard]] uint32_t octetCount() const;
	[[nodiscard]] uint32_t senderSSRC() const;

	[[nodiscard]] const RtcpReportBlock *getReportBlock(int num) const; // nullptr if out-of-bounds
	[[nodiscard]] RtcpReportBlock *getReportBlock(int num); // nullptr if out-of-bounds
	[[nodiscard]] unsigned int size(unsigned int reportCount);
	[[nodiscard]] size_t getSize() const;

	void preparePacket(SSRC senderSSRC, uint8_t reportCount);
	void setNtpTimestamp(uint64_t ts);
	void setRtpTimestamp(uint32_t ts);
	void setOctetCount(uint32_t ts);
	void setPacketCount(uint32_t ts);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpSdesItem {
	uint8_t type;

	uint8_t _length;
	char _text[1];

	[[nodiscard]] static unsigned int Size(uint8_t textLength);

	[[nodiscard]] string text() const;
	[[nodiscard]] uint8_t length() const;

	void setText(string text);
};

struct RTC_CPP_EXPORT RtcpSdesChunk {
	SSRC _ssrc;
	RtcpSdesItem _items;

	[[nodiscard]] static unsigned int Size(const std::vector<uint8_t> textLengths);

	[[nodiscard]] SSRC ssrc() const;

	void setSSRC(SSRC ssrc);

	// Get item at given index
	// All items with index < num must be valid, otherwise this function has undefined behaviour
	// (use safelyCountChunkSize() to check if chunk is valid).
	[[nodiscard]] const RtcpSdesItem *getItem(int num) const;
	[[nodiscard]] RtcpSdesItem *getItem(int num);

	// Get size of chunk
	// All items must be valid, otherwise this function has undefined behaviour (use
	// safelyCountChunkSize() to check if chunk is valid)
	[[nodiscard]] unsigned int getSize() const;

	long safelyCountChunkSize(size_t maxChunkSize) const;
};

struct RTC_CPP_EXPORT RtcpSdes {
	RtcpHeader header;
	RtcpSdesChunk _chunks;

	[[nodiscard]] static unsigned int Size(const std::vector<std::vector<uint8_t>> lengths);

	bool isValid() const;

	// Returns number of chunks in this packet
	// Returns 0 if packet is invalid
	unsigned int chunksCount() const;

	// Get chunk at given index
	// All chunks (and their items) with index < `num` must be valid, otherwise this function has
	// undefined behaviour (use `isValid` to check if chunk is valid).
	const RtcpSdesChunk *getChunk(int num) const;
	RtcpSdesChunk *getChunk(int num);

	void preparePacket(uint8_t chunkCount);
};

struct RTC_CPP_EXPORT RtcpRr {
	RtcpHeader header;

	SSRC _senderSSRC;
	RtcpReportBlock _reportBlocks;

	[[nodiscard]] static size_t SizeWithReportBlocks(uint8_t reportCount);

	SSRC senderSSRC() const;
	bool isSenderReport();
	bool isReceiverReport();

	[[nodiscard]] RtcpReportBlock *getReportBlock(int num); // nullptr if out-of-bounds
	[[nodiscard]] const RtcpReportBlock *getReportBlock(int num) const; // nullptr if out-of-bounds
	[[nodiscard]] size_t getSize() const;

	void preparePacket(SSRC senderSSRC, uint8_t reportCount);
	void setSenderSSRC(SSRC ssrc);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpRemb {
	RtcpFbHeader header;

	char _id[4];       // Unique identifier ('R' 'E' 'M' 'B')
	uint32_t _bitrate; // Num SSRC, Br Exp, Br Mantissa (bit mask)
	SSRC _ssrcs[1];

	[[nodiscard]] static size_t SizeWithSSRCs(int count);

	[[nodiscard]] unsigned int getSize() const;

	void preparePacket(SSRC senderSSRC, unsigned int numSSRC, unsigned int in_bitrate);
	void setBitrate(unsigned int numSSRC, unsigned int in_bitrate);
	SSRC getSSRC(int num) const;
	void setSSRC(int num, SSRC newSsrc);
	bool hasValidId() const;
	int getSSRCCount() const;
	unsigned int getBitrate() const;

	// Deprecated
	[[deprecated("use setSSRC")]] void setSsrc(int num, SSRC newSsrc);
	[[deprecated("use getSSRCCount")]] unsigned int getNumSSRC() const;
	[[deprecated("use getSSRCCount")]] unsigned int getNumSSRC();
	unsigned int getBitrate();
};

struct RTC_CPP_EXPORT RtcpPli {
	RtcpFbHeader header;

	[[nodiscard]] static unsigned int Size();

	void preparePacket(SSRC messageSSRC);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpFirFci {
	uint32_t _ssrc;
	uint8_t _seqNo;
	uint8_t _dummy1;
	uint16_t _dummy2;

	void preparePacket(SSRC ssrc, uint8_t seqNo);

	[[nodiscard]] SSRC getSSRC() const;
	[[nodiscard]] uint8_t getSeqNo() const;
};

struct RTC_CPP_EXPORT RtcpFir {
	RtcpFbHeader header;
	RtcpFirFci _fcis[1];

	[[nodiscard]] static size_t SizeWithFcis(int count);

	int getFciCount() const;
	[[nodiscard]] const RtcpFirFci *getFci(int num) const; // nullptr if out-of-bounds
	void preparePacket(SSRC senderSSRC, const std::vector<RtcpFirFci> &fcis);

	void log() const;
};

struct RTC_CPP_EXPORT RtcpNackPart {
	uint16_t _pid;
	uint16_t _blp;

	uint16_t pid();
	uint16_t blp();

	void setPid(uint16_t pid);
	void setBlp(uint16_t blp);

	std::vector<uint16_t> getSequenceNumbers();
};

struct RTC_CPP_EXPORT RtcpNack {
	RtcpFbHeader header;
	RtcpNackPart parts[1];

	[[nodiscard]] static unsigned int Size(unsigned int discreteSeqNoCount);

	[[nodiscard]] unsigned int getSeqNoCount();

	void preparePacket(SSRC ssrc, unsigned int discreteSeqNoCount);

	/**
	 * Add a packet to the list of missing packets.
	 * @param fciCount The number of FCI fields that are present in this packet.
	 *                  Let the number start at zero and let this function grow the number.
	 * @param fciPID The seq no of the active FCI. It will be initialized automatically, and will
	 * change automatically.
	 * @param missingPacket The seq no of the missing packet. This will be added to the queue.
	 * @return true if the packet has grown, false otherwise.
	 */
	bool addMissingPacket(unsigned int *fciCount, uint16_t *fciPID, uint16_t missingPacket);
};

// RFC 7728 PAUSE-RESUME message types (4 bits)
enum class RTC_CPP_EXPORT RtcpPauseResumeType : uint8_t {
	Pause = 0,
	Resume = 1,
	Paused = 2,
	Refused = 3,
};

// RFC 7728 FCI entry for PAUSE-RESUME feedback (Section 4)
// Each entry is 8 bytes minimum, optionally followed by Type Specific data.
//
//  0                   1                   2                   3
//  0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
// |                         Target SSRC                           |
// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
// | Type  |  Res  | Parameter Len |           PauseID             |
// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
// :                       Type Specific                           :
// +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
struct RTC_CPP_EXPORT RtcpPauseResumeFci {
	SSRC _targetSsrc;
	uint8_t _typeAndRes;     // Type (4 bits) | Reserved (4 bits)
	uint8_t _parameterLen;   // Length of Type Specific in 32-bit words
	uint16_t _pauseId;
	// Type Specific data follows (variable length, _parameterLen * 4 bytes)

	static constexpr size_t BaseSize = 8; // Fixed part without Type Specific

	[[nodiscard]] SSRC targetSsrc() const;
	[[nodiscard]] RtcpPauseResumeType type() const;
	[[nodiscard]] uint8_t parameterLen() const;
	[[nodiscard]] uint16_t pauseId() const;

	// Size of this FCI entry in bytes (including Type Specific)
	[[nodiscard]] size_t getSize() const;

	// Access Type Specific data (only valid when parameterLen() > 0)
	[[nodiscard]] const uint8_t *typeSpecific() const;
	[[nodiscard]] uint8_t *typeSpecific();

	// For PAUSED messages: get the extended highest RTP sequence number
	// Only valid when type() == Paused and parameterLen() >= 1
	[[nodiscard]] uint32_t extendedHighestSeqNo() const;

	void setTargetSsrc(SSRC ssrc);
	void setType(RtcpPauseResumeType type);
	void setParameterLen(uint8_t len);
	void setPauseId(uint16_t pauseId);

	// For PAUSED messages: set the extended highest RTP sequence number
	// Caller must ensure parameterLen is set to 1 first
	void setExtendedHighestSeqNo(uint32_t seqNo);
};

// RFC 7728 PAUSE-RESUME RTCP feedback packet (PT=205 RTPFB, FMT=9)
// Contains one or more RtcpPauseResumeFci entries.
struct RTC_CPP_EXPORT RtcpPauseResume {
	RtcpFbHeader header;
	RtcpPauseResumeFci _fci[1]; // First FCI entry; additional entries follow in memory

	static constexpr uint8_t PayloadType = 205; // RTPFB
	static constexpr uint8_t FormatType = 9;    // PAUSE-RESUME

	// Size of a packet with the given number of FCI entries (all PAUSE/RESUME/REFUSED = 8 bytes each)
	[[nodiscard]] static size_t SizeWithFciCount(unsigned int count);

	// Size of a packet with a single PAUSED FCI (which includes Type Specific data)
	[[nodiscard]] static size_t SizeWithPausedFci();

	[[nodiscard]] unsigned int getSize() const;

	// Access FCI entries by index
	// Caller must ensure index < number of entries (derived from packet length)
	[[nodiscard]] const RtcpPauseResumeFci *getFci(int index) const;
	[[nodiscard]] RtcpPauseResumeFci *getFci(int index);

	// Prepare a PAUSE-RESUME packet with the given number of basic FCI entries
	// (PAUSE, RESUME, or REFUSED — each 8 bytes, no Type Specific data)
	void preparePacket(SSRC senderSSRC, unsigned int fciCount);

	// Prepare a PAUSE-RESUME packet for a single PAUSED FCI entry
	// (8-byte base + 4-byte extended highest sequence number)
	void preparePausedPacket(SSRC senderSSRC);

	// Construction helpers: build a complete RTCP PAUSE-RESUME packet and return as binary.
	// Each returns a self-contained packet ready to send on the wire.
	[[nodiscard]] static binary BuildPause(SSRC senderSSRC, SSRC targetSSRC, uint16_t pauseId);
	[[nodiscard]] static binary BuildResume(SSRC senderSSRC, SSRC targetSSRC, uint16_t pauseId);
	[[nodiscard]] static binary BuildPaused(SSRC senderSSRC, SSRC targetSSRC, uint16_t pauseId,
	                                        uint32_t extendedHighestSeqNo);
	[[nodiscard]] static binary BuildRefused(SSRC senderSSRC, SSRC targetSSRC, uint16_t pauseId);

	// Parsing helper: validate raw RTCP bytes and return a pointer to the packet struct.
	// Returns nullptr if the data is too small, or has wrong payload type (!=205) or FMT (!=9).
	// The returned pointer aliases the input buffer — caller must keep data alive.
	[[nodiscard]] static const RtcpPauseResume *Parse(const byte *data, size_t size);
  
	void log() const;
};

typedef std::array<char, 4> RtcpAppName;

struct RTC_CPP_EXPORT RtcpApp {
	RtcpHeader header;

	SSRC _ssrc;
	char _name[4];
	char _data[1];

	[[nodiscard]] static size_t SizeWithData(size_t dataLength);

	[[nodiscard]] SSRC ssrc() const;
	[[nodiscard]] uint8_t subtype() const;
	[[nodiscard]] RtcpAppName name() const;
	[[nodiscard]] const char *data() const;
	[[nodiscard]] size_t dataSize() const;

	void preparePacket(SSRC ssrc, const RtcpAppName &name, uint8_t subtype, size_t dataLength);
	void setSSRC(SSRC ssrc);
	void setName(const RtcpAppName &name);

	void log() const;
};

struct RTC_CPP_EXPORT RtpRtx {
	RtpHeader header;

	[[nodiscard]] const char *getBody(size_t totalSize) const;
	[[nodiscard]] char *getBody(size_t totalSize);
	[[nodiscard]] size_t getBodySize(size_t totalSize) const;
	[[nodiscard]] size_t getSize(size_t totalSize) const;
	[[nodiscard]] uint16_t getOriginalSeqNo(size_t totalSize) const;

	// Returns the new size of the packet
	size_t normalizePacket(size_t totalSize, SSRC originalSSRC, uint8_t originalPayloadType);

	size_t copyTo(RtpHeader *dest, size_t totalSize, uint8_t originalPayloadType) const;
};

#pragma pack(pop)

} // namespace rtc

#endif
