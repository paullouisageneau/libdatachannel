#include "rtc/global.hpp"
#include "rtc/description.hpp"
#include "test.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

using namespace rtc;
using namespace std;

namespace {

bool check_attribute(const std::vector<Description::RidAttribute>& attrs, string_view key, string_view value) {
	return std::find_if(attrs.begin(), attrs.end(), [key, value](const Description::RidAttribute& attr) {
		return attr.name() == key && attr.value() == value;
	}) != attrs.end();
}

}

TestResult test_simulcast_sdp_parsing() {
	InitLogger(LogLevel::Debug);

	// Simple
	{
		Description::Video video0("video0");
		video0.parseSdpLine("a=rid:layer0 send");
		video0.parseSdpLine("a=rid:layer1 send");
		video0.parseSdpLine("a=rid:layer2 send");

		const auto rid_list = video0.rids();
		if (rid_list.size() != 3) {
			return {false, "invalid rid list size"};
		}

		const auto& rid0 = rid_list[0];
		if (rid0.rid() != "layer0") {
			return {false, "rid does not have layer0"};
		}
		if (!rid0.attributes().empty()) {
			return {false, "rid layer0 should not have attributes"};
		}

		const auto& rid1 = rid_list[1];
		if (rid1.rid() != "layer1") {
			return {false, "rid does not have layer1"};
		}
		if (!rid1.attributes().empty()) {
			return {false, "rid layer1 should not have attributes"};
		}

		const auto& rid2 = rid_list[2];
		if (rid2.rid() != "layer2") {
			return {false, "rid does not have layer2"};
		}
		if (!rid2.attributes().empty()) {
			return {false, "rid layer2 should not have attributes"};
		}
	}

	// With attributes
	{
		Description::Video video0("video0");
		video0.parseSdpLine("a=rid:layer0 send max-width=1920;max-height=1080;max-fps=60");
		video0.parseSdpLine("a=rid:layer1 send max-height=720;max-fps=20;max-fps=30;max-br=1500000;foo=bar");

		const auto rid_list = video0.rids();
		if (rid_list.size() != 2) {
			return {false, "invalid rid list size"};
		}

		const auto& rid0 = rid_list[0];
		if (rid0.rid() != "layer0") {
			return {false, "rid does not have layer0"};
		}
		const auto& attrs0 = rid0.attributes();
		if (attrs0.size() != 3 ||
			!check_attribute(attrs0, "max-width", "1920") ||
			!check_attribute(attrs0, "max-height", "1080") ||
			!check_attribute(attrs0, "max-fps", "60")) {
			return {false, "rid layer0 has invalid attributes"};
		}

		const auto& rid1 = rid_list[1];
		if (rid1.rid() != "layer1") {
			return {false, "rid does not have layer1"};
		}
		const auto& attrs1 = rid1.attributes();
		if (attrs1.size() != 4 ||
			!check_attribute(attrs1, "max-height", "720") ||
			!check_attribute(attrs1, "max-fps", "30") ||
			!check_attribute(attrs1, "max-br", "1500000") ||
			!check_attribute(attrs1, "foo", "bar")) {
			return {false, "rid layer1 has invalid attributes"};
		}
	}

	// Duplicate attributes: the last value wins and the first position is kept
	{
		Description::Video video0("video0");
		video0.parseSdpLine("a=rid:layer0 send foo=1;max-fps=20;foo=2;bar=3;max-fps=030");

		const auto rid_list = video0.rids();
		if (rid_list.size() != 1) {
			return {false, "invalid rid list size"};
		}

		const auto& attrs = rid_list[0].attributes();
		if (attrs.size() != 3 ||
			attrs[0].name() != "foo" || attrs[0].value() != "2" ||
			attrs[1].name() != "max-fps" || attrs[1].value() != "30" ||
			attrs[2].name() != "bar" || attrs[2].value() != "3") {
			return {false, "duplicate rid attributes are not merged properly"};
		}
	}

	// An invalid value is rejected even if a valid duplicate follows
	{
		Description::Video video0("video0");
		bool thrown = false;
		try {
			video0.parseSdpLine("a=rid:layer0 send max-fps=invalid;max-fps=30");
		} catch (const std::invalid_argument &) {
			thrown = true;
		}
		if (!thrown) {
			return {false, "invalid rid attribute value is not rejected"};
		}
	}

	// Many attributes: they are all kept, in order
	{
		const size_t count = 100000;
		string line = "a=rid:layer0 send ";
		for (size_t i = 0; i < count; ++i)
			line += "k" + to_string(i) + "=" + to_string(i) + ";";

		Description::Video video0("video0");
		video0.parseSdpLine(line);

		const auto rid_list = video0.rids();
		if (rid_list.size() != 1 || rid_list[0].attributes().size() != count) {
			return {false, "rid with many attributes is not parsed properly"};
		}
		const auto& attrs = rid_list[0].attributes();
		for (size_t i = 0; i < count; ++i) {
			if (attrs[i].name() != "k" + to_string(i) || attrs[i].value() != to_string(i)) {
				return {false, "rid attributes are not in order"};
			}
		}
	}

	return {true};
}
