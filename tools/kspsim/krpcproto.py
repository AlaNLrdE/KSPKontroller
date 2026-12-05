"""The kRPC 0.7 wire messages (KRPC.proto, protocol version 1) in the standard library only.

kspsim used the krpc Python package's generated ``KRPC_pb2`` (google.protobuf). This module replaces it with a
small schema-driven proto3 codec that offers the same subset of the generated API the stand-in uses (keyword
constructors, ``SerializeToString``/``ParseFromString``, repeated ``add``/``append``/``extend``, ``HasField``,
``CopyFrom`` and the enum constants), so kspsim runs with a bare ``python3`` (the Raspberry Pi has no
krpc/protobuf packages). The field numbers are KRPC.proto's; ``test_kspsim`` checks byte equality with the
generated classes and drives this server with the stock krpc client.

    from .krpcproto import K
    K.Response(results=[K.ProcedureResult(value=b"\\x01")]).SerializeToString()
"""
from __future__ import annotations

import struct

# wire types
VARINT, I64, LEN, I32 = 0, 1, 2, 5


def _varint(n: int) -> bytes:
    if n < 0:
        n += 1 << 64  # proto3 int32/int64/enum negatives: ten-byte two's complement
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def _read_varint(data: bytes, i: int) -> tuple[int, int]:
    n = shift = 0
    while True:
        if i >= len(data):
            raise ValueError("truncated varint")
        b = data[i]
        i += 1
        n |= (b & 0x7F) << shift
        if not b & 0x80:
            return n, i
        shift += 7
        if shift > 70:
            raise ValueError("varint too long")


# scalar kinds: (wire type, encode(value) -> bytes, decode(int or bytes) -> value, default)
def _signed(bits: int):
    def dec(n: int) -> int:
        n &= (1 << 64) - 1
        if bits == 32:
            n &= 0xFFFFFFFF
            return n - (1 << 32) if n >> 31 else n
        return n - (1 << 64) if n >> 63 else n
    return dec


_SCALARS = {
    "string": (LEN, lambda v: v.encode("utf-8"), lambda b: bytes(b).decode("utf-8"), ""),
    "bytes": (LEN, lambda v: bytes(v), lambda b: bytes(b), b""),
    "bool": (VARINT, lambda v: _varint(1 if v else 0), lambda n: bool(n), False),
    "uint32": (VARINT, lambda v: _varint(int(v)), lambda n: n & 0xFFFFFFFF, 0),
    "uint64": (VARINT, lambda v: _varint(int(v)), lambda n: n & ((1 << 64) - 1), 0),
    "int32": (VARINT, lambda v: _varint(int(v)), _signed(32), 0),
    "enum": (VARINT, lambda v: _varint(int(v)), _signed(32), 0),
    "float": (I32, lambda v: struct.pack("<f", v), lambda b: struct.unpack("<f", b)[0], 0.0),
}


class Repeated(list):
    """A repeated field: a list; for messages ``add(**fields)`` appends a new element and returns it."""

    def __init__(self, kind):
        super().__init__()
        self._kind = kind

    def add(self, **fields):
        if isinstance(self._kind, str):
            raise TypeError("add() is for repeated message fields")
        item = self._kind(**fields)
        self.append(item)
        return item


