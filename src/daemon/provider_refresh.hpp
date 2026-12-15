//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/provider_refresh.hpp
 * @brief Declares operations to queue and consume daemon refresh requests.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "protocol/package_provider.hpp"

#include <string_view>

namespace statwell {
/// Queue or coalesce a check for an enabled provider in the active daemon instance.
/// Borrow runtime_dir for this call. Throw on missing publication, invalid request or I/O error.
/// Success does not guarantee execution if the daemon stops.
void request_provider_refresh(std::string_view runtime_dir, PackageProvider provider);

/// Borrow the store directory and instance ID on the daemon thread. Return true only
/// after removing the matching request. Invalid entries and I/O failures raise errors.
[[nodiscard]] bool consume_provider_refresh(int directory, PackageProvider provider,
                                            std::string_view instance_id);
} // namespace statwell
