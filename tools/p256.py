#!/usr/bin/env python3
"""ECDSA P-256 / SHA-256 signature verification in pure Python (stdlib only), for signed user consent.

Only verification lives here: the private keys stay in the user's Secure Enclave (agent-bus-handbook
docs/protocol/consent.rst). Public keys are X9.63 uncompressed points (0x04 || X || Y, 65 bytes); signatures
are strict DER ``SEQUENCE { INTEGER r, INTEGER s }``. A high S value is accepted, as in standard ECDSA
(FIPS 186-4): the Secure Enclave does not normalize S. Not constant time, which verification does not need."""
import hashlib

P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff
A = P - 3
B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
G = (0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296,
     0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5)


class InvalidKey(ValueError):
    """The public key is not an uncompressed point on P-256."""


def on_curve(point):
    x, y = point
    return 0 <= x < P and 0 <= y < P and (y * y - (x * x * x + A * x + B)) % P == 0


def decode_point(data):
    """X9.63 uncompressed point bytes -> (x, y) on the curve, else InvalidKey."""
    if not isinstance(data, (bytes, bytearray)) or len(data) != 65 or data[0] != 4:
        raise InvalidKey('public key must be a 65-byte X9.63 uncompressed point (0x04 || X || Y)')
    point = (int.from_bytes(data[1:33], 'big'), int.from_bytes(data[33:], 'big'))
    if not on_curve(point):
        raise InvalidKey('public key is not a point on P-256')
    return point


# Jacobian coordinates (X, Y, Z) represent (X / Z^2, Y / Z^3); Z == 0 is the point at infinity.
def _double(p):
    x, y, z = p
    if not y or not z:
        return (0, 1, 0)
    yy = y * y % P
    s = 4 * x * yy % P
    zz = z * z % P
    m = 3 * (x - zz) * (x + zz) % P  # a = -3
    nx = (m * m - 2 * s) % P
    return (nx, (m * (s - nx) - 8 * yy * yy) % P, 2 * y * z % P)


def _add(p, q):
    if not p[2]:
        return q
    if not q[2]:
        return p
    z1z1, z2z2 = p[2] * p[2] % P, q[2] * q[2] % P
    u1, u2 = p[0] * z2z2 % P, q[0] * z1z1 % P
    s1, s2 = p[1] * q[2] * z2z2 % P, q[1] * p[2] * z1z1 % P
    if u1 == u2:
        return _double(p) if s1 == s2 else (0, 1, 0)
    h, r = (u2 - u1) % P, (s2 - s1) % P
    hh = h * h % P
    hhh = h * hh % P
    v = u1 * hh % P
    nx = (r * r - hhh - 2 * v) % P
    return (nx, (r * (v - nx) - s1 * hhh) % P, h * p[2] * q[2] % P)


def _affine(p):
    if not p[2]:
        return None
    zi = pow(p[2], -1, P)
    zi2 = zi * zi % P
    return (p[0] * zi2 % P, p[1] * zi2 * zi % P)


def _double_mul(a, p, b, q):
    """a*p + b*q (Shamir's trick), affine points in, affine point or None out."""
    jp, jq = (p[0], p[1], 1), (q[0], q[1], 1)
    both = _add(jp, jq)
    result = (0, 1, 0)
    for bit in range(max(a.bit_length(), b.bit_length()) - 1, -1, -1):
        result = _double(result)
        pick = ((a >> bit) & 1, (b >> bit) & 1)
        if pick == (1, 1):
            result = _add(result, both)
        elif pick == (1, 0):
            result = _add(result, jp)
        elif pick == (0, 1):
            result = _add(result, jq)
    return _affine(result)


def scalar_mul(k, point=G):
    """k * point (affine), None for the point at infinity. Exposed for test fixtures."""
    return _double_mul(k % N, point, 0, point)


def _der_integer(data, at):
    if at + 2 > len(data) or data[at] != 0x02:
        raise ValueError('INTEGER expected')
    length = data[at + 1]
    if length & 0x80 or length == 0:
        raise ValueError('INTEGER length must be short form and non-zero')
    body = data[at + 2:at + 2 + length]
    if len(body) != length:
        raise ValueError('truncated INTEGER')
    if body[0] & 0x80:
        raise ValueError('negative INTEGER')
    if length > 1 and body[0] == 0 and not body[1] & 0x80:
        raise ValueError('INTEGER not minimally encoded')
    return int.from_bytes(body, 'big'), at + 2 + length


def decode_signature(der):
    """Strict DER SEQUENCE { INTEGER r, INTEGER s } -> (r, s); ValueError on anything else."""
    if not isinstance(der, (bytes, bytearray)) or len(der) < 8 or der[0] != 0x30:
        raise ValueError('DER SEQUENCE expected')
    length = der[1]
    if length & 0x80 or length != len(der) - 2:
        raise ValueError('SEQUENCE length must be short form and match the signature')
    r, at = _der_integer(der, 2)
    s, at = _der_integer(der, at)
    if at != len(der):
        raise ValueError('trailing bytes after the signature')
    return r, s


def encode_signature(r, s):
    """(r, s) -> DER; for test fixtures and tools."""
    def integer(value):
        body = value.to_bytes((value.bit_length() + 8) // 8, 'big')
        return b'\x02' + bytes([len(body)]) + body
    seq = integer(r) + integer(s)
    return b'\x30' + bytes([len(seq)]) + seq


def verify_digest(public_key, digest, der_signature):
    """True when der_signature is a valid ECDSA signature of the 32-byte digest under public_key (X9.63 bytes).
    InvalidKey for a bad key; False for any malformed or wrong signature."""
    q = decode_point(public_key)
    try:
        r, s = decode_signature(der_signature)
    except ValueError:
        return False
    if not (1 <= r < N and 1 <= s < N):
        return False
    e = int.from_bytes(digest, 'big')  # SHA-256 is exactly the 256-bit order length: no truncation
    w = pow(s, -1, N)
    point = _double_mul(e * w % N, G, r * w % N, q)
    return point is not None and point[0] % N == r


def verify(public_key, message, der_signature):
    """Verify an ECDSA P-256 / SHA-256 signature over message bytes."""
    return verify_digest(public_key, hashlib.sha256(message).digest(), der_signature)


def key_id(public_key):
    """The consent key fingerprint: the first 16 hex digits of SHA-256 of the X9.63 public key bytes."""
    return hashlib.sha256(public_key).hexdigest()[:16]