class Message:
    """Base of the schema classes below; ``FIELDS`` = {name: (number, kind, repeated)}, kind a scalar name or a
    Message subclass (resolved lazily by name for forward references)."""

    FIELDS: dict = {}

    def __init__(self, **fields) -> None:
        object.__setattr__(self, "_values", {})
        object.__setattr__(self, "_present", set())
        for name, value in fields.items():
            if name not in self.FIELDS:
                raise TypeError("%s has no field %r" % (type(self).__name__, name))
            _, kind, repeated = self._field(name)
            if repeated:
                getattr(self, name).extend(value)
            elif isinstance(kind, type):
                getattr(self, name).CopyFrom(value)
            else:
                setattr(self, name, value)

    @classmethod
    def _field(cls, name: str):
        number, kind, repeated = cls.FIELDS[name]
        if isinstance(kind, str) and kind not in _SCALARS:
            kind = globals()[kind]
        return number, kind, repeated

    def __getattr__(self, name: str):
        if name.startswith("_") or name not in self.FIELDS:
            raise AttributeError(name)
        _, kind, repeated = self._field(name)
        values = self._values
        if name not in values:
            if repeated:
                values[name] = Repeated(kind)
            elif isinstance(kind, type):
                values[name] = kind()
            else:
                return _SCALARS[kind][3]
        return values[name]

    def __setattr__(self, name: str, value) -> None:
        if name not in self.FIELDS:
            raise AttributeError("%s has no field %r" % (type(self).__name__, name))
        _, kind, repeated = self._field(name)
        if repeated or isinstance(kind, type):
            raise AttributeError("assign to a scalar field only (use CopyFrom / add)")
        self._values[name] = value

    def HasField(self, name: str) -> bool:  # noqa: N802 - the generated API's name
        _, kind, _ = self._field(name)
        sub = self._values.get(name)
        return isinstance(kind, type) and sub is not None and (name in self._present or bool(sub.SerializeToString()))

    def CopyFrom(self, other: "Message") -> None:  # noqa: N802
        self._values.clear()
        self._present.clear()
        self.ParseFromString(other.SerializeToString())

    def __eq__(self, other) -> bool:
        return type(other) is type(self) and other.SerializeToString() == self.SerializeToString()

    def __repr__(self) -> str:
        return "%s(%s)" % (type(self).__name__, ", ".join("%s=%r" % kv for kv in self._values.items()))

    def SerializeToString(self) -> bytes:  # noqa: N802
        out = bytearray()
        for name in sorted(self.FIELDS, key=lambda n: self.FIELDS[n][0]):
            if name not in self._values:
                continue
            number, kind, repeated = self._field(name)
            value = self._values[name]
            if isinstance(kind, type):
                items = value if repeated else [value]
                for item in items:
                    body = item.SerializeToString()
                    if not repeated and not body and name not in self._present and not item._present:
                        continue
                    out += _varint(number << 3 | LEN) + _varint(len(body)) + body
                continue
            wire, enc, _, default = _SCALARS[kind]
            if repeated:
                if not value:
                    continue
                if wire == LEN:
                    for item in value:
                        body = enc(item)
                        out += _varint(number << 3 | LEN) + _varint(len(body)) + body
                else:  # proto3 packs repeated numbers
                    body = b"".join(enc(item) for item in value)
                    out += _varint(number << 3 | LEN) + _varint(len(body)) + body
                continue
            if value == default and not (kind == "float" and str(value) == "-0.0"):
                continue  # proto3: a scalar at its default is not written
            body = enc(value)
            out += _varint(number << 3 | wire) + (_varint(len(body)) + body if wire == LEN else body)
        return bytes(out)

    def ParseFromString(self, data: bytes) -> int:  # noqa: N802
        by_number = {spec[0]: name for name, spec in self.FIELDS.items()}
        data = bytes(data)
        i = 0
        while i < len(data):
            key, i = _read_varint(data, i)
            number, wire = key >> 3, key & 7
            if wire == VARINT:
                raw, i = _read_varint(data, i)
            elif wire == I64:
                raw, i = data[i:i + 8], i + 8
            elif wire == I32:
                raw, i = data[i:i + 4], i + 4
            elif wire == LEN:
                n, i = _read_varint(data, i)
                raw, i = data[i:i + n], i + n
                if len(raw) != n:
                    raise ValueError("truncated field %d" % number)
            else:
                raise ValueError("unsupported wire type %d" % wire)
            name = by_number.get(number)
            if name is None:
                continue  # unknown fields are skipped, as protobuf does
            _, kind, repeated = self._field(name)
            if isinstance(kind, type):
                if repeated:
                    item = kind()
                    item.ParseFromString(raw)
                    getattr(self, name).append(item)
                else:
                    sub = getattr(self, name)
                    sub.ParseFromString(raw)
                    self._present.add(name)
                continue
            swire, _, dec, _ = _SCALARS[kind]
            if repeated and wire == LEN and swire != LEN:  # packed numbers
                j = 0
                while j < len(raw):
                    if swire == VARINT:
                        n, j = _read_varint(raw, j)
                        getattr(self, name).append(dec(n))
                    else:
                        size = 4 if swire == I32 else 8
                        getattr(self, name).append(dec(raw[j:j + size]))
                        j += size
                continue
            value = dec(raw)
            if repeated:
                getattr(self, name).append(value)
            else:
                self._values[name] = value
        return len(data)


def _message(name: str, fields: dict, enums: dict | None = None) -> type:
    attrs = {"FIELDS": fields}
    for values in (enums or {}).values():
        attrs.update(values)
    return type(name, (Message,), attrs)


GAME_SCENES = dict(SPACE_CENTER=0, FLIGHT=1, TRACKING_STATION=2, EDITOR_VAB=3, EDITOR_SPH=4, MISSION_BUILDER=5,
                   ASTRONAUT_COMPLEX=6, MISSION_CONTROL=7, RESEARCH_AND_DEVELOPMENT=8, ADMINISTRATION=9)
