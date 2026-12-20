#pragma once

#include <cstddef>
#include <cstdint>

namespace treadpod {

enum class WriteStatus { Ok, WouldBlock, Failed };

struct WriteResult {
    WriteStatus status = WriteStatus::Failed;
    size_t written = 0;
};

struct HttpStreamMetrics {
    size_t bytesSent = 0;
    uint32_t chunksSent = 0;
    uint32_t shortWrites = 0;
    bool failed = false;
    bool timedOut = false;
};

// Writes raw bytes using non-blocking callback with bounded no-progress and overall deadlines.
// Callback signature: WriteResult(const char* data, size_t len)
// Now signature: uint64_t() returning monotonic ms
// Yield signature: void() called briefly on WouldBlock
template <typename WriteFn, typename NowFn, typename YieldFn>
bool writeAllBounded(const char* data, size_t len, uint64_t startMs, uint64_t idleTimeoutMs,
                     uint64_t totalTimeoutMs, WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn,
                     HttpStreamMetrics& metrics) {
    if (len == 0) {
        return true;
    }
    size_t offset = 0;
    uint64_t lastProgressMs = nowFn();
    while (offset < len) {
        const WriteResult res = writeFn(data + offset, len - offset);
        if (res.status == WriteStatus::Ok) {
            if (res.written == 0) {
                metrics.failed = true;
                return false;
            }
            if (res.written < len - offset) {
                ++metrics.shortWrites;
            }
            offset += res.written;
            metrics.bytesSent += res.written;
            lastProgressMs = nowFn();
            if (offset < len && (nowFn() - startMs) >= totalTimeoutMs) {
                metrics.timedOut = true;
                metrics.failed = true;
                return false;
            }
            continue;
        }
        if (res.status == WriteStatus::WouldBlock) {
            const uint64_t now = nowFn();
            if ((now - lastProgressMs) >= idleTimeoutMs || (now - startMs) >= totalTimeoutMs) {
                metrics.timedOut = true;
                metrics.failed = true;
                return false;
            }
            yieldFn();
            continue;
        }
        metrics.failed = true;
        return false;
    }
    return true;
}

// Buffers payload inside caller-supplied scratch memory and emits complete HTTP/1.1 chunks.
// Layout inside buffer: [kHeaderReserve bytes reserved][payload bytes][2 bytes reserved for "\r\n"].
// Zero heap allocations.
class ChunkedWriter {
public:
    static constexpr size_t kHeaderReserve = 10;  // Up to 8 hex digits + "\r\n"
    static constexpr size_t kFooterReserve = 2;   // "\r\n"
    static constexpr size_t kMinBufferSize = kHeaderReserve + kFooterReserve + 16;

    ChunkedWriter(char* buffer, size_t capacity, uint64_t startMs, uint64_t idleTimeoutMs = 2000,
                  uint64_t totalTimeoutMs = 8000);

    size_t maxPayload() const { return capacity_ - kHeaderReserve - kFooterReserve; }
    bool ok() const { return !metrics_.failed && !finished_; }
    bool failed() const { return metrics_.failed; }
    const HttpStreamMetrics& metrics() const { return metrics_; }

    // Appends bytes to the chunk buffer, flushing chunks as needed.
    // Returns false immediately if a write fails or times out.
    template <typename WriteFn, typename NowFn, typename YieldFn>
    bool write(const char* data, size_t len, WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn) {
        if (metrics_.failed || finished_) {
            return false;
        }
        size_t offset = 0;
        const size_t maxChunk = maxPayload();
        while (offset < len) {
            const size_t space = maxChunk - used_;
            const size_t take = (len - offset < space) ? (len - offset) : space;
            if (take > 0) {
                copyBytes(buffer_ + kHeaderReserve + used_, data + offset, take);
                used_ += take;
                offset += take;
            }
            if (used_ == maxChunk) {
                if (!flush(writeFn, nowFn, yieldFn)) {
                    return false;
                }
            }
        }
        return true;
    }

