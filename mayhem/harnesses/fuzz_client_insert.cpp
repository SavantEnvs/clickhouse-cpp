// Fuzzes the client's INSERT state machine over a scripted server byte stream: the server's
// sample block (its column types are parsed and matched against the application's block), the
// EndInsert packet loop and the exception paths. The first input byte picks the public API used
// (Client::Insert or BeginInsert/SendInsertBlock/EndInsert); the rest is the server stream.
#include "scripted_socket.h"

#include <clickhouse/columns/numeric.h>
#include <clickhouse/columns/string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) return -1;
    const uint8_t mode = data[0] & 1;
    data++;
    size--;
    try {
        clickhouse::Client client(fuzz::ScriptedOptions(),
                                  std::make_unique<fuzz::ScriptedSocketFactory>(data, size));
        if (mode == 0) {
            auto id = std::make_shared<clickhouse::ColumnUInt64>();
            auto name = std::make_shared<clickhouse::ColumnString>();
            id->Append(1);
            id->Append(7);
            name->Append("one");
            name->Append("seven");
            clickhouse::Block block;
            block.AppendColumn("id", id);
            block.AppendColumn("name", name);
            client.Insert("t", block);
        } else {
            clickhouse::Block sample = client.BeginInsert("INSERT INTO t VALUES", "");
            fuzz::TouchBlock(sample);
            client.SendInsertBlock(sample);
            client.EndInsert();
        }
    } catch (const std::exception&) {
    }
    return 0;
}
