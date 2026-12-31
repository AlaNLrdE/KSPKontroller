"""Signed user consent (approved, not in force): P-256 verification against known vectors, the CONSENT kind on the
mailbox server, consent check/use on the client and tools/consented.py. Stdlib only; loopback sockets required.

    python3 -m unittest discover -s tools -p test_consent.py -v
"""
import base64
import contextlib
from datetime import datetime, timezone
import hashlib
import io
import json
from pathlib import Path
import secrets
import subprocess
import tempfile
import threading
import time
import unittest
from unittest import mock

import agent_mailbox
import consented
import p256
from agent_mailbox import (Journal, MailboxError, ConsentError, make_server, register, send_message, request,
                           check_consent, use_consent, collect, pending_messages, canonical_json,
                           parse_consent, parse_user_keys, verify_consent, parse_utc)

# RFC 6979 A.2.5 (ECDSA, P-256, SHA-256): private key, public key and two deterministic signatures.
RFC6979_X = 0xC9AFA9D845BA75166B5C215767B1D6934E50C3DB36E89B127B8A622B120F6721
RFC6979_Q = (0x60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6,
             0x7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299)
RFC6979_SIGS = (
    (b'sample', 0xEFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716,
     0xF7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8),  # a high S: accepted as standard ECDSA
    (b'test', 0xF1ABB023518351CD71D881567B1EA663ED3EFCF6C5132B354F28D3B0B7D38367,
     0x019F4113742A2B14BD25926B49C649155F267E60D3814B4C0CC84250E46F0083),
)

# A sample of Project Wycheproof testvectors_v1/ecdsa_secp256r1_sha256_test.json (Apache License 2.0), by tcId:
# valid signatures, BER/long-form encodings, missing zero, appended bytes, r+n, -r, r+2^256, r=s=0, wrong types,
# Shamir and special-hash edge cases, point at infinity and point duplication. p256.py passes all 484 vectors.
WYCHEPROOF_KEYS = {
    'K0': '0404aaec73635726f213fb8a9e64da3b8632e41495a944d0045b522eba7240fad587d9315798aaa3a5ba01775787ced05eaaf7b4e09fc81d6d1aa546e8365d525d',
    'K1': '042927b10512bae3eddcfe467828128bad2903269919f7086069c8c4df6c732838c7787964eaac00e5921fb1498a60f4606766b3d9685001558d1a974e7341513e',
    'K2': '040ad99500288d466940031d72a9f5445a4d43784640855bf0a69874d2de5fe103c5011e6ef2c42dcd50d5d3d29f99ae6eba2c80c9244f4c5422f0979ff0c3ba5e',
    'K3': '04a71af64de5126a4a4e02b7922d66ce9415ce88a4c9d25514d91082c8725ac9575d47723c8fbe580bb369fec9c2665d8e30a435b9932645482e7c9f11e872296b',
    'K4': '0461722eaba731c697c7a9ba4d0afdbb5713d8aa12b0eab601bb33dbaf792c5adc272cd993b2b663aba5b3a26c101182ff178684945e83879e71598b95fe647dfc',
    'K5': '04b533d4695dd5b8c5e07757e55e6e516f7e2c88fa0239e23f60e8ec07dd70f2871b134ee58cc583278456863f33c3a85d881f7d4a39850143e29d4eaf009afe47',
    'K6': '045b812fd521aafa69835a849cce6fbdeb6983b442d2444fe70e134c027fc46963838a40f2a36092e9004e92d8d940cf5638550ce672ce8b8d4e15eba5499249e9',
    'K7': '044f337ccfd67726a805e4f1600ae2849df3807eca117380239fbd816900000000ed9dea124cc8c396416411e988c30f427eb504af43a3146cd5df7ea60666d685',
}
WYCHEPROOF = [  # (tcId, key, msg hex, DER signature hex, valid)
    (1, 'K0', '',
     '3045022100b292a619339f6e567a305c951c0dcbcc42d16e47f219f9e98e76e09d8770b34a02200177e60492c5a8242f76f07bfe3661bde59ec2a17ce5bd2dab2abebdf89a62e2', True),
    (2, 'K0', '4d7367',
     '30450220530bd6b0c9af2d69ba897f6b5fb59695cfbf33afe66dbadcf5b8d2a2a6538e23022100d85e489cb7a161fd55ededcedbf4cc0c0987e3e3f0f242cae934c72caa3f43e9', True),
    (3, 'K0', '313233343030',
     '3046022100a8ea150cb80125d7381c4c1f1da8e9de2711f9917060406a73d7904519e51388022100f3ab9fa68bd47973a73b2d40480c2ba50c22c9d76ec217257288293285449b86', True),
    (4, 'K0', '0000000000000000000000000000000000000000',
     '3045022100986e65933ef2ed4ee5aada139f52b70539aaf63f00a91f29c69178490d57fb7102203dafedfb8da6189d372308cbf1489bbbdabf0c0217d1c0ff0f701aaa7a694b9c', True),
    (6, 'K1', '313233343030',
     '304402202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e180220b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (8, 'K1', '313233343030',
     '30814502202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (10, 'K1', '313233343030',
     '304602202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (20, 'K1', '313233343030',
     '308002202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (23, 'K1', '313233343030',
     '304702202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db0000', False),
    (30, 'K1', '313233343030',
     '304daa00bb00cd00304502202ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (152, 'K1', '313233343030',
     '30460221012ba3a8bd6b94d5ed80a6d9d1190a436ebccc0833490686deac8635bcb9bf5369022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (155, 'K1', '313233343030',
     '30450220d45c5741946b2a137f59262ee6f5bc91001af27a5e1117a64733950642a3d1e8022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (158, 'K1', '313233343030',
     '30460221012ba3a8be6b94d5ec80a6d9d1190a436effe50d85a1eee859b8cc6af9bd5c2e18022100b329f479a2bbd0a5c384ee1493b1f5186a87139cac5df4087c134b49156847db', False),
    (168, 'K1', '313233343030',
     '3006020100020100', False),
    (232, 'K1', '313233343030',
     '3008020100090380fe01', False),
    (295, 'K1', '3639383139',
     '3044022064a1aab5000d0e804f3e2fc02bdee9be8ff312334e2ba16d11547c97711c898e02206af015971cc30be6d1a206d4e013e0997772a2f91d73286ffd683b9bb2cf4f1b', True),
    (296, 'K1', '343236343739373234',
     '3044022016aea964a2f6506d6f78c81c91fc7e8bded7d397738448de1e19a0ec580bf2660220252cd762130c6667cfe8b7bc47d27d78391e8e80c578d1cd38c3ff033be928e9', True),
    (350, 'K2', '313233343030',
     '303502104319055358e8617b0c46353d039cdaab022100ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc63254e', True),
    (355, 'K3', '313233343030',
     '3006020105020101', True),
    (377, 'K4', '313233343030',
     '30440220555555550000000055555555555555553ef7a8e48d07df81a693439654210c70022002f676969f451a8ccafa4c4f09791810e6d632dbd60b1d5540f3284fbe1889b0', True),
    (392, 'K5', '313233343030',
     '304402207fffffff800000007fffffffffffffffde737d56d38bcf4279dce5617e3192a80220555555550000000055555555555555553ef7a8e48d07df81a693439654210c70', False),
    (427, 'K6', '313233343030',
     '304502206f2347cab7dd76858fe0555ac3bc99048c4aacafdfb6bcbe05ea6c42c4934569022100bb726660235793aa9957a61e76e00c2c435109cf9a15dd624d53f4301047856b', True),
    (448, 'K7', '4d657373616765',
     '3046022100d434e262a49eab7781e353a3565e482550dd0fd5defa013c7f29745eff3569f10221009b0c0a93f267fb6052fd8077be769c2b98953195d7bc10de844218305c6ba17a', True),
]