    template <typename WriteFn, typename NowFn, typename YieldFn>
    bool flush(WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn) {
        if (metrics_.failed || finished_) {
            return false;
        }
        if (used_ == 0) {
            return true;
        }
        const size_t headerLen = formatChunkHeader(used_, buffer_, kHeaderReserve);
        // Header is right-aligned right before payload so one contiguous write emits header+payload+CRLF.
        char* frameStart = buffer_ + (kHeaderReserve - headerLen);
        buffer_[kHeaderReserve + used_] = '\r';
        buffer_[kHeaderReserve + used_ + 1] = '\n';
        const size_t frameLen = headerLen + used_ + kFooterReserve;
        used_ = 0;
        if (!writeAllBounded(frameStart, frameLen, startMs_, idleTimeoutMs_, totalTimeoutMs_,
                             writeFn, nowFn, yieldFn, metrics_)) {
            return false;
        }
        ++metrics_.chunksSent;
        return true;
    }

    // Flushes any buffered bytes and emits the single "0\r\n\r\n" terminator only on success.
    template <typename WriteFn, typename NowFn, typename YieldFn>
    bool finish(WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn) {
        if (metrics_.failed || finished_) {
            return false;
        }
        if (!flush(writeFn, nowFn, yieldFn)) {
            return false;
        }
        static constexpr char kTerminator[] = "0\r\n\r\n";
        if (!writeAllBounded(kTerminator, sizeof(kTerminator) - 1, startMs_, idleTimeoutMs_,
                             totalTimeoutMs_, writeFn, nowFn, yieldFn, metrics_)) {
            return false;
        }
        finished_ = true;
        return true;
    }

private:
    static void copyBytes(char* dst, const char* src, size_t len);
    static size_t formatChunkHeader(size_t payloadLen, char* reserveBuf, size_t reserveSize);

    char* buffer_;
    size_t capacity_;
    size_t used_ = 0;
    uint64_t startMs_;
    uint64_t idleTimeoutMs_;
    uint64_t totalTimeoutMs_;
    HttpStreamMetrics metrics_{};
    bool finished_ = false;
};

struct LogTailPlan {
    size_t offset = 0;
    size_t linesFound = 0;
};

// Scans a file backwards in fixed blocks using caller-supplied scratch memory.
// Counts complete non-empty lines ending in '\n' (ignoring a trailing partial line without '\n').
// ReadFn signature: size_t(size_t offset, char* buf, size_t len) returning bytes read.
template <typename ReadFn>
LogTailPlan findLogTailOffset(size_t fileSize, size_t linesNeeded, char* scratch, size_t scratchSize,
                              ReadFn&& readFn) {
    if (fileSize == 0 || linesNeeded == 0 || scratchSize == 0) {
        return {fileSize, 0};
    }

    size_t pos = fileSize;
    size_t linesFound = 0;
    bool inLine = false;
    bool seenNewline = false;  // Ignores any trailing partial bytes after the final '\n'.

    while (pos > 0) {
        const size_t chunk = pos < scratchSize ? pos : scratchSize;
        pos -= chunk;
        const size_t got = readFn(pos, scratch, chunk);
        if (got != chunk) {
            return {pos + chunk, linesFound};
        }
        for (size_t i = got; i > 0; --i) {
            const char ch = scratch[i - 1];
            if (ch == '\n') {
                if (!seenNewline) {
                    seenNewline = true;
                } else if (inLine) {
                    ++linesFound;
                    inLine = false;
                    if (linesFound == linesNeeded) {
                        return {pos + i, linesFound};
                    }
                }
            } else if (seenNewline) {
                inLine = true;
            }
        }
    }

    if (seenNewline && inLine) {
        ++linesFound;
    }
    return {0, linesFound};
}

// Lightweight structural check to distinguish corrupted checkpoint files from transient OOM parse failures.
bool looksLikeJsonObjectLine(const char* line, size_t len);

// Computes bounded backoff delay in seconds/ms for desktop status polling after consecutive failures.
uint32_t parseByteLimit(const char* text, size_t available);

}  // namespace treadpod
