// Fuzzes the client with block compression enabled (ClientOptions::SetCompressionMethod), so
// Data packets are read through CompressedInput: header checks, LZ4_decompress_safe,
// ZSTD_decompress, then ReadBlock over the decompressed bytes.
//
// Every compressed frame on the wire starts with a CityHash128 of the frame. That checksum is
// integrity, not authentication: any server can compute it, so a malicious server always sends
// a valid one. A fuzzer can't, so this harness plays the server's framing role. The input is a
// list of chunks:
//   0x00 <u16 len> <bytes>                    raw bytes, sent verbatim (hello, packet headers...)
//   0x01 <method> <u32 original> <u16 len> <payload>
//                                             a compressed frame: the harness writes the hash it
//                                             computes over method|size|original|payload, then
//                                             that header and payload; method/original/payload
//                                             stay fuzz-controlled (bad method, lying sizes,
//                                             corrupt LZ4/ZSTD data all reach the decoder)
//   anything else                             the rest of the input, sent verbatim
#include "scripted_socket.h"

#include <city.h>

#include <cstring>

namespace {

void Put(std::vector<uint8_t>& out, const void* p, size_t n) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    out.insert(out.end(), b, b + n);
}

std::vector<uint8_t> BuildScript(const uint8_t* data, size_t size) {
    std::vector<uint8_t> out;
    size_t pos = 0;
    while (pos < size) {
        const uint8_t tag = data[pos++];
        if (tag == 0x00) {
            if (size - pos < 2) break;
            size_t len = data[pos] | (data[pos + 1] << 8);
            pos += 2;
            if (len > size - pos) len = size - pos;
            Put(out, data + pos, len);
            pos += len;
        } else if (tag == 0x01) {
            if (size - pos < 7) break;
            const uint8_t method = data[pos];
            uint32_t original;
            std::memcpy(&original, data + pos + 1, 4);
            size_t len = data[pos + 5] | (data[pos + 6] << 8);
            pos += 7;
            if (len > size - pos) len = size - pos;
            const uint32_t compressed = static_cast<uint32_t>(len + 9);
            std::vector<uint8_t> frame;
            Put(frame, &method, 1);
            Put(frame, &compressed, 4);
            Put(frame, &original, 4);
            Put(frame, data + pos, len);
            pos += len;
            const clickhouse::cityhash::uint128 hash =
                clickhouse::cityhash::CityHash128(reinterpret_cast<const char*>(frame.data()), frame.size());
            Put(out, &hash, sizeof(hash));
            Put(out, frame.data(), frame.size());
        } else {
            Put(out, data + pos, size - pos);
            break;
        }
    }
    return out;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::vector<uint8_t> script = BuildScript(data, size);
    try {
        clickhouse::Client client(
            fuzz::ScriptedOptions().SetCompressionMethod(clickhouse::CompressionMethod::LZ4),
            std::make_unique<fuzz::ScriptedSocketFactory>(script.data(), script.size()));
        client.Select("SELECT 1", [](const clickhouse::Block& block) { fuzz::TouchBlock(block); });
    } catch (const std::exception&) {
    }
    return 0;
}
