// Fuzzes the typed Array accessors (columns/array.h: ColumnArrayT<T>::At and
// ArrayValueView::At, iteration, GetAsColumn) on Array columns deserialized from fuzz bytes.
// At() is the bounds-checked API (it throws ValidationError out of range), so it is called with
// fuzz-chosen row/element indices, in and just past range.
// Input: <selector> <rows> <row index> <element index> <inner index> <column body>.
#include "scripted_socket.h"

#include <clickhouse/columns/array.h>
#include <clickhouse/columns/factory.h>
#include <clickhouse/columns/numeric.h>
#include <clickhouse/columns/string.h>

namespace {

template <typename Nested>
void AccessArray(const clickhouse::ColumnRef& col, size_t i, size_t j, size_t k) {
    auto arr = clickhouse::ColumnArrayT<Nested>::Wrap(col);
    const size_t n = arr->Size();
    for (size_t r = 0; r < n && r < 32; ++r) {
        auto row = arr->At(r);
        for (auto it = row.begin(); it != row.end(); ++it) (void)*it;
        (void)arr->GetAsColumn(r);
    }
    try {
        auto row = arr->At(i);
        auto item = row.At(j);
        if constexpr (std::is_same_v<Nested, clickhouse::ColumnArrayT<clickhouse::ColumnString>>) {
            try { (void)item.At(k); } catch (const std::exception&) {}
            for (auto it = item.begin(); it != item.end(); ++it) (void)*it;
        } else {
            (void)item;
            (void)k;
        }
    } catch (const std::exception&) {
    }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 5) return -1;
    static const char* const kTypes[] = {"Array(UInt64)", "Array(String)",
                                         "Array(Array(String))", "Array(Nullable(UInt8))"};
    const uint8_t sel = data[0] % 4;
    const size_t rows = data[1];
    const size_t i = data[2], j = data[3], k = data[4];
    try {
        clickhouse::ColumnRef col = clickhouse::CreateColumnByType(kTypes[sel]);
        clickhouse::ArrayInput in(data + 5, size - 5);
        if (!col->Load(&in, rows)) return 0;
        switch (sel) {
        case 0: AccessArray<clickhouse::ColumnUInt64>(col, i, j, k); break;
        case 1: AccessArray<clickhouse::ColumnString>(col, i, j, k); break;
        case 2: AccessArray<clickhouse::ColumnArrayT<clickhouse::ColumnString>>(col, i, j, k); break;
        case 3: AccessArray<clickhouse::ColumnNullableT<clickhouse::ColumnUInt8>>(col, i, j, k); break;
        }
    } catch (const std::exception&) {
    }
    return 0;
}
