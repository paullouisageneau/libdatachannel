/**
 * Copyright (c) 2019 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include <chrono>
#include <iostream>
#include <thread>

#include "test.hpp"
#include <rtc/rtc.hpp>

using namespace std;
using namespace chrono_literals;

using chrono::duration_cast;
using chrono::milliseconds;
using chrono::seconds;
using chrono::steady_clock;

TestResult test_certificate_small_thread_pool();
TestResult test_connectivity();
TestResult test_connectivity_fail_on_wrong_fingerprint();
TestResult test_remote_candidate_after_close();
TestResult test_dtls_startup_after_remote_description();
#if !defined(_WIN32)
TestResult test_dtls_handshake_loss();
TestResult test_dtls_handshake_idle();
TestResult test_dtls_srtp_handshake_loss();
#endif
TestResult test_pem();
TestResult test_negotiated();
TestResult test_reliability();
TestResult test_datachannel_receive_queue_close();
TestResult test_simulcast_sdp_generation();
TestResult test_simulcast_sdp_parsing();
TestResult test_turn_connectivity();
TestResult test_track();
TestResult test_video_layers_allocation();
TestResult test_pause_resume_packets();
TestResult test_pause_resume_handler();
TestResult test_pause_resume_requester();
TestResult test_pause_resume_chain();
TestResult test_pause_resume_sdp();
TestResult test_pause_resume_offer_yes_answer_yes();
TestResult test_pause_resume_offer_yes_answer_no();
TestResult test_fir_sdp();
TestResult test_fir_offer_yes_answer_yes();
TestResult test_rtx_attribute();
TestResult test_rtx_description_addrtx();
TestResult test_rtx_description_addrtx_no_audio();
TestResult test_rtx_dropped_packet();
TestResult test_rtx_multi_codec();
TestResult test_rtcp_app_single_packet();
TestResult test_rtcp_app_compound_packet();
TestResult test_rtcp_app_empty_data();
TestResult test_rtcp_app_send();
TestResult test_rtcp_app_multiple_in_compound();
TestResult test_rtcp_app_integration();
TestResult test_rtcp_sdes_chunk_count();
TestResult test_rtcp_sdes_oversized();
TestResult test_rtcp_report_block_bounds();
TestResult test_rtcp_sdes_media();
TestResult test_track_frame_order();
TestResult test_datachannel_message_order();
TestResult test_depacketizer_loss_vp8();
TestResult test_depacketizer_loss_vp9();
TestResult test_depacketizer_loss_av1();
TestResult test_depacketizer_loss_h264();
TestResult test_depacketizer_loss_h265();
TestResult test_depacketizer_loss_opus();
TestResult test_depacketizer_malformed_vp8();
TestResult test_depacketizer_malformed_vp9();
TestResult test_depacketizer_malformed_av1();
TestResult test_depacketizer_malformed_h264();
TestResult test_depacketizer_malformed_h265();
TestResult test_depacketizer_malformed_opus();
TestResult test_capi_connectivity();
TestResult test_capi_track();
TestResult test_websocket();
TestResult test_websocketserver();
TestResult test_websocket_receive_queue_close();
TestResult test_websocket_reopen();
TestResult test_websocketserver_tls_concurrent_send_recv();
TestResult test_capi_websocketserver();
TestResult test_websocket_frame_length();
TestResult test_websocket_large_message();
TestResult test_websocket_handshake_limit();
size_t benchmark(chrono::milliseconds duration);

void test_benchmark() {
	size_t goodput = benchmark(10s);

	if (goodput == 0)
		throw runtime_error("No data received");

	const size_t threshold = 1000; // 1 MB/s;
	if (goodput < threshold)
		throw runtime_error("Goodput is too low");
}

TestResult test_cleanup() {
	try {
		// Every created object must have been destroyed, otherwise the wait will block
		if (rtc::Cleanup().wait_for(10s) == future_status::timeout)
			return TestResult(false, "timeout");
		return TestResult(true);
	} catch (const exception &e) {
		return TestResult(false, e.what());
	}
}

TestResult test_capi_cleanup() {
	try {
		rtcCleanup();
		return TestResult(true);
	} catch (const exception &e) {
		return TestResult(false, e.what());
	}
}

TestResult test_capi_media_interceptor_one_track();
TestResult test_capi_media_interceptor_two_tracks();
TestResult test_capi_cleanup_live_callbacks();

static const vector<Test> tests = {
    // C++ API tests
    Test("Certificate generation with small thread pool", test_certificate_small_thread_pool),
    Test("DTLS startup after remote description", test_dtls_startup_after_remote_description),
    Test("WebRTC connectivity", test_connectivity),
    Test("WebRTC broken fingerprint", test_connectivity_fail_on_wrong_fingerprint),
    Test("WebRTC remote candidate after close", test_remote_candidate_after_close),
#if !defined(_WIN32)
    Test("DTLS handshake under packet loss", test_dtls_handshake_loss),
    Test("DTLS handshake while waiting for the peer", test_dtls_handshake_idle),
#if RTC_ENABLE_MEDIA
    Test("DTLS-SRTP handshake under packet loss", test_dtls_srtp_handshake_loss),
#endif
#endif
    Test("pem", test_pem),
    // TODO: Temporarily disabled as the Open Relay TURN server is unreliable
    // Test("WebRTC TURN connectivity", test_turn_connectivity),
    Test("WebRTC negotiated DataChannel", test_negotiated),
    Test("WebRTC reliability mode", test_reliability),
    Test("DataChannel receive queue release on close", test_datachannel_receive_queue_close),
    Test("WebRTC simulcast SDP generation", test_simulcast_sdp_generation),
    Test("WebRTC simulcast SDP parsing", test_simulcast_sdp_parsing),
#if RTC_ENABLE_MEDIA
    Test("WebRTC track", test_track),
    Test("WebRTC video layers allocation", test_video_layers_allocation),
    Test("RFC 7728 pause/resume packets", test_pause_resume_packets),
    Test("RFC 7728 pause/resume handler", test_pause_resume_handler),
    Test("RFC 7728 pause/resume requester", test_pause_resume_requester),
    Test("RFC 7728 pause/resume chain", test_pause_resume_chain),
    Test("RFC 7728 pause/resume basic parse", test_pause_resume_sdp),
    Test("RFC 7728 pause/resume offer yes / answer yes", test_pause_resume_offer_yes_answer_yes),
    Test("RFC 7728 pause/resume offer yes / answer no", test_pause_resume_offer_yes_answer_no),
    Test("RTX Description::addRtx", test_rtx_description_addrtx),
    Test("RTX Description::addRtx audio=false", test_rtx_description_addrtx_no_audio),
    Test("RTX negotiation fallback", test_rtx_attribute),
    Test("RTX dropped packet recovery", test_rtx_dropped_packet),
    Test("RTX multi-codec PT mapping", test_rtx_multi_codec),
    Test("FIR SDP parsing", test_fir_sdp),
    Test("FIR offer answer handling", test_fir_offer_yes_answer_yes),
    Test("RTCP APP single packet", test_rtcp_app_single_packet),
    Test("RTCP APP compound packet", test_rtcp_app_compound_packet),
    Test("RTCP APP empty data", test_rtcp_app_empty_data),
    Test("RTCP APP send", test_rtcp_app_send),
    Test("RTCP APP multiple in compound", test_rtcp_app_multiple_in_compound),
    Test("RTCP APP integration", test_rtcp_app_integration),
    Test("RTCP SDES chunk count", test_rtcp_sdes_chunk_count),
    Test("RTCP SDES oversized packet", test_rtcp_sdes_oversized),
    Test("RTCP report block bounds", test_rtcp_report_block_bounds),
    Test("RTCP SDES with media flowing", test_rtcp_sdes_media),
    Test("Track frame delivery order", test_track_frame_order),
    Test("DataChannel message delivery order", test_datachannel_message_order),
    Test("VP8 depacketizer under packet loss", test_depacketizer_loss_vp8),
    Test("VP9 depacketizer under packet loss", test_depacketizer_loss_vp9),
    Test("AV1 depacketizer under packet loss", test_depacketizer_loss_av1),
    Test("H264 depacketizer under packet loss", test_depacketizer_loss_h264),
    Test("H265 depacketizer under packet loss", test_depacketizer_loss_h265),
    Test("Opus depacketizer under packet loss", test_depacketizer_loss_opus),
    Test("VP8 depacketizer with malformed packets", test_depacketizer_malformed_vp8),
    Test("VP9 depacketizer with malformed packets", test_depacketizer_malformed_vp9),
    Test("AV1 depacketizer with malformed packets", test_depacketizer_malformed_av1),
    Test("H264 depacketizer with malformed packets", test_depacketizer_malformed_h264),
    Test("H265 depacketizer with malformed packets", test_depacketizer_malformed_h265),
    Test("Opus depacketizer with malformed packets", test_depacketizer_malformed_opus),
#endif
#if RTC_ENABLE_WEBSOCKET
    // TODO: Temporarily disabled as the echo service is unreliable
    // Test("WebSocket", test_websocket),
    Test("WebSocketServer", test_websocketserver),
    Test("WebSocket receive queue release on close", test_websocket_receive_queue_close),
    Test("WebSocket reopening", test_websocket_reopen),
    Test("WebSocketServer TLS concurrent send and receive",
         test_websocketserver_tls_concurrent_send_recv),
    Test("WebSocket frame length validation", test_websocket_frame_length),
    Test("WebSocket large message", test_websocket_large_message),
    Test("WebSocket handshake size limit", test_websocket_handshake_limit),
#endif
    Test("Cleanup", test_cleanup),
    // C API tests
    Test("WebRTC C API connectivity", test_capi_connectivity),
#if RTC_ENABLE_MEDIA
    Test("WebRTC C API track", test_capi_track),
#endif
#if RTC_ENABLE_WEBSOCKET
    Test("WebSocketServer C API", test_capi_websocketserver),
#endif
    Test("C API cleanup", test_capi_cleanup),
#if RTC_ENABLE_MEDIA
    Test("C API media interceptor", test_capi_media_interceptor_one_track),
    // On a build without the fix, this one crashes the runner: keep it after the one-track test
    Test("C API media interceptor with two tracks", test_capi_media_interceptor_two_tracks),
#endif
    // Last: on failure, a deadlocked rtcCleanup() keeps the C API locked
    Test("C API cleanup with live callbacks", test_capi_cleanup_live_callbacks),
};

int main(int argc, char **argv) {
	rtc::SetThreadPoolSize(4);

	int success_tests = 0;
	int failed_tests = 0;
	steady_clock::time_point startTime, endTime;

	startTime = steady_clock::now();

	for (auto test : tests) {
		auto res = test.run();
		if (res.success) {
			success_tests++;
		} else {
			failed_tests++;
		}
	}

	endTime = steady_clock::now();

	auto durationMs = duration_cast<milliseconds>(endTime - startTime);
	auto durationS = duration_cast<seconds>(endTime - startTime);
	cout << "Finished " << success_tests + failed_tests << " tests in " << durationS.count()
	     << "s (" << durationMs.count() << " ms). Succeeded: " << success_tests
	     << ". Failed: " << failed_tests << "." << endl;

	/*
	    // Benchmark
	    try {
	        cout << endl << "*** Running WebRTC benchmark..." << endl;
	        test_benchmark();
	        cout << "*** Finished WebRTC benchmark" << endl;
	    } catch (const exception &e) {
	        cerr << "WebRTC benchmark failed: " << e.what() << endl;
	        std::this_thread::sleep_for(2s);
	        return -1;
	    }
	*/
	return 0;
}
