#!/usr/bin/env python3
"""Writes the committed seed corpora under mayhem/<target>/testsuite/ (run once by hand; build.sh
does not need it). Each seed is a byte-exact ClickHouse native-protocol script (server side) or a
column body, following the wire format in clickhouse/client.cpp and clickhouse/columns/*.cpp."""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))


def varint(n):
    out = b""
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out += bytes([b | 0x80])
        else:
            return out + bytes([b])


def s(x):
    x = x.encode() if isinstance(x, str) else x
    return varint(len(x)) + x


def u64(*v):
    return b"".join(struct.pack("<Q", x) for x in v)


def u32(*v):
    return b"".join(struct.pack("<I", x) for x in v)


def hello(rev):
    h = varint(0) + s("CH") + varint(23) + varint(8) + varint(rev)
    if rev >= 54058:
        h += s("UTC")
    if rev >= 54372:
        h += s("srv")
    if rev >= 54401:
        h += varint(1)
    return h


def block(rev, cols, rows):
    b = b""
    if rev >= 51903:
        b += varint(1) + b"\x00" + varint(2) + struct.pack("<i", -1) + varint(0)
    b += varint(len(cols)) + varint(rows)
    for name, typ, body in cols:
        b += s(name) + s(typ)
        if rev >= 54454:
            b += b"\x00"
        b += body
    return b


def data_packet(rev, cols, rows):
    p = varint(1)
    if rev >= 50264:
        p += s("")
    return p + block(rev, cols, rows)


def exception(code=60, name="DB::Exception", text="Table t doesn't exist", nested=0):
    return varint(2) + struct.pack("<i", code) + s(name) + s(text) + s("") + bytes([nested])


EOS = varint(5)

COL_U8 = ("c", "UInt8", b"\x07\x09")
COL_STR = ("s", "String", s("hi") + s("abc"))
COL_ARR = ("a", "Array(UInt64)", u64(1, 3) + u64(10, 20, 30))
COL_NSTR = ("n", "Nullable(String)", b"\x00\x01" + s("x") + s(""))
COL_TUP = ("t", "Tuple(UInt8, String)", b"\x01\x02" + s("p") + s("q"))
COL_MAP = ("m", "Map(String, UInt64)", u64(1, 2) + s("k1") + s("k2") + u64(5, 6))
COL_DT64 = ("d", "DateTime64(3, 'UTC')", u64(1700000000000, 1700000000001))
COL_LC = ("l", "LowCardinality(String)",
          u64(1) + u64((1 << 9) | (1 << 10)) + u64(2) + s("") + s("lc") + u64(2) + b"\x01\x00")


def lz4_literals(data):
    """An LZ4 block holding only literals (one final sequence)."""
    n = len(data)
    if n < 15:
        return bytes([n << 4]) + data
    out = bytes([0xF0])
    n -= 15
    while n >= 255:
        out += b"\xff"
        n -= 255
    return out + bytes([n]) + data


def zstd_raw(data):
    """A ZSTD frame with one raw block (single segment, 1-byte content size)."""
    assert len(data) < 256
    hdr = struct.pack("<I", 0xFD2FB528) + b"\x20" + bytes([len(data)])
    bh = (len(data) << 3) | 1
    return hdr + bh.to_bytes(3, "little") + data


def chunk_raw(b):
    return b"\x00" + struct.pack("<H", len(b)) + b


def chunk_frame(method, original, payload):
    return b"\x01" + bytes([method]) + u32(original) + struct.pack("<H", len(payload)) + payload


def write(target, name, data):
    d = os.path.join(ROOT, target.replace("_", "-"), "testsuite")
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, name), "wb") as f:
        f.write(data)


