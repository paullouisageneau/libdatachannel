/**
 * Copyright (c) 2026 
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#ifndef RTC_CERTIFICATE_H
#define RTC_CERTIFICATE_H

#include "common.hpp"
#include "description.hpp"

namespace rtc {

namespace impl {

class Certificate;

} // namespace impl

class RTC_CPP_EXPORT Certificate final : private CheshireCat<impl::Certificate> {
public:
	Certificate(impl_ptr<impl::Certificate> impl);
	~Certificate() override;

	CertificateFingerprint fingerprint() const;

private:
	using CheshireCat<impl::Certificate>::impl;
};

} // namespace rtc

#endif // RTC_CERTIFICATE_H
