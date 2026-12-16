// Fuzzes the type-name grammar a server sends for every column: types/type_parser.cpp
// (tokenizer, nested AST), columns/factory.cpp and types/types.cpp, under both
// low_cardinality_as_wrapped_column settings.
#include "scripted_socket.h"

#include <clickhouse/columns/factory.h>

#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string type(reinterpret_cast<const char*>(data), size);
    for (bool wrapped : {false, true}) {
        try {
            clickhouse::CreateColumnByTypeSettings settings;
            settings.low_cardinality_as_wrapped_column = wrapped;
            clickhouse::ColumnRef col = clickhouse::CreateColumnByType(type, settings);
            if (!col) continue;
            (void)col->Type()->GetName();
            (void)col->Type()->IsEqual(col->CloneEmpty()->Type());
        } catch (const std::exception&) {
        }
    }
    return 0;
}
