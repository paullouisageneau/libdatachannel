/**
 * Copyright (c) 2026
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */

#include "certificate.hpp"
#include "common.hpp"

#include "impl/certificate.hpp"

namespace rtc {

Certificate::Certificate(impl_ptr<impl::Certificate> impl)
    : CheshireCat<impl::Certificate>(std::move(impl)) {}

Certificate::~Certificate() {}

CertificateFingerprint Certificate::fingerprint() const { return impl()->fingerprint(); }

} // namespace rtc
