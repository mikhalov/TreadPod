#include "Treadmill.h"

#include <algorithm>
#include <utility>

namespace treadpod {

void TreadmillCandidates::add(TreadmillCandidate candidate, bool advertisesFe00) {
    const auto& name = candidate.name;
    const bool ksName = name.size() >= 2 && (name[0] == 'K' || name[0] == 'k') &&
                        (name[1] == 'S' || name[1] == 's');
    if (!ksName && !advertisesFe00) {
        return;
    }
    const auto existing = std::find_if(candidates_.begin(), candidates_.end(), [&](const auto& entry) {
        return entry.address == candidate.address;
    });
    if (existing == candidates_.end()) {
        candidates_.push_back(std::move(candidate));
    } else {
        existing->rssi = std::max(existing->rssi, candidate.rssi);
        if (!name.empty()) {
            existing->name = std::move(candidate.name);
        }
    }
}

std::optional<TreadmillCandidate> TreadmillCandidates::takeNext() {
    const auto next = std::max_element(candidates_.begin(), candidates_.end(), [](const auto& a, const auto& b) {
        return a.rssi < b.rssi;
    });
    if (next == candidates_.end()) {
        return std::nullopt;
    }
    auto candidate = std::move(*next);
    candidates_.erase(next);
    return candidate;
}

TreadmillServiceCheck checkTreadmillService(TreadmillService service) {
    if (!service.hasFe00) {
        return TreadmillServiceCheck::NoFe00;
    }
    return service.fe01CanNotify && service.fe02CanWriteWithoutResponse
        ? TreadmillServiceCheck::Accepted : TreadmillServiceCheck::InvalidCharacteristics;
}

std::variant<DiscoverTreadmill, TreadmillAddress> planTreadmillSearch(std::optional<TreadmillAddress> saved) {
    if (saved) {
        return *saved;
    }
    return DiscoverTreadmill{};
}

}  // namespace treadpod