def main():
    R1, R2, R3 = 50000, 54401, 54459
    sel = "client_select"
    write(sel, "u8_rev50000", hello(R1) + data_packet(R1, [COL_U8], 2) + EOS)
    write(sel, "mixed_rev54401", hello(R2) + data_packet(R2, [COL_STR, COL_ARR, COL_NSTR], 2) + EOS)
    write(sel, "nested_rev54459", hello(R3) + data_packet(R3, [COL_TUP, COL_MAP, COL_DT64, COL_LC], 2) + EOS)
    write(sel, "exception_rev54401", hello(R2) + exception())
    write(sel, "exception_in_hello", exception(code=516, name="DB::Exception", text="auth failed"))
    write(sel, "nested_exception_rev50000", hello(R1) + exception(nested=1) + exception())

    comp = "client_select_compressed"
    blk = block(R2, [COL_STR, COL_ARR], 2)
    write(comp, "lz4_rev54401", chunk_raw(hello(R2) + varint(1) + s("")) +
          chunk_frame(0x82, len(blk), lz4_literals(blk)) + chunk_raw(EOS))
    write(comp, "zstd_rev54401", chunk_raw(hello(R2) + varint(1) + s("")) +
          chunk_frame(0x90, len(blk), zstd_raw(blk)) + chunk_raw(EOS))
    blk3 = block(R3, [COL_TUP, COL_LC], 2)
    write(comp, "lz4_rev54459", chunk_raw(hello(R3) + varint(1) + s("")) +
          chunk_frame(0x82, len(blk3), lz4_literals(blk3)) + chunk_raw(EOS))

    ins = "client_insert"
    sample = data_packet(R2, [("id", "UInt64", b""), ("name", "String", b"")], 0)
    write(ins, "insert_rev54401", b"\x00" + hello(R2) + sample + EOS)
    write(ins, "begin_insert_rev54401", b"\x01" + hello(R2) + sample + EOS)
    write(ins, "insert_exception_rev50000", b"\x00" + hello(R1) + exception())
    sample3 = data_packet(R3, [("id", "UInt64", b""), ("name", "String", b"")], 0)
    write(ins, "begin_insert_rev54459", b"\x01" + hello(R3) + sample3 + EOS)

    cl = "column_load"
    for i, (_, typ, body) in enumerate([COL_U8, COL_STR, COL_ARR, COL_NSTR, COL_TUP, COL_MAP, COL_DT64, COL_LC]):
        write(cl, "col%02d" % i, typ.encode() + b"\n" + struct.pack("<H", 2) + body)
    write(cl, "fixedstring", b"FixedString(3)\n" + struct.pack("<H", 2) + b"abcdef")
    write(cl, "decimal", b"Decimal(9, 2)\n" + struct.pack("<H", 2) + struct.pack("<ii", 12345, -1))
    write(cl, "enum8", b"Enum8('a' = 1, 'b' = 2)\n" + struct.pack("<H", 2) + b"\x01\x02")
    write(cl, "uuid", b"UUID\n" + struct.pack("<H", 1) + bytes(range(16)))
    write(cl, "ipv6", b"IPv6\n" + struct.pack("<H", 1) + bytes(range(16)))

    ct = "create_column_by_type"
    for i, t in enumerate([
        "UInt8", "Nullable(String)", "Array(Array(Nullable(Int32)))", "Tuple(a UInt8, b String)",
        "Map(String, Array(UInt64))", "LowCardinality(Nullable(String))", "Decimal(38, 10)",
        "DateTime64(6, 'Europe/Moscow')", "Enum16('x' = -1, 'y' = 300)", "FixedString(16)",
        "SimpleAggregateFunction(sum, UInt64)", "Point", "MultiPolygon", "Int128", "IPv4",
        "Nested(a UInt8, b String)", "Date32", "Bool", "JSON", "Nothing",
    ]):
        write(ct, "type%02d" % i, t.encode())

    ar = "column_array_access"
    write(ar, "u64", b"\x00\x02\x01\x01\x00" + u64(1, 3) + u64(10, 20, 30))
    write(ar, "string", b"\x01\x02\x01\x02\x00" + u64(1, 3) + s("a") + s("bb") + s("ccc"))
    write(ar, "array_array_string", b"\x02\x02\x01\x00\x01" + u64(1, 2) + u64(2, 3) + s("a") + s("bb") + s("ccc"))
    write(ar, "nullable_u8", b"\x03\x02\x01\x01\x00" + u64(1, 3) + b"\x00\x01\x00" + b"\x05\x06\x07")


if __name__ == "__main__":
    sys.exit(main())
