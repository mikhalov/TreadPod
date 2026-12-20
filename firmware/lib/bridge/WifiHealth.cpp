#include "WifiHealth.h"

#include <cctype>
#include <cstring>

namespace treadpod {

void WifiReconnectBackoff::onDown(uint64_t nowMs) {
    if (!down_) {
        down_ = true;
        delayMs_ = kInitialDelayMs;
        nextRetryMs_ = nowMs + delayMs_;
    }
}

void WifiReconnectBackoff::onUp() {
    down_ = false;
    delayMs_ = kInitialDelayMs;
    nextRetryMs_ = 0;
}

bool WifiReconnectBackoff::shouldReconnect(uint64_t nowMs) {
    if (!down_ || nowMs < nextRetryMs_) {
        return false;
    }
    const uint64_t nextDelay = delayMs_ < kMaxDelayMs / 2 ? delayMs_ * 2 : kMaxDelayMs;
    nextRetryMs_ = nowMs + nextDelay;
    delayMs_ = nextDelay;
    return true;
}

bool connectionHeaderRequestsClose(const char* value) {
    if (!value) {
        return false;
    }
    const char* p = value;
    while (*p) {
        while (*p && (std::isspace(static_cast<unsigned char>(*p)) || *p == ',')) {
            ++p;
        }
        const char* start = p;
        while (*p && *p != ',' && !std::isspace(static_cast<unsigned char>(*p))) {
            ++p;
        }
        const size_t len = static_cast<size_t>(p - start);
        if (len == 5 &&
            std::tolower(static_cast<unsigned char>(start[0])) == 'c' &&
            std::tolower(static_cast<unsigned char>(start[1])) == 'l' &&
            std::tolower(static_cast<unsigned char>(start[2])) == 'o' &&
            std::tolower(static_cast<unsigned char>(start[3])) == 's' &&
            std::tolower(static_cast<unsigned char>(start[4])) == 'e') {
            return true;
        }
    }
    return false;
}

}  // namespace treadpod
