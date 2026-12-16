// Fuzzes the ClickHouse native protocol as a client sees it: the input is the server's whole
// byte stream (ServerHello, then the Select response packets: Data, Exception, Progress,
// ProfileInfo, Log, TableColumns, ProfileEvents, EndOfStream...). Reaches ReceiveHello,
// ReceivePacket, ReceiveException, ReadBlock, the type parser, the column factory and every
// column's Load, through the public Client API.
#include "scripted_socket.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    try {
        // The constructor performs the handshake, so it is inside the try.
        clickhouse::Client client(fuzz::ScriptedOptions(),
                                  std::make_unique<fuzz::ScriptedSocketFactory>(data, size));
        (void)client.GetServerInfo();
        client.Select("SELECT 1", [](const clickhouse::Block& block) { fuzz::TouchBlock(block); });
    } catch (const std::exception&) {
    }
    return 0;
}
