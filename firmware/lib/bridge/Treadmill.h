#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace treadpod {

struct TreadmillAddress {
    std::array<uint8_t, 6> bytes;  // Most-significant byte first, as displayed.
    uint8_t type;

    bool operator==(const TreadmillAddress& other) const { return bytes == other.bytes && type == other.type; }
};

struct TreadmillCandidate {
    TreadmillAddress address;
    std::string name;
    int rssi;
};

class TreadmillCandidates {
public:
    void add(TreadmillCandidate candidate, bool advertisesFe00);
    std::optional<TreadmillCandidate> takeNext();

private:
    std::vector<TreadmillCandidate> candidates_;
};

struct TreadmillService {
    bool hasFe00;
    bool fe01CanNotify;
    bool fe02CanWriteWithoutResponse;
};

enum class TreadmillServiceCheck { NoFe00, InvalidCharacteristics, Accepted };
TreadmillServiceCheck checkTreadmillService(TreadmillService service);

struct DiscoverTreadmill {};
std::variant<DiscoverTreadmill, TreadmillAddress> planTreadmillSearch(std::optional<TreadmillAddress> saved);

}  // namespace treadpod