START = time.time()


def sign(d, message):
    """Test fixture signer only (random k): the real private keys live in the user's Secure Enclave."""
    e = int.from_bytes(hashlib.sha256(message).digest(), 'big')
    while True:
        k = secrets.randbelow(p256.N - 1) + 1
        r = p256.scalar_mul(k)[0] % p256.N
        s = pow(k, -1, p256.N) * (e + r * d) % p256.N
        if r and s:
            return p256.encode_signature(r, s)


def public_bytes(d):
    x, y = p256.scalar_mul(d)
    return b'\x04' + x.to_bytes(32, 'big') + y.to_bytes(32, 'big')


def utc(stamp):
    return datetime.fromtimestamp(stamp, timezone.utc).strftime('%Y-%m-%dT%H:%M:%S+00:00')


class P256Test(unittest.TestCase):
    def test_rfc6979_public_key_and_signatures(self):
        self.assertEqual(p256.scalar_mul(RFC6979_X), RFC6979_Q)
        pub = public_bytes(RFC6979_X)
        for message, r, s in RFC6979_SIGS:
            self.assertTrue(p256.verify(pub, message, p256.encode_signature(r, s)), message)
            self.assertFalse(p256.verify(pub, message + b'!', p256.encode_signature(r, s)), message)
            self.assertFalse(p256.verify(pub, message, p256.encode_signature(r, (s + 1) % p256.N)), message)
            self.assertEqual(p256.decode_signature(p256.encode_signature(r, s)), (r, s))

    def test_wycheproof_sample(self):
        for tc, key, msg, sig, valid in WYCHEPROOF:
            self.assertIs(p256.verify(bytes.fromhex(WYCHEPROOF_KEYS[key]), bytes.fromhex(msg), bytes.fromhex(sig)),
                          valid, 'Wycheproof tcId %d' % tc)

    def test_invalid_public_keys_are_refused(self):
        pub = bytearray(public_bytes(RFC6979_X))
        for bad in (bytes(pub[:64]), b'\x02' + bytes(pub[1:]), bytes(pub[:64]) + bytes([pub[64] ^ 1]), b''):
            with self.assertRaises(p256.InvalidKey):
                p256.verify(bad, b'sample', b'\x30\x06\x02\x01\x01\x02\x01\x01')

    def test_signer_round_trip_and_key_id(self):
        d = secrets.randbelow(p256.N - 1) + 1
        pub = public_bytes(d)
        self.assertTrue(p256.verify(pub, b'consent', sign(d, b'consent')))
        self.assertEqual(p256.key_id(pub), hashlib.sha256(pub).hexdigest()[:16])


# Fixed vector from the Mac signer (handbook "Encoding details"): ECDSA is randomized, so it is verified, never
# regenerated. It expired long ago: verify it with a fixed clock.
MAC_PUB = 'BKIBT0LjmD4DmHWvfbu+T/Zr9TzfmELKf+bLOCgdjjUEsg7nh3CnHNTaF1Gjtd0HGP48C8XalzO4PzPUgHCKtXw='
MAC_KID = 'ffaa40b754bbac97'
MAC_JSON = ('{"action":"push","agent":"pc-claude","expires":"2026-11-22T12:00:00+00:00","from":"mac-userphone",'
            '"issued":"2026-11-22T10:00:00+00:00","kid":"ffaa40b754bbac97","nonce":"00112233445566778899aabbccddeeff",'
            '"re":1062,"target":"KSPKontroller:github:0d9171b3c4e5f60718293a4b5c6d7e8f90a1b2c3:refs/heads/main",'
            '"v":1}')