TYPE_CODES = dict(NONE=0, DOUBLE=1, FLOAT=2, SINT32=3, SINT64=4, UINT32=5, UINT64=6, BOOL=7, STRING=8, BYTES=9,
                  CLASS=100, ENUMERATION=101, STRUCT=102, EVENT=200, PROCEDURE_CALL=201, STREAM=202, STATUS=203,
                  SERVICES=204, TUPLE=300, LIST=301, SET=302, DICTIONARY=303)


class K:
    """The KRPC_pb2 names kspsim uses."""
    ConnectionRequest = _message("ConnectionRequest", {
        "type": (1, "enum", False), "client_name": (2, "string", False), "client_identifier": (3, "bytes", False),
        "protocol_version": (4, "uint32", False)}, {"Type": dict(RPC=0, STREAM=1)})
    ConnectionResponse = _message("ConnectionResponse", {
        "status": (1, "enum", False), "message": (2, "string", False), "client_identifier": (3, "bytes", False),
        "protocol_version": (4, "uint32", False)},
        {"Status": dict(OK=0, MALFORMED_MESSAGE=1, TIMEOUT=2, WRONG_TYPE=3, WRONG_PROTOCOL_VERSION=4)})
    Argument = _message("Argument", {"position": (1, "uint32", False), "value": (2, "bytes", False),
                                     "is_null": (3, "bool", False)})
    ProcedureCall = _message("ProcedureCall", {
        "service": (1, "string", False), "procedure": (2, "string", False), "arguments": (3, "Argument", True),
        "service_id": (4, "uint32", False), "procedure_id": (5, "uint32", False)})
    Request = _message("Request", {"calls": (1, "ProcedureCall", True)})
    Error = _message("Error", {"service": (1, "string", False), "name": (2, "string", False),
                               "description": (3, "string", False), "stack_trace": (4, "string", False)})
    ProcedureResult = _message("ProcedureResult", {"error": (1, "Error", False), "value": (2, "bytes", False),
                                                   "is_null": (3, "bool", False)})
    Response = _message("Response", {"error": (1, "Error", False), "results": (2, "ProcedureResult", True)})
    StreamResult = _message("StreamResult", {"id": (1, "uint64", False), "result": (2, "ProcedureResult", False)})
    StreamUpdate = _message("StreamUpdate", {"results": (1, "StreamResult", True)})
    Type = _message("Type", {"code": (1, "enum", False), "service": (2, "string", False), "name": (3, "string", False),
                             "types": (4, "Type", True), "nullable": (5, "bool", False)}, {"TypeCode": TYPE_CODES})
    Parameter = _message("Parameter", {
        "name": (1, "string", False), "type": (2, "Type", False), "default_value": (3, "bytes", False),
        "has_default_value": (5, "bool", False), "default_value_is_null": (6, "bool", False)})
    Procedure = _message("Procedure", {
        "name": (1, "string", False), "parameters": (2, "Parameter", True), "return_type": (3, "Type", False),
        "documentation": (5, "string", False), "game_scenes": (6, "enum", True), "deprecated": (7, "bool", False),
        "deprecated_reason": (8, "string", False)}, {"GameScene": GAME_SCENES})
    Class = _message("Class", {"name": (1, "string", False), "documentation": (2, "string", False)})
    EnumerationValue = _message("EnumerationValue", {"name": (1, "string", False), "value": (2, "int32", False),
                                                     "documentation": (3, "string", False)})
    Enumeration = _message("Enumeration", {"name": (1, "string", False), "values": (2, "EnumerationValue", True),
                                           "documentation": (3, "string", False)})
    Exception = _message("Exception", {"name": (1, "string", False), "documentation": (2, "string", False)})
    Service = _message("Service", {
        "name": (1, "string", False), "procedures": (2, "Procedure", True), "classes": (3, "Class", True),
        "enumerations": (4, "Enumeration", True), "exceptions": (5, "Exception", True),
        "documentation": (6, "string", False)})
    Services = _message("Services", {"services": (1, "Service", True)})
    Status = _message("Status", {"version": (1, "string", False), "protocol_version": (20, "uint32", False)})
    Stream = _message("Stream", {"id": (1, "uint64", False)})
    Tuple = _message("Tuple", {"items": (1, "bytes", True)})
    List = _message("List", {"items": (1, "bytes", True)})


# _field() resolves message kinds by name in this module's globals: publish the classes there.
for _name, _cls in vars(K).items():
    if isinstance(_cls, type) and issubclass(_cls, Message):
        globals()[_name] = _cls
