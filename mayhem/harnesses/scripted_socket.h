// Scripted server for the fuzz harnesses: the fuzz input is what the ClickHouse server sends.
// Same pattern as upstream's ut/client_protocol_ut.cpp (ScriptedSocket/ScriptedSocketFactory):
// a SocketBase whose input stream is the byte script and whose output is discarded into a buffer,
// so the public Client runs its real handshake/packet parser with no network.
#pragma once

#include <clickhouse/base/input.h>
#include <clickhouse/base/output.h>
#include <clickhouse/base/socket.h>
#include <clickhouse/block.h>
#include <clickhouse/client.h>
#include <clickhouse/columns/column.h>

#include <cstdint>
#include <exception>
#include <memory>
#include <vector>

namespace fuzz {

class ScriptedSocket : public clickhouse::SocketBase {
public:
    ScriptedSocket(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    std::unique_ptr<clickhouse::InputStream> makeInputStream() const override {
        return std::make_unique<clickhouse::ArrayInput>(data_, size_);
    }
    std::unique_ptr<clickhouse::OutputStream> makeOutputStream() const override {
        return std::make_unique<clickhouse::BufferOutput>(&written_);
    }

private:
    const uint8_t* data_;
    size_t size_;
    mutable std::vector<uint8_t> written_;
};

// Every (re)connect serves the same script from its start.
class ScriptedSocketFactory : public clickhouse::SocketFactory {
public:
    ScriptedSocketFactory(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    std::unique_ptr<clickhouse::SocketBase> connect(const clickhouse::ClientOptions&,
                                                    const clickhouse::Endpoint&) override {
        return std::make_unique<ScriptedSocket>(data_, size_);
    }
    void sleepFor(const std::chrono::milliseconds&) override {}

private:
    const uint8_t* data_;
    size_t size_;
};

inline clickhouse::ClientOptions ScriptedOptions() {
    return clickhouse::ClientOptions()
        .SetHost("scripted.fuzz")
        .SetPingBeforeQuery(false)
        .SetSendRetries(0);
}

// Read what the application would read out of a received column.
inline void TouchColumn(const clickhouse::ColumnRef& col) {
    if (!col) return;
    (void)col->Type()->GetName();
    const size_t n = col->Size();
    const size_t lim = n < 64 ? n : 64;
    for (size_t i = 0; i < lim; ++i) {
        try {
            (void)col->GetItem(i);
        } catch (const std::exception&) {
        }
    }
}

inline void TouchBlock(const clickhouse::Block& block) {
    for (size_t c = 0; c < block.GetColumnCount(); ++c) {
        (void)block.GetColumnName(c);
        TouchColumn(block[c]);
    }
}

}  // namespace fuzz