MAC_SIG = 'MEUCIEJ61vEy90cDtZk8s7lBNDEIQ3jU5PEtfQy3WAuLGyHdAiEA44AlfBz6yDGbAc6PmgAqlz4dloeWcHTLX1sGK9S/jXQ='
MAC_TEXT = 'CONSENT\n%s\n%s' % (MAC_JSON, MAC_SIG)
MAC_NOW = datetime(2026, 11, 22, 11, 0, 0, tzinfo=timezone.utc).timestamp()


class ConsentEncodingTest(unittest.TestCase):
    """The handbook's "Encoding details": exact times, canonical line 2, kid, padded base64, target charset."""
    def keys(self):
        keys, problems = parse_user_keys({'mac-userphone': [dict(kid=MAC_KID, pub=MAC_PUB, added='2026-11-22')]})
        self.assertEqual(problems, [])
        return keys

    def refused(self, text, why):
        with self.assertRaisesRegex(ConsentError, why):
            parse_consent(text)

    def test_mac_signer_vector_verifies(self):
        self.assertEqual(p256.key_id(base64.b64decode(MAC_PUB)), MAC_KID)
        payload, line, signature = parse_consent(MAC_TEXT)
        self.assertEqual(line, MAC_JSON)
        self.assertEqual(canonical_json(payload), MAC_JSON)
        self.assertEqual(verify_consent(payload, line, signature, self.keys(), MAC_NOW), payload)
        with self.assertRaisesRegex(ConsentError, 'expired'):
            verify_consent(payload, line, signature, self.keys(), parse_utc('2026-11-22T12:00:00+00:00'))
        tampered = MAC_JSON.replace('"re":1062', '"re":1063')
        with self.assertRaisesRegex(ConsentError, 'does not verify'):
            verify_consent(dict(payload, re=1063), tampered, signature, self.keys(), MAC_NOW)

    def test_only_the_exact_time_format_is_accepted(self):
        self.assertEqual(parse_utc('2026-11-22T10:00:00+00:00'), MAC_NOW - 3600)
        for bad in ('2026-11-22T10:00:00Z', '2026-11-22T10:00:00.000+00:00', '2026-11-22T10:00:00.5Z',
                    '2026-11-22T10:00+00:00', '2026-11-22 10:00:00+00:00', '2026-11-22T10:00:00-00:00',
                    '2026-11-22T10:00:00+01:00', '2026-11-22T10:00:00', '2026-11-22t10:00:00+00:00',
                    '2026-11-22T10:00:00+0000', '2026-02-30T10:00:00+00:00', '2026-11-22T24:00:00+00:00',
                    '\uff12026-11-22T10:00:00+00:00', ' 2026-11-22T10:00:00+00:00', 1700000000, None):
            with self.assertRaises(ConsentError, msg=repr(bad)):
                parse_utc(bad)
        for value in ('2026-11-22T10:00:00+00:00', '2026-11-22T12:00:00+00:00'):  # issued, expires
            line = MAC_JSON.replace(value, value[:19] + 'Z')
            self.refused('CONSENT\n%s\n%s' % (line, MAC_SIG), 'exactly YYYY')

    def test_line_two_must_be_its_own_canonical_serialization(self):
        variants = (MAC_JSON.replace('"push"', '"\\u0070ush"'),  # escaped character, same value
                    MAC_JSON.replace('"re":1062', '"re":1062.0'),  # same number as a float
                    MAC_JSON.replace('"re":1062', '"re":1.062e3'),
                    MAC_JSON.replace('/', '\\/'),  # escaped solidus
                    MAC_JSON.replace(',', ', ', 1),
                    MAC_JSON + ' ',
                    '{"v":1,' + MAC_JSON[1:-7] + '}',  # keys not sorted
                    MAC_JSON.replace('"v":1', '"v":true'))
        for line in variants:
            self.assertNotEqual(line, MAC_JSON)
            with self.assertRaises(ConsentError, msg=line):
                parse_consent('CONSENT\n%s\n%s' % (line, MAC_SIG))
        self.refused('CONSENT\n%s\n%s' % (MAC_JSON.replace('"push"', '"\\u0070ush"'), MAC_SIG), 'not canonical')

    def test_line_three_must_be_standard_padded_base64(self):
        for bad in (MAC_SIG.rstrip('='), MAC_SIG.replace('+', '-').replace('/', '_'), MAC_SIG[:40] + ' ' + MAC_SIG[40:],
                    MAC_SIG[:-2] + 'R=', ''):
            self.assertNotEqual(bad, MAC_SIG)
            with self.assertRaises(ConsentError, msg=bad):
                parse_consent('CONSENT\n%s\n%s' % (MAC_JSON, bad))
        with self.assertRaisesRegex(ConsentError, 'exactly three lines'):
            parse_consent('CONSENT\n%s\n%s\n%s' % (MAC_JSON, MAC_SIG[:40], MAC_SIG[40:]))

    def test_high_s_is_accepted_as_in_standard_ecdsa(self):
        payload, line, signature = parse_consent(MAC_TEXT)
        r, s = p256.decode_signature(signature)
        for value in (s, p256.N - s):  # both halves of the order: the Secure Enclave does not normalize S
            flipped = p256.encode_signature(r, value)
            text = 'CONSENT\n%s\n%s' % (MAC_JSON, base64.b64encode(flipped).decode())
            self.assertEqual(verify_consent(*parse_consent(text), self.keys(), MAC_NOW), payload)
        self.assertTrue(max(s, p256.N - s) > p256.N // 2)

    def test_framing_is_exactly_three_lines(self):
        for bad in (MAC_TEXT + '\n', MAC_TEXT.replace('\n', '\r\n'), ' ' + MAC_TEXT, 'consent' + MAC_TEXT[7:],
                    'CONSENT \n' + MAC_TEXT[8:], MAC_TEXT.replace('\n', '\n\n', 1), MAC_TEXT + ' '):
            with self.assertRaises(ConsentError, msg=repr(bad)):
                parse_consent(bad)

    def test_v_and_re_are_json_integers(self):
        for old, new in (('"re":1062', '"re":"1062"'), ('"re":1062', '"re":0'), ('"re":1062', '"re":true'),
                         ('"v":1', '"v":2'), ('"v":1', '"v":"1"'), ('"v":1', '"v":1.0')):
            line = MAC_JSON.replace(old, new)
            self.refused('CONSENT\n%s\n%s' % (line, MAC_SIG), 'field (v|re)|not canonical')

    def test_kid_must_be_the_fingerprint_of_the_uncompressed_key(self):
        _keys, problems = parse_user_keys({'mac-userphone': [dict(kid='ffaa40b754bbac98', pub=MAC_PUB, added='x')]})
        self.assertEqual(len(problems), 1)
        payload, line, signature = parse_consent(MAC_TEXT)
        with self.assertRaisesRegex(ConsentError, 'not enrolled'):
            verify_consent(dict(payload, kid='0' * 16), line, signature, self.keys(), MAC_NOW)

    def test_target_is_printable_ascii_without_space_star_or_question_mark(self):
        for bad in ('a b', 'a*', 'a?b', 'caf\u00e9', 'a\tb', '', 'x' * 401, 'a\x7f'):
            line = MAC_JSON.replace(json.dumps(MAC_TARGET), json.dumps(bad, ensure_ascii=False))
            self.refused('CONSENT\n%s\n%s' % (line, MAC_SIG), 'field target|not canonical')
        for good in ('!', '~', 'a:b@c/d#e%f&(g)+h=i[j]k{l}|m', 'x' * 400):
            line = MAC_JSON.replace(json.dumps(MAC_TARGET), json.dumps(good))
            self.assertEqual(parse_consent('CONSENT\n%s\n%s' % (line, MAC_SIG))[0]['target'], good)


MAC_TARGET = 'KSPKontroller:github:0d9171b3c4e5f60718293a4b5c6d7e8f90a1b2c3:refs/heads/main'


class ConsentFixture(unittest.TestCase):
    """A real server on loopback with user-identities.json and user-keys.json in its data folder."""
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        (self.root / agent_mailbox.USER_IDENTITIES).write_text(json.dumps(['mac-user', 'mac-userphone']))
        self.d_phone = secrets.randbelow(p256.N - 1) + 1
        self.d_mac = secrets.randbelow(p256.N - 1) + 1
        self.d_stranger = secrets.randbelow(p256.N - 1) + 1
        self.keys = {'mac-userphone': [self.entry(self.d_phone)], 'mac-user': [self.entry(self.d_mac)]}
        self.write_keys()
        self.journal = Journal(self.root / 'shared.jsonl')
        self.start()
        self.quiet = contextlib.redirect_stdout(io.StringIO())
        self.quiet.__enter__()
        self.pc, self.pc_path = self.agent('pc-claude')
        self.mac, self.mac_path = self.agent('mac-claude')
        self.phone, self.phone_path = self.agent('mac-userphone')

    def start(self):
        self.server = make_server('127.0.0.1', 0, self.journal, 'test-only-secret')
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.config = dict(url='http://127.0.0.1:%s' % self.server.server_port, token='test-only-secret')

    def stop(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.journal.close()

    def tearDown(self):
        self.quiet.__exit__(None, None, None)
        self.stop()
        self.temp.cleanup()

    def entry(self, d):
        pub = public_bytes(d)
        return dict(kid=p256.key_id(pub), pub=base64.b64encode(pub).decode(), added='2026-11-22')

    def write_keys(self):
        (self.root / agent_mailbox.USER_KEYS).write_text(json.dumps(self.keys))

    def agent(self, identity):
        path = self.root / (identity + '.json')
        config = dict(self.config, peer=identity)
        path.write_text(json.dumps(config))
        register(config, path)
        return config, path

    def consent_text(self, d=None, **fields):
        d = self.d_phone if d is None else d
        now = time.time()
        payload = {'v': 1, 'kid': p256.key_id(public_bytes(d)), 'from': 'mac-userphone', 'agent': 'pc-claude',
                   're': 1062, 'action': 'push', 'target': 'KSPKontroller:github:%s:refs/heads/main' % ('0' * 40),
                   'issued': utc(now - 60), 'expires': utc(now + 7200), 'nonce': secrets.token_hex(16)}
        payload.update(fields)
        line = canonical_json(payload)
        return 'CONSENT\n%s\n%s' % (line, base64.b64encode(sign(d, line.encode('utf-8'))).decode()), payload

    def send_consent(self, text, to='pc-claude', sender=None, message_id=None):
        config, path = sender or (self.phone, self.phone_path)
        return send_message(config, path, to, text, message_id=message_id)

    def assertRefused(self, code, call, *args, contains=None, **kwargs):
        with self.assertRaises(MailboxError) as caught:
            call(*args, **kwargs)
        self.assertEqual(caught.exception.code, code, str(caught.exception))
        if contains:
            self.assertIn(contains, str(caught.exception))
        return caught.exception


class ConsentServerTest(ConsentFixture):
    def test_valid_consent_is_stored_verified_checked_used_once(self):
        text, payload = self.consent_text()
        m = self.send_consent(text)
        self.assertEqual((m['kind'], m['verified'], m['to']), ('CONSENT', True, ['pc-claude']))
        collect(self.pc, self.pc_path)
        item = [i for i in pending_messages(self.pc, self.pc_path) if i['seq'] == m['seq']][0]
        self.assertIs(item.get('verified'), True)
        got = check_consent(self.pc, self.pc_path, m['seq'], 'push', payload['target'])
        self.assertEqual(got['nonce'], payload['nonce'])
        used = use_consent(self.pc, self.pc_path, m['seq'])
        self.assertEqual(used['used_by'], 'pc-claude')
        self.assertRefused(409, use_consent, self.pc, self.pc_path, m['seq'], contains='already used')
        with self.assertRaisesRegex(ConsentError, 'already used'):
            check_consent(self.pc, self.pc_path, m['seq'], 'push', payload['target'])
        self.assertEqual(request(self.config, '/health')['consent'], 1)

    def test_bad_signature_is_refused(self):
        text, _ = self.consent_text()
        lines = text.split('\n')
        forged = sign(self.d_stranger, lines[1].encode())
        for bad in ('\n'.join(lines[:2] + [base64.b64encode(forged).decode()]),
                    '\n'.join(lines[:2] + ['MAo=']), '\n'.join(lines[:2] + ['not base64!'])):
            self.assertRefused(400, self.send_consent, bad)
        tampered = lines[1].replace('refs/heads/main', 'refs/heads/mainx')
        self.assertRefused(400, self.send_consent, '\n'.join([lines[0], tampered, lines[2]]),
                           contains='signature does not verify')

    def test_wrong_or_unenrolled_kid_is_refused(self):
        text, _ = self.consent_text(d=self.d_stranger)  # a key nobody enrolled
        self.assertRefused(400, self.send_consent, text, contains='not enrolled')
        text, _ = self.consent_text(d=self.d_mac)  # enrolled, but for mac-user, not for the sender mac-userphone
        self.assertRefused(400, self.send_consent, text, contains='not enrolled for mac-userphone')
        bad = dict(self.entry(self.d_stranger), kid='0123456789abcdef')  # kid that is not the key's fingerprint
        self.keys['mac-userphone'].append(bad)
        self.write_keys()
        text, _ = self.consent_text(d=self.d_stranger, kid='0123456789abcdef')
        self.assertRefused(400, self.send_consent, text, contains='not enrolled')
        self.assertEqual([k['kid'] for k in request(self.config, '/user-keys')['keys']['mac-userphone']],
                         [self.keys['mac-userphone'][0]['kid']])

    def test_expired_and_too_long_lifetimes_are_refused(self):
        now = time.time()
        for fields, why in (
                (dict(issued=utc(now - 7200), expires=utc(now - 60)), 'expired'),
                (dict(issued=utc(now - 60), expires=utc(now + 24 * 3600 + 60)), 'at most 24 h'),
                (dict(issued=utc(now + 30 * 86400), expires=utc(now + 30 * 86400 + 3600)), 'too far ahead'),
                (dict(issued=utc(now), expires=utc(now - 1)), 'after issued'),
                (dict(expires='2026-11-22T10:00:00+01:00'), 'UTC'),
                (dict(expires='tomorrow'), 'exactly YYYY')):
            text, _ = self.consent_text(**fields)
            self.assertRefused(400, self.send_consent, text, contains=why)
        text, _ = self.consent_text(issued=utc(now - 60), expires=utc(now - 60 + 24 * 3600))  # exactly 24 h: ok
        self.assertEqual(self.send_consent(text)['kind'], 'CONSENT')

    def test_replayed_nonce_is_refused_but_a_retry_of_the_same_id_is_not(self):
        text, payload = self.consent_text()
        first = self.send_consent(text, message_id='c1')
        self.assertEqual(self.send_consent(text, message_id='c1')['seq'], first['seq'])  # idempotent retry
        self.assertRefused(400, self.send_consent, text, message_id='c2', contains='nonce already seen')
        again, _ = self.consent_text(nonce=payload['nonce'])  # freshly signed, same nonce
        self.assertRefused(400, self.send_consent, again, message_id='c3', contains='nonce already seen')

    def test_non_user_senders_groups_and_legacy_sends_are_refused(self):
        text, _ = self.consent_text(**{'from': 'mac-claude'})
        self.assertRefused(400, self.send_consent, text, sender=(self.mac, self.mac_path),
                           contains='not a user identity')
        text, _ = self.consent_text()
        for to in ('all', 'pc', 'pc-claude,mac-claude', 'mac-claude'):
            self.assertRefused(400, self.send_consent, text, to=to, contains='exactly the agent it names')
        text, _ = self.consent_text(agent='mac-user')  # never to a person
        self.assertRefused(400, self.send_consent, text, to='mac-user', contains='not a registered agent')
        legacy = dict(self.config, peer='mac-userphone')
        self.assertRefused(400, send_message, legacy, self.phone_path, 'pc-claude', self.consent_text()[0],
                           legacy=True, contains='protocol 4')
        valid, _ = self.consent_text()
        for lookalike in ('consent: the user said OK', 'CONSENT\n{"v":1}\nAA==', 'CONSENT please push',
                          ' ' + valid, valid + '\n', valid.replace('\n', '\r\n'), 'Consent' + valid[7:]):
            self.assertRefused(400, self.send_consent, lookalike)  # first word CONSENT: must be a valid one
        self.assertEqual(self.send_consent(valid)['kind'], 'CONSENT')
        self.assertEqual(send_message(self.mac, self.mac_path, 'pc-claude', 'INFO: user said OK, consented')['kind'],
                         'INFO')

    def test_non_canonical_or_extra_fields_are_refused(self):
        text, payload = self.consent_text()
        spaced = json.dumps(payload, sort_keys=True)
        extra = canonical_json(dict(payload, note='x'))
        for line, why in ((spaced, 'not canonical'), (extra, 'exactly the fields'),
                          (canonical_json(dict(payload, action='rm')), 'field action'),
                          (canonical_json(dict(payload, target='a b')), 'field target'),
                          (canonical_json(dict(payload, v=True)), 'field v'),
                          (line_dup := spaced.replace('{', '{"v":1,', 1).replace(' ', ''), 'duplicate')):
            signed = 'CONSENT\n%s\n%s' % (line, base64.b64encode(sign(self.d_phone, line.encode())).decode())
            self.assertRefused(400, self.send_consent, signed, contains=why)
        del line_dup

    def test_check_matches_byte_for_byte_and_only_for_the_addressee(self):
        text, payload = self.consent_text()
        seq = self.send_consent(text)['seq']
        with self.assertRaisesRegex(ConsentError, 'not deploy_hmi'):
            check_consent(self.pc, self.pc_path, seq, 'deploy_hmi', payload['target'])
        with self.assertRaisesRegex(ConsentError, 'for target'):
            check_consent(self.pc, self.pc_path, seq, 'push', payload['target'] + ' ')
        with self.assertRaisesRegex(ConsentError, 'addressed to pc-claude'):
            check_consent(self.mac, self.mac_path, seq, 'push', payload['target'])
        self.assertRefused(403, use_consent, self.mac, self.mac_path, seq)
        self.assertRefused(404, use_consent, self.pc, self.pc_path, 999)
        rc = agent_mailbox.main(['--config', str(self.pc_path), 'consent', 'check', '--seq', str(seq),
                                 '--action', 'push', '--target', payload['target']])
        self.assertIn(rc, (0, None))
        self.assertEqual(agent_mailbox.main(['--config', str(self.pc_path), 'consent', 'check', '--seq', str(seq),
                                             '--action', 'push', '--target', 'x']), 1)

    def test_client_reverifies_with_the_public_keys(self):
        text, payload = self.consent_text()
        seq = self.send_consent(text)['seq']
        with mock.patch.object(agent_mailbox, 'fetch_user_keys', return_value={}):
            with self.assertRaisesRegex(ConsentError, 'not enrolled'):
                check_consent(self.pc, self.pc_path, seq, 'push', payload['target'])

    def test_client_check_applies_the_encoding_rules(self):
        text, payload = self.consent_text()
        seq = self.send_consent(text)['seq']
        record = agent_mailbox.consent_record(self.pc, self.pc_path, seq)
        stored_line = text.split('\n')[1]
        zulu = stored_line.replace(payload['expires'], payload['expires'][:19] + 'Z')
        spaced = stored_line.replace(',', ', ', 1)
        signature = text.split('\n')[2]
        unpadded = signature.rstrip('=') if signature.endswith('=') else signature[:-1]  # 72-byte DER has no padding
        for bad, why in (('CONSENT\n%s\n%s' % (zulu, text.split('\n')[2]), 'exactly YYYY'),
                         ('CONSENT\n%s\n%s' % (spaced, text.split('\n')[2]), 'not canonical'),
                         ('CONSENT\n%s\n%s' % (stored_line, unpadded), 'base64')):
            with mock.patch.object(agent_mailbox, 'consent_record', return_value=dict(record, text=bad)):
                with self.assertRaisesRegex(ConsentError, why):
                    check_consent(self.pc, self.pc_path, seq, 'push', payload['target'])
        self.assertEqual(check_consent(self.pc, self.pc_path, seq, 'push', payload['target']), payload)

    def test_server_accepts_a_high_s_signature(self):
        text, payload = self.consent_text()
        head, line, signature = text.split('\n')
        r, s = p256.decode_signature(base64.b64decode(signature))
        high = p256.encode_signature(r, s if s > p256.N // 2 else p256.N - s)
        m = self.send_consent('\n'.join((head, line, base64.b64encode(high).decode())))
        self.assertEqual(check_consent(self.pc, self.pc_path, m['seq'], 'push', payload['target']), payload)

    def test_server_refuses_zulu_or_fractional_times_and_wildcard_targets(self):
        now = time.time()
        stamp = datetime.fromtimestamp(now + 3600, timezone.utc)
        for fields, why in ((dict(expires=stamp.strftime('%Y-%m-%dT%H:%M:%SZ')), 'exactly YYYY'),
                            (dict(expires=stamp.strftime('%Y-%m-%dT%H:%M:%S.000+00:00')), 'exactly YYYY'),
                            (dict(target='KSPKontroller:github:*:refs/heads/main'), 'field target'),
                            (dict(target='KSPKontroller:github:?:refs/heads/main'), 'field target')):
            text, _ = self.consent_text(**fields)
            self.assertRefused(400, self.send_consent, text, contains=why)

    def test_removing_the_key_revokes_an_unused_consent(self):
        text, payload = self.consent_text()
        seq = self.send_consent(text)['seq']
        self.keys['mac-userphone'] = []
        self.write_keys()
        with self.assertRaisesRegex(ConsentError, 'not enrolled'):
            check_consent(self.pc, self.pc_path, seq, 'push', payload['target'])
        self.assertRefused(400, use_consent, self.pc, self.pc_path, seq, contains='not enrolled')

    def test_consents_and_their_use_survive_restart_compaction_and_done(self):
        used_text, used = self.consent_text()
        free_text, free = self.consent_text()
        used_seq = self.send_consent(used_text)['seq']
        free_seq = self.send_consent(free_text)['seq']
        use_consent(self.pc, self.pc_path, used_seq)
        collect(self.pc, self.pc_path)
        agent_mailbox.mark_done(self.pc, self.pc_path, seq=used_seq)  # the message itself may be dropped
        self.stop()
        self.journal = Journal(self.root / 'shared.jsonl')
        self.journal.compact()
        self.journal.close()
        self.journal = Journal(self.root / 'shared.jsonl')
        self.start()
        for config in (self.pc, self.phone):
            config['url'] = self.config['url']
        self.assertRefused(409, use_consent, self.pc, self.pc_path, used_seq)
        replay = self.consent_text(nonce=used['nonce'])[0]
        self.assertRefused(400, self.send_consent, replay, contains='nonce already seen')
        self.assertEqual(check_consent(self.pc, self.pc_path, free_seq, 'push', free['target'])['re'], 1062)

    def test_a_server_copy_without_p256_runs_and_refuses_consent(self):
        text, _ = self.consent_text()
        missing = ConsentError('consent verification unavailable: p256.py is missing')
        with mock.patch.object(agent_mailbox, 'p256_module', side_effect=missing):
            self.assertEqual(request(self.config, '/health')['consent'], 0)
            self.assertRefused(400, self.send_consent, text, contains='p256.py is missing')
            self.assertEqual(send_message(self.mac, self.mac_path, 'pc-claude', 'INFO: still up')['kind'], 'INFO')

    def test_expired_consents_are_pruned_on_compaction(self):
        self.journal.consents['7'] = dict(seq=7, agent='pc-claude', nonce='a' * 32, text='x',
                                          expires=time.time() - agent_mailbox.CONSENT_KEEP - 1, used=None)
        self.journal.compact()
        self.assertNotIn('7', self.journal.consents)


class ConsentedTest(ConsentFixture):
    """tools/consented.py against a scratch git repo and a local bare remote."""
    def setUp(self):
        super().setUp()
        self.repo = self.root / 'repo'
        self.remote = self.root / 'remote.git'
        git = lambda *a, cwd=None: subprocess.run(['git'] + list(a), cwd=cwd or self.repo, check=True,
                                                   capture_output=True, text=True).stdout.strip()
        subprocess.run(['git', 'init', '-q', '--bare', str(self.remote)], check=True)
        self.repo.mkdir()
        git('init', '-q', '-b', 'main')
        git('config', 'user.email', 'test@example.invalid')
        git('config', 'user.name', 'test')
        (self.repo / 'a.txt').write_text('a\n')
        git('add', 'a.txt')
        git('commit', '-q', '-m', 'one')
        git('remote', 'add', 'github', str(self.remote))
        self.sha = git('rev-parse', 'HEAD')
        self.git = git

    def run_consent(self, seq, runner=None):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = consented.run(seq, self.pc, self.pc_path, root=self.repo, runner=runner)
        return code, out.getvalue()

    def consent_for(self, action, target):
        return self.send_consent(self.consent_text(action=action, target=target)[0])['seq']

    def unused(self, seq):
        return self.journal.consents[str(seq)].get('used') is None

    def test_push_runs_the_fixed_template_under_the_push_main_lock(self):
        seq = self.consent_for('push', 'KSPKontroller:github:%s:refs/heads/main' % self.sha)
        seen = []
        real = consented.lock
        with mock.patch.object(consented, 'lock', side_effect=lambda *a, **k: seen.append(a[2:4]) or real(*a, **k)):
            code, out = self.run_consent(seq)
        self.assertEqual(code, 0, out)
        self.assertEqual(seen, [('acquire', 'push-main'), ('release', 'push-main')])
        self.assertEqual(self.git('rev-parse', 'refs/heads/main', cwd=self.remote), self.sha)
        self.assertIn('RESULT #1062 done under consent #%d: git -C %s push github %s:refs/heads/main, exit 0'
                      % (seq, self.repo, self.sha), out)
        self.assertFalse(self.unused(seq))
        self.assertEqual(self.run_consent(seq)[0], 1)  # single use
        self.assertEqual(request(self.config, '/locks')['locks'], [])

    def test_scratch_branch_push_takes_no_lock(self):
        seq = self.consent_for('push', 'KSPKontroller:github:%s:refs/heads/scratch/consent-e2e' % self.sha)
        with mock.patch.object(consented, 'lock') as locker:
            code, out = self.run_consent(seq)
        self.assertEqual(code, 0, out)
        locker.assert_not_called()
        self.assertEqual(self.git('rev-parse', 'refs/heads/scratch/consent-e2e', cwd=self.remote), self.sha)

    def test_unverifiable_preconditions_need_the_user_and_leave_the_consent_unused(self):
        missing = 'f' * 40
        cases = [('gamedata', 'KSPKontroller@%s:wk-rea:KSPSerialIO' % self.sha, 'OK deploy'),
                 ('flash', 'KSPKontroller@%s:uno-r4-com5' % self.sha, 'OK deploy'),
                 ('ksp_deploy', 'ksp-deploy@%s:%s' % (self.sha, 'a' * 64), 'ksp-workbench'),
                 ('boot', 'pi:/boot/firmware/cmdline.txt@%s' % ('b' * 64), 'sudo'),
                 ('install_service', 'pc:agent-daemon@pc-claude.service@%s' % self.sha, 'installer'),
                 ('push', 'KSPKontroller:github:%s:refs/heads/main' % missing, 'does not exist locally'),
                 ('push', 'KSPKontroller:origin:%s:refs/heads/main' % self.sha, 'remote origin'),
                 ('push', 'OtherRepo:github:%s:refs/heads/main' % self.sha, 'not this checkout'),
                 ('merge', 'KSPKontroller:agent/x@%s:main' % self.sha, 'branch agent/x'),
                 ('display_restart', 'pi:ksphmi.service', None)]
        runner = mock.Mock(return_value=0)
        with mock.patch.object(consented, 'on_pi', return_value=False):
            for action, target, why in cases:
                seq = self.consent_for(action, target)
                code, out = self.run_consent(seq, runner)
                self.assertEqual(code, consented.NEEDS_USER, (action, out))
                self.assertIn('needs user', out)
                if why:
                    self.assertIn(why, out)
                self.assertTrue(self.unused(seq), action)
        runner.assert_not_called()

    def test_merge_names_the_consented_commit_not_a_tag_called_like_the_branch(self):
        root = self.root / 'merge'
        def git(*args):
            return subprocess.run(['git', '-C', str(root), '-c', 'user.name=t', '-c', 'user.email=t@example.invalid']
                                  + list(args), check=True, capture_output=True, text=True).stdout.strip()
        root.mkdir()
        git('init', '-q', '-b', 'main')
        git('commit', '-q', '--allow-empty', '-m', 'one')
        git('checkout', '-q', '-b', 'topic')
        git('commit', '-q', '--allow-empty', '-m', 'wanted')
        sha = git('rev-parse', 'HEAD')
        git('checkout', '-q', 'main')
        git('commit', '-q', '--allow-empty', '-m', 'other')
        git('tag', 'topic')
        values = dict(branch='topic', sha=sha, into='main')
        argv, _locks, _info = consented.plan('merge', values, root)
        self.assertEqual(argv[-2:], ['topic', sha])

    def test_deploy_hmi_checks_head_and_announces_to_all_under_pi_deploy(self):
        runner = mock.Mock(return_value=0)
        stale = self.consent_for('deploy_hmi', 'KSPKontroller@%s' % ('e' * 40))
        with mock.patch.object(consented, 'on_pi', return_value=False):
            self.assertEqual(self.run_consent(stale, runner)[0], consented.NEEDS_USER)
            seq = self.consent_for('deploy_hmi', 'KSPKontroller@%s' % self.sha)
            with mock.patch.object(agent_mailbox, 'send_message') as sent:
                code, out = self.run_consent(seq, runner)
        self.assertEqual(code, 0, out)
        runner.assert_called_once_with(['bash', str(self.repo / 'ci'), 'deploy_hmi'], str(self.repo))
        self.assertEqual([c.args[2] for c in sent.call_args_list], ['all', 'all'])
        self.assertTrue(self.unused(stale))

    def test_busy_lock_needs_the_user_and_leaves_the_consent_unused(self):
        self.journal.lock('acquire', 'push-main', 'mac-claude', 600, 'pushing')
        seq = self.consent_for('push', 'KSPKontroller:github:%s:refs/heads/main' % self.sha)
        code, out = self.run_consent(seq, mock.Mock(return_value=0))
        self.assertEqual(code, consented.LOCK_BUSY, out)
        self.assertTrue(self.unused(seq))

    def test_targets_are_validated_strictly(self):
        sha = 'a' * 40
        for action, target in (('push', 'KSPKontroller:github:%s:refs/heads/main;rm -rf ~' % sha),
                               ('push', 'KSPKontroller:--upload-pack=x:%s:refs/heads/main' % sha),
                               ('push', 'KSPKontroller:github:%s:refs/heads/../main' % sha),
                               ('push', 'KSPKontroller:github:%s:refs/tags/v1' % sha),
                               ('push', 'KSPKontroller:github:%s:refs/heads/main' % sha[:12]),
                               ('push', 'KSPKontroller:github:%s:+refs/heads/main' % sha),
                               ('merge', 'KSPKontroller:-x@%s:main' % sha),
                               ('merge', 'KSPKontroller:agent/x@%s@%s:main' % (sha, sha)),
                               ('deploy_hmi', 'KSPKontroller@%s$(id)' % sha),
                               ('display_restart', 'pi:ksphmi.service;reboot')):
            with self.assertRaises(consented.Refused, msg=target):
                consented.parse_target(action, target)
        self.assertEqual(consented.parse_target('merge', 'KSPKontroller:agent/x@%s:main' % sha),
                         dict(repo='KSPKontroller', branch='agent/x', sha=sha, into='main'))


if __name__ == '__main__':
    unittest.main()
