// Fuzzes column deserialization the way Client::ReadBlock drives it (CreateColumnByType, then
// Column::Load over the wire bytes), plus the accessors applications call on a received column
// that the client path itself doesn't (Slice, GetItem, CloneEmpty+Append, Save).
// Input: <type name>\n <u16 rows (low 10 bits, so at most 1023)> <column body>.
#include "scripted_socket.h"

#include <clickhouse/columns/factory.h>

#include <cstring>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const uint8_t* nl = static_cast<const uint8_t*>(std::memchr(data, '\n', size));
    if (!nl) return -1;
    const std::string type(reinterpret_cast<const char*>(data), nl - data);
    size_t pos = (nl - data) + 1;
    if (size - pos < 2) return -1;
    const size_t rows = (data[pos] | (data[pos + 1] << 8)) & 0x3ff;
    pos += 2;
    try {
        clickhouse::ColumnRef col = clickhouse::CreateColumnByType(type);
        if (!col) return 0;
        clickhouse::ArrayInput in(data + pos, size - pos);
        if (!col->Load(&in, rows)) return 0;
        fuzz::TouchColumn(col);
        const size_t n = col->Size();
        fuzz::TouchColumn(col->Slice(n / 2, n));
        clickhouse::ColumnRef copy = col->CloneEmpty();
        copy->Append(col);
        fuzz::TouchColumn(copy);
        std::vector<uint8_t> out;
        clickhouse::BufferOutput bo(&out);
        col->Save(&bo);
        bo.Flush();
    } catch (const std::exception&) {
    }
    return 0;
}
