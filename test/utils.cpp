/**
 * Copyright (c) 2026 Paul-Louis Ageneau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "test.hpp"
#include <rtc/utils.hpp>

#include <atomic>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

using namespace rtc;

static_assert(!std::is_copy_constructible_v<synchronized_stored_callback<int>>);
static_assert(!std::is_move_constructible_v<synchronized_stored_callback<int>>);
static_assert(!std::is_copy_assignable_v<synchronized_stored_callback<int>>);
static_assert(!std::is_move_assignable_v<synchronized_stored_callback<int>>);
static_assert(std::is_assignable_v<synchronized_stored_callback<int> &, std::function<void(int)>>);
static_assert(std::is_assignable_v<synchronized_stored_callback<> &, std::nullptr_t>);

TestResult test_synchronized_stored_callback() {
	// Replay stored call when callback is set later
	{
		synchronized_stored_callback<std::string> cb;
		cb("missed");

		std::string received;
		cb = [&](std::string value) { received = std::move(value); };
		if (received != "missed")
			return TestResult(false, "Expected replayed value 'missed', got '" + received + "'");
	}

	// Assigning nullptr clears any stored call
	{
		synchronized_stored_callback<int> cb;
		cb(42);
		cb = nullptr;

		int calls = 0;
		cb = [&](int) { ++calls; };
		if (calls != 0)
			return TestResult(false, "Expected stored call to be cleared by nullptr assignment");
	}

	// Concurrent call / set / reset under contention
	{
		synchronized_stored_callback<int> cb;
		std::atomic<bool> stop{false};
		std::atomic<int> invoked{0};

		std::thread caller([&]() {
			for (int i = 0; !stop.load(std::memory_order_relaxed); ++i)
				cb(i);
		});

		std::thread setter([&]() {
			for (int i = 0; i < 2000; ++i) {
				cb = [&](int) { invoked.fetch_add(1, std::memory_order_relaxed); };
				cb = nullptr;
			}
			stop.store(true, std::memory_order_relaxed);
		});

		setter.join();
		caller.join();

		if (invoked.load() == 0)
			return TestResult(false, "Expected at least one callback invocation");
	}

	return TestResult(true);
}
