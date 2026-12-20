#include "HttpStream.h"

#include <cstdio>
#include <cstring>

namespace treadpod {

ChunkedWriter::ChunkedWriter(char* buffer, size_t capacity, uint64_t startMs, uint64_t idleTimeoutMs,
                             uint64_t totalTimeoutMs)
    : buffer_(buffer),
      capacity_(capacity),
      startMs_(startMs),
      idleTimeoutMs_(idleTimeoutMs),
      totalTimeoutMs_(totalTimeoutMs) {}

void ChunkedWriter::copyBytes(char* dst, const char* src, size_t len) {
    std::memcpy(dst, src, len);
}

size_t ChunkedWriter::formatChunkHeader(size_t payloadLen, char* reserveBuf, size_t reserveSize) {
    char tmp[12];
    const int n = std::snprintf(tmp, sizeof(tmp), "%lx\r\n", static_cast<unsigned long>(payloadLen));
    if (n <= 0 || static_cast<size_t>(n) > reserveSize) {
        return 0;
    }
    const size_t len = static_cast<size_t>(n);
    std::memcpy(reserveBuf + (reserveSize - len), tmp, len);
    return len;
}

bool looksLikeJsonObjectLine(const char* line, size_t len) {
    if (!line || len < 3 || line[len - 1] != '\n') {
        return false;
    }
    size_t start = 0;
    while (start < len && (line[start] == ' ' || line[start] == '\t')) {
        ++start;
    }
    size_t end = len - 1;
    while (end > start && (line[end - 1] == ' ' || line[end - 1] == '\t' || line[end - 1] == '\r')) {
        --end;
    }
    return end - start >= 2 && line[start] == '{' && line[end - 1] == '}';
}

uint32_t parseByteLimit(const char* text, size_t available) {
    if (!text || *text == '\0') {
        return static_cast<uint32_t>(available);
    }
    size_t value = 0;
    for (const char* p = text; *p; ++p) {
        if (*p < '0' || *p > '9') {
            return static_cast<uint32_t>(available);
        }
        const auto digit = static_cast<size_t>(*p - '0');
        if (digit >= available || value > (available - digit) / 10) {
            return static_cast<uint32_t>(available);
        }
        value = value * 10 + digit;
    }
    return static_cast<uint32_t>(value);
}

}  // namespace treadpod
