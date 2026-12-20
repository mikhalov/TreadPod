#pragma once

#include <cstdint>

namespace treadpod {

// Bounded exponential backoff for STA reconnect attempts while Wi-Fi is down.
class WifiReconnectBackoff {
public:
    static constexpr uint64_t kInitialDelayMs = 10000;
    static constexpr uint64_t kMaxDelayMs = 60000;

    void onDown(uint64_t nowMs);
    void onUp();
    bool shouldReconnect(uint64_t nowMs);
    bool isDown() const { return down_; }
    uint64_t currentDelayMs() const { return delayMs_; }

private:
    bool down_ = false;
    uint64_t delayMs_ = kInitialDelayMs;
    uint64_t nextRetryMs_ = 0;
};

// Returns true when an HTTP Connection header value contains the token "close" (case-insensitive).
bool connectionHeaderRequestsClose(const char* value);

}  // namespace treadpod
