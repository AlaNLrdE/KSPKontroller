#!/usr/bin/env python3
"""Durable, authenticated LAN mailbox for human-authorized agent coordination (stdlib only).

Protocol 4: registered agents with exclusive session leases, recipients expanded at send time, per-recipient
delivery state (queued, delivered, archived, acked, done) kept on the server until every recipient finished,
overdue detection, reassignment and a checksummed append-only log. Protocol 3 clients keep working."""
import argparse
import base64
import copy
import hashlib
from datetime import datetime, timezone
import hmac
import http.client
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
import json
import math
import os
import re
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

PEERS = ('mac', 'pc')  # legacy protocol 2/3 host inboxes, drained once with collect --legacy-inbox
# The mailbox hosts, the one source of truth for identities: in protocol 4 a bare host name is a group (every agent
# registered on that host). alienware joined on 2026-12-13 (user decision: alienware-hub).
HOSTS = ('mac', 'pc', 'pi', 'alienware')
HOST_LIST = ', '.join(HOSTS)  # for help and error texts
_HOST_RE = '|'.join(re.escape(host) for host in HOSTS)
MAX_BODY = 16384
PROTOCOL = 4
# An identity is a host, optionally with the agent on it: mac, pc, pi, pi-hub, pc-hub, mac-hub, alienware-hub ...
# Every agent uses its own identity and config (own session, history and done files); two agents never share one.
IDENTITY = re.compile(r'^(%s)(-[a-z0-9]{1,20})?$' % _HOST_RE)
AGENT = re.compile(r'^(%s)-[a-z0-9]{1,20}$' % _HOST_RE)  # only HOST-AGENT identities register (protocol 4)
SESSION = re.compile(r'^[A-Za-z0-9_-]{16,64}$')
LOCK_NAME = re.compile(r'^[a-z0-9][a-z0-9._-]{0,39}$')
LOCK_TTL = (60, 14400)
LEASE = 35  # seconds: three missed 10 s alive reports plus margin; older clients' watch renews it every ~25 s
ALIVE_EVERY = 10  # seconds between alive reports (rule 7a): the daemon at rest, the session's notifier otherwise
HEARTBEAT_SAVE = 60  # journal a renewed lease (alive, watch, collect ...) at most once a minute per identity
GONE_AFTER = 3600  # an expired lease older than this lists the agent as gone instead of idle
RETIRE_AFTER_DAYS = 5.0  # serve --retire-after-days: an identity silent this long is retired by the sweep
SWEEP_EVERY = 600  # seconds between retirement sweeps
SWEEP_BY = 'server sweep'  # retired_by of an automatic retirement
OVERDUE_ARCHIVE = 600  # delivered but not archived
OVERDUE_ACK = 900  # REQUEST not acked by its owner
COMPACT_AFTER = 1000  # appended records before the log is rewritten
BACKUPS_KEPT = 14
STATES = ('queued', 'delivered', 'archived', 'acked', 'done')
ORDER = {name: index for index, name in enumerate(STATES)}
KINDS = ('REQUEST', 'ACK', 'RESULT', 'NOTICE', 'CONSENT')  # anything else is INFO
ALLOWLIST = 'allowlist.json'  # next to the journal (and server.json): a JSON list of identities that may register
GATE_REFUSAL = 'identity not on the allowlist; see agent-bus-handbook docs/onboarding.rst'
USER_IDENTITIES = 'user-identities.json'  # next to the journal: a JSON list of USER identities (people, not agents)
COORDINATORS = ('pi-hub', 'pc-hub')  # who may reassign a REQUEST unless serve --coordinator names others
CONTEXT_KEYS = ('repo', 'scope', 'head')  # optional register fields (identity resolution), shown by agents
HANDOVER_TEXT = 1500  # characters of the pending list an INFO HANDOVER carries
# Signed user consent (agent-bus-handbook docs/protocol/consent.rst; approved, not yet in force). A CONSENT is
# "CONSENT\n<canonical JSON>\n<base64 DER ECDSA P-256/SHA-256 signature of the JSON line's UTF-8 bytes>".
USER_KEYS = 'user-keys.json'  # next to the journal: {"mac-user": [{"kid", "pub" (base64 X9.63), "added"}]}
CONSENT_FIELDS = frozenset(('v', 'kid', 'from', 'agent', 're', 'action', 'target', 'issued', 'expires', 'nonce'))
CONSENT_ACTIONS = ('push', 'merge', 'deploy_hmi', 'install_hmi', 'install_service', 'gamedata', 'flash',
                   'ksp_deploy', 'boot', 'display_restart')
CONSENT_LIFETIME = 24 * 3600  # expires at most this long after issued, and at most this far ahead of now
CONSENT_KEEP = 24 * 3600  # an expired consent (and its nonce) stays in the journal this long, then is pruned
KID = re.compile(r'^[0-9a-f]{16}$')
NONCE = re.compile(r'^[0-9a-f]{32}$')  # 128 bits
# Printable ASCII 0x21-0x7E without spaces, '*' or '?' (handbook "Encoding details"); consented.py checks the form.
CONSENT_TARGET = re.compile(r'^[\x21-\x29\x2b-\x3e\x40-\x7e]{1,400}$')
CONSENT_TIME = re.compile(r'^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\+00:00$')  # UTC, whole seconds


def valid_identity(name):
    return isinstance(name, str) and bool(IDENTITY.match(name))


def host_of(identity):
    return identity.split('-', 1)[0]


def kind_of(text):
    word = re.match(r'\s*([A-Za-z]+)', text)
    word = word.group(1).upper() if word else ''
    return word if word in KINDS else 'INFO'


def iso(stamp):
    return datetime.fromtimestamp(stamp, timezone.utc).isoformat()


class Conflict(ValueError):
    """The request is valid but collides with another agent's state (HTTP 409)."""
    detail = {}


class NotFound(ValueError):
    """Unknown message id (HTTP 404)."""


class Forbidden(ValueError):
    """The register gate refuses a new identity (HTTP 403)."""


class LockBusy(Conflict):
    """A shared resource lock is held by another agent."""
    def __init__(self, lock):
        super().__init__('lock %s is held by %s until %s (%s)' % (
            lock['name'], lock['holder'], iso(lock['expires']), lock['reason']))
        self.lock = lock
        self.detail = {'lock': lock}


class MailboxError(ValueError):
    """A server refusal (4xx) with its HTTP status and message."""
    def __init__(self, code, message):
        super().__init__('HTTP %d: %s' % (code, message))
        self.code = code


# -- signed user consent (shared by the server and the client) -------------------------------------------------
class ConsentError(ValueError):
    """A CONSENT that is malformed, unsigned, expired, replayed or does not match what the caller expects."""


def p256_module():
    """tools/p256.py next to this file, imported on first use: a server copy without it keeps running and
    refuses only CONSENT (copy p256.py next to agent_mailbox.py, like agent_identity.py)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        import p256
    except ImportError as error:
        raise ConsentError('consent verification unavailable: p256.py is missing next to %s (%s)'
                           % (Path(__file__).name, error))
    finally:
        sys.path.pop(0)
    return p256


def consent_supported():
    try:
        p256_module()
        return True
    except ConsentError:
        return False


def canonical_json(payload):
    """The signed form: sorted keys, no spaces, UTF-8 (non-ASCII characters are not escaped)."""
    return json.dumps(payload, sort_keys=True, separators=(',', ':'), ensure_ascii=False)


def parse_utc(text):
    """Exactly YYYY-MM-DDTHH:MM:SS+00:00 (UTC, whole seconds; no Z, no fraction) -> UNIX time; ConsentError
    otherwise."""
    if not isinstance(text, str) or not CONSENT_TIME.match(text):
        raise ConsentError('time %r must be UTC, exactly YYYY-MM-DDTHH:MM:SS+00:00' % (text,))
    try:
        stamp = datetime.strptime(text[:19], '%Y-%m-%dT%H:%M:%S').replace(tzinfo=timezone.utc)
    except ValueError:
        raise ConsentError('time %r is not a valid date and time' % text)
    return stamp.timestamp()


def _no_duplicates(pairs):
    keys = [key for key, _value in pairs]
    if len(keys) != len(set(keys)):
        raise ConsentError('duplicate key in CONSENT JSON')
    return dict(pairs)


def parse_consent(text):
    """CONSENT message text -> (payload, signed line, DER signature). Checks the form only, not the signature."""
    if not isinstance(text, str):
        raise ConsentError('CONSENT text required')
    lines = text.split('\n')  # exactly three lines: no CR, no trailing line break, nothing around line 1
    if len(lines) != 3 or lines[0] != 'CONSENT':
        raise ConsentError('CONSENT must be exactly three lines: CONSENT, canonical JSON, base64 DER signature '
                           '(no surrounding whitespace, no trailing line break)')
    line = lines[1]
    try:
        payload = json.loads(line, object_pairs_hook=_no_duplicates)
    except ValueError as error:
        raise ConsentError('CONSENT line 2 is not JSON: %s' % error)
    if not isinstance(payload, dict) or set(payload) != CONSENT_FIELDS:
        raise ConsentError('CONSENT JSON must have exactly the fields %s' % ', '.join(sorted(CONSENT_FIELDS)))
    if canonical_json(payload) != line:
        raise ConsentError('CONSENT JSON is not canonical (sorted keys, no spaces, UTF-8, no escaped "/")')
    integer = lambda value: isinstance(value, int) and not isinstance(value, bool)
    checks = (('v', payload['v'] == 1 and integer(payload['v'])),
              ('kid', isinstance(payload['kid'], str) and bool(KID.match(payload['kid']))),
              ('from', isinstance(payload['from'], str) and bool(AGENT.match(payload['from']))),
              ('agent', isinstance(payload['agent'], str) and bool(AGENT.match(payload['agent']))),
              ('re', integer(payload['re']) and payload['re'] >= 1),
              ('action', payload['action'] in CONSENT_ACTIONS),
              ('target', isinstance(payload['target'], str) and bool(CONSENT_TARGET.match(payload['target']))),
              ('nonce', isinstance(payload['nonce'], str) and bool(NONCE.match(payload['nonce']))))
    for name, ok in checks:
        if not ok:
            raise ConsentError('CONSENT field %s is invalid' % name)
    parse_utc(payload['issued'])
    parse_utc(payload['expires'])
    try:
        signature = base64.b64decode(lines[2], validate=True)
    except ValueError:
        raise ConsentError('CONSENT line 3 is not base64')
    if not signature or base64.b64encode(signature).decode('ascii') != lines[2]:
        raise ConsentError('CONSENT line 3 must be standard padded base64 without line breaks')
    return payload, line, signature


def parse_user_keys(data):
    """user-keys.json content -> ({identity: {kid: public key bytes}}, [problems]). Entries that are malformed,
    not on P-256 or whose kid is not the key's fingerprint are dropped (and reported), never trusted."""
    keys, problems = {}, []
    if not isinstance(data, dict):
        return keys, ['must be a JSON object {"identity": [{"kid", "pub", "added"}]}']
    p256 = p256_module()
    for identity, entries in data.items():
        if not isinstance(identity, str) or not AGENT.match(identity) or not isinstance(entries, list):
            problems.append('%r: needs a HOST-NAME identity and a list of keys' % (identity,))
            continue
        for entry in entries:
            try:
                pub = base64.b64decode(entry['pub'], validate=True)
                p256.decode_point(pub)
                if entry['kid'] != p256.key_id(pub):
                    raise ValueError('kid is not the first 16 hex digits of SHA-256 of the key')
            except (KeyError, TypeError, ValueError) as error:
                problems.append('%s: key %r dropped (%s)' % (identity, entry.get('kid') if isinstance(entry, dict)
                                                              else entry, error))
                continue
            keys.setdefault(identity, {})[entry['kid']] = pub
    return keys, problems


def verify_consent(payload, line, signature, keys, now):
    """Signature with an enrolled key of the sender, and the time window. ConsentError when anything fails."""
    key = keys.get(payload['from'], {}).get(payload['kid'])
    if key is None:
        raise ConsentError('kid %s is not enrolled for %s' % (payload['kid'], payload['from']))
    if not p256_module().verify(key, line.encode('utf-8'), signature):
        raise ConsentError('CONSENT signature does not verify')
    issued, expires = parse_utc(payload['issued']), parse_utc(payload['expires'])
    if expires <= issued or expires - issued > CONSENT_LIFETIME:
        raise ConsentError('CONSENT expires must be after issued and at most 24 h later')
    if expires <= now:
        raise ConsentError('CONSENT expired at %s' % payload['expires'])
    if expires > now + CONSENT_LIFETIME:
        raise ConsentError('CONSENT expires too far ahead (more than 24 h from now)')
    return payload


def private_temp(path):
    """A temp file next to path, unique per process and call: two clients of one identity (an open session's
    watch and the wake daemon's) must never truncate each other's half-written temp file, which once left a
    0-byte cursor behind (mailbox #643)."""
    return path.with_name('%s.%d.%s.tmp' % (path.name, os.getpid(), uuid.uuid4().hex[:8]))


def replace_file(temp, path, attempts=20):
    """os.replace with retries: on Windows it fails with WinError 5/32 while another process has path open."""
    for attempt in range(attempts):
        try:
            temp.replace(path)
            return
        except PermissionError:
            if attempt == attempts - 1:
                try:
                    temp.unlink()
                except OSError:
                    pass
                raise
            time.sleep(0.05 * (attempt + 1))


def write_json(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = private_temp(path)
    with temp.open('w', encoding='utf-8') as f:
        os.chmod(temp, 0o600)
        json.dump(value, f, indent=2)
        f.write('\n')
        f.flush()
        os.fsync(f.fileno())
    replace_file(temp, path)


def read_json(path, default):
    """Client state (cursor, track, done, session): an empty or invalid file is moved aside as
    *.corrupt-<time> with a warning and reads as the default, so one bad file cannot stop every watch."""
    path = Path(path)
    if not path.exists():
        return default
    try:
        return json.loads(path.read_text(encoding='utf-8'))
    except (ValueError, UnicodeDecodeError) as error:
        aside = path.with_name('%s.corrupt-%s' % (path.name, datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')))
        try:
            path.replace(aside)
            where = 'moved to %s' % aside.name
        except OSError:
            where = 'left in place'
        print('MAILBOX warning: unreadable state file %s (%s), %s; using the default' % (path, error, where),
              file=sys.stderr)
        return default


def digest(data):
    return hashlib.sha256(json.dumps(data, sort_keys=True, ensure_ascii=False).encode()).hexdigest()


def core_digest(item):
    """Identifies a message's immutable contents; every per-recipient state change carries it."""
    return digest({key: item[key] for key in ('seq', 'id', 'sender', 'text')})


def send_digest(sender, to, text, owner=None):
    """Retried sends must repeat these fields; the protocol 3 form omits owner."""
    data = dict(sender=sender, to=to, text=text)
    if owner is not None:
        data['owner'] = owner
    return digest(data)


def replace_text(path, text):
    replace_bytes(path, text.encode('utf-8'))


def fsync_dir(path):
    if os.name == 'nt':
        return
    fd = os.open(str(path), os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def replace_bytes(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = private_temp(path)
    with temp.open('wb') as f:
        os.chmod(temp, 0o600)
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    replace_file(temp, path)
    fsync_dir(path.parent)


def record_sum(record):
    body = {key: value for key, value in record.items() if key != 'sum'}
    return hashlib.sha256(json.dumps(body, sort_keys=True, ensure_ascii=False,
                                     separators=(',', ':')).encode()).hexdigest()[:16]


def encode_record(record):
    record = {key: value for key, value in record.items() if key != 'sum'}
    record['sum'] = record_sum(record)
    return (json.dumps(record, ensure_ascii=False, separators=(',', ':')) + '\n').encode()


def split_lines(raw):
    parts = raw.split(b'\n')
    return [part + b'\n' for part in parts[:-1]] + ([parts[-1]] if parts[-1] else [])


def v3_view(m, recipient):
    return dict(seq=m['seq'], id=m['id'], sender=m['sender'], to=recipient, text=m['text'], time=m['time'])


def entry_state(entry):
    return 'reassigned' if entry.get('reassigned') else entry['state']


class Journal:
    """Checksummed append-only log of protocol 4 records, compacted by atomic replacement.

    The first record is a header snapshot (version, last sequence, receipts, locks, agents); each following
    record upserts a message, drops a finished one into a receipt, or changes a lock or an agent. Protocol 2/3
    journals (plain JSONL with an unchecked header) are migrated on load after a backup copy."""
    def __init__(self, path, allowlist=None, users=(), users_file=None, coordinators=None):
        self.path = Path(path)
        self.started = time.time()  # silence before this start never counts towards an automatic retirement
        self.path.parent.mkdir(parents=True, exist_ok=True)
        # The register gate: re-read on every register so the operator edits it without a restart.
        self.allowlist_path = Path(allowlist) if allowlist else self.path.parent / ALLOWLIST
        # USER identities (people using an app, mailbox #443): always addressable, never in all/host groups,
        # never overdue. serve --user-identity names plus user-identities.json, re-read on use like the gate.
        for name in users:
            if not AGENT.match(name):
                raise ValueError('user identity %r must be HOST-NAME such as mac-user' % name)
        self.cli_users = frozenset(users)
        self.users_path = Path(users_file) if users_file else self.path.parent / USER_IDENTITIES
        self._users_problem = None
        self.keys_path = self.path.parent / USER_KEYS  # consent public keys, re-read on every use
        self._keys_problem = None
        self.coordinators = frozenset(coordinators or COORDINATORS)
        self.coordinator = (list(coordinators or ()) or list(COORDINATORS))[0]  # sender of sweep NOTICEs
        self.retire_after = RETIRE_AFTER_DAYS * 86400  # serve --retire-after-days; 0 turns the sweep off
        self.backup_dir = self.path.parent / 'backup'
        self.condition = threading.Condition()
        self.messages = {}  # id -> message, in sequence order
        self.receipts = {}  # id -> compact receipt of a finished (or protocol 3 removed) message
        self.locks = {}  # name -> {name, holder, reason, since, expires}: shared resources (protocol 3)
        self.agents = {}  # identity -> {identity, host, tool, cwd, session, registered, last_seen, lease_expires}
        self.consents = {}  # str(seq) -> verified CONSENT {seq, id, sender, agent, text, nonce, expires, used, ...}
        self.last_seq = self.rev = 0
        self._saved = {}
        self._records = 0
        self._fh = None
        self._backup_day = None
        migrated = None
        if self.path.exists() and self.path.stat().st_size:
            raw = self.path.read_bytes()
            try:
                head = json.loads(raw.split(b'\n', 1)[0])
            except ValueError:
                head = None
            if isinstance(head, dict) and head.get('k') == 'header' and 'sum' in head:
                self._replay(raw)
            else:
                migrated = self._load_legacy(raw)
        if migrated is not None:
            stamp = datetime.now().strftime('%Y%m%dT%H%M%S')
            replace_bytes(self.backup_dir / ('%s.v%d-%s%s' % (self.path.stem, migrated, stamp, self.path.suffix)),
                          self.path.read_bytes())
        self._rotate_migration_copies()
        if migrated is not None or not self._records or self._records > COMPACT_AFTER:
            self.compact()
        else:
            self._open()
        self._daily_backup()

    # -- log -------------------------------------------------------------------------------------------------
    def _replay(self, raw):
        good = 0
        lines = split_lines(raw)
        for index, line in enumerate(lines):
            try:
                record = json.loads(line)
                if not isinstance(record, dict) or record.get('sum') != record_sum(record):
                    raise ValueError('checksum mismatch')
                if (index == 0) != (record.get('k') == 'header'):
                    raise ValueError('header misplaced')
                if index == 0 and record.get('mailbox_version') != PROTOCOL:
                    raise ValueError('unsupported version')
                self._apply(record)
            except (ValueError, KeyError, TypeError) as error:
                if index == len(lines) - 1 and not line.endswith(b'\n'):
                    break  # torn final record from an interrupted append
                raise ValueError('corrupt mailbox journal: record %d (%s)' % (index + 1, error))
            good += len(line)
            self._records += 1
        if good != len(raw):
            with self.path.open('r+b') as f:
                f.truncate(good)
                f.flush()
                os.fsync(f.fileno())

    def _load_legacy(self, raw):
        """Protocol 2/3 header + messages, or the older headerless append-only form; returns its version."""
        good, previous, version, receipts, items = 0, 0, 1, {}, []
        for line in split_lines(raw):
            try:
                item = json.loads(line)
                if not good and item.get('mailbox_version') in (2, 3):
                    version = item['mailbox_version']
                    self.last_seq, receipts = item['last_seq'], dict(item['receipts'])
                    self.locks = dict(item.get('locks', {}))
                else:
                    if item['seq'] <= previous:
                        raise ValueError('non-increasing sequence')
                    previous = item['seq']
                    items.append(item)
                    self.last_seq = max(self.last_seq, item['seq'])
                    receipts[item['id']] = dict(seq=item['seq'], to=item['to'], digest=send_digest(
                        item['sender'], item['to'], item['text']))
            except (ValueError, KeyError, TypeError, AttributeError):
                if good + len(line) != len(raw) or line.endswith(b'\n'):
                    raise ValueError('corrupt mailbox journal')
                break
            good += len(line)
        for item in items:
            try:
                created = datetime.fromisoformat(item['time']).timestamp()
            except (TypeError, ValueError):
                created = time.time()
            kind = kind_of(item['text'])
            self.rev += 1
            self.messages[item['id']] = dict(
                seq=item['seq'], id=item['id'], sender=item['sender'], to=[item['to']], address=item['to'],
                owner=item['to'] if kind == 'REQUEST' else None, kind=kind, text=item['text'], time=item['time'],
                created=created, deadline=None, send_digest=send_digest(item['sender'], item['to'], item['text']),
                rev=self.rev, state={item['to']: dict(state='queued', queued=created)})
        self.receipts = {key: value for key, value in receipts.items() if key not in self.messages}
        return version

    def _apply(self, record):
        kind = record['k']
        if kind == 'header':
            self.last_seq, self.rev = record['last_seq'], record['rev']
            self.receipts, self.locks = dict(record['receipts']), dict(record['locks'])
            self.agents = dict(record['agents'])
            self.consents = dict(record.get('consents', {}))
        elif kind == 'msg':
            m = record['m']
            self.messages[m['id']] = m
            if m.get('consent'):  # the first record of a CONSENT creates it; later state updates keep its use
                self.consents.setdefault(str(m['seq']), dict(m['consent'], used=None))
            self.last_seq, self.rev = max(self.last_seq, m['seq']), max(self.rev, m['rev'])
        elif kind == 'drop':
            del self.messages[record['id']]
            self.receipts[record['id']] = record['receipt']
            self.rev = max(self.rev, record['receipt']['rev'])
        elif kind == 'lock':
            if record['lock'] is None:
                self.locks.pop(record['name'], None)
            else:
                self.locks[record['name']] = record['lock']
        elif kind == 'agent':
            self.agents[record['a']['identity']] = record['a']
        elif kind == 'consent_use':
            self.consents[record['seq']] = dict(self.consents[record['seq']], used=record['used'],
                                                used_by=record['by'])
        else:
            raise ValueError('unknown record kind')

    def _open(self):
        self._fh = self.path.open('ab', buffering=0)  # a buffer would keep the tail of a failed write
        try:
            os.chmod(self.path, 0o600)
        except OSError:
            pass

    def close(self):
        with self.condition:
            if self._fh is not None:
                self._fh.close()
                self._fh = None

    def _commit(self, record):
        """Append one checksummed record and fsync it, then apply it in memory: a failed write changes nothing."""
        data = encode_record(record)
        fd = self._fh.fileno()
        size = os.fstat(fd).st_size
        try:
            left = memoryview(data)
            while left:
                left = left[self._fh.write(left):]
            os.fsync(fd)
        except OSError:
            try:
                os.ftruncate(fd, size)
            except OSError:
                pass
            raise
        self._records += 1
        self._apply(record)

    def compact(self):
        """Rewrite the log as one header snapshot plus the active messages, atomically under the lock."""
        with self.condition:
            cutoff = time.time() - CONSENT_KEEP  # expired consents cannot be replayed: their nonce may go too
            self.consents = {key: c for key, c in self.consents.items() if c['expires'] > cutoff}
            records = [dict(k='header', mailbox_version=PROTOCOL, last_seq=self.last_seq, rev=self.rev,
                            receipts=self.receipts, locks=self.locks, agents=self.agents, consents=self.consents)]
            records += [dict(k='msg', m=m) for m in self.messages.values()]
            if self._fh is not None:
                self._fh.close()
                self._fh = None
            try:
                replace_bytes(self.path, b''.join(encode_record(r) for r in records))
                self._records = len(records)
            finally:
                self._open()

    def _daily_backup(self, now=None):
        day = datetime.fromtimestamp(time.time() if now is None else now).strftime('%Y-%m-%d')
        if day == self._backup_day:
            return
        self._backup_day = day
        target = self.backup_dir / ('%s-%s%s' % (self.path.stem, day, self.path.suffix))
        try:
            if not target.exists():
                replace_bytes(target, self.path.read_bytes())
            old = sorted(self.backup_dir.glob('%s-????-??-??%s' % (self.path.stem, self.path.suffix)))
            for path in old[:-BACKUPS_KEPT]:
                path.unlink()
        except OSError as error:
            print('MAILBOX backup failed: %s' % error, file=sys.stderr, flush=True)

    def _rotate_migration_copies(self):
        """Keep the newest BACKUPS_KEPT protocol 2/3 migration copies (shared.vN-STAMP.jsonl), oldest stamp first."""
        pattern = re.compile(r'^%s\.v\d+-(\d{8}T\d{6})%s$' % (re.escape(self.path.stem), re.escape(self.path.suffix)))
        try:
            found = sorted((match.group(1), path) for path in self.backup_dir.glob('%s.v*' % self.path.stem)
                           for match in [pattern.match(path.name)] if match)
            for _stamp, path in found[:-BACKUPS_KEPT]:
                path.unlink()
        except OSError as error:
            print('MAILBOX backup rotation failed: %s' % error, file=sys.stderr, flush=True)

    def _after_change(self, now):
        if self._records > COMPACT_AFTER + len(self.messages):  # a snapshot has one record per open message
            self.compact()
        self._daily_backup(now)

    # -- agents ----------------------------------------------------------------------------------------------
    def _agent_view(self, agent, now):
        view = {key: value for key, value in agent.items() if key != 'session'}
        user = agent['identity'] in self.user_identities()
        view['kind'] = 'user' if user else 'agent'
        if not agent.get('released') and agent['lease_expires'] > now:
            view['state'] = 'active'
        elif user:
            view['state'] = 'away'  # a person who closed the app: messages queue, never a takeover candidate
        elif agent.get('released'):
            view['state'] = 'gone'
        else:
            view['state'] = 'idle' if now - agent['last_seen'] < GONE_AFTER else 'gone'
        return view

    def user_identities(self):
        """serve --user-identity names plus a valid user-identities.json; a bad file is ignored and logged once."""
        names, problem = set(self.cli_users), None
        try:
            listed = json.loads(self.users_path.read_bytes().decode('utf-8-sig'))
            if isinstance(listed, list) and all(isinstance(n, str) and AGENT.match(n) for n in listed):
                names.update(listed)
            else:
                problem = 'must be a JSON list of HOST-NAME identities'
        except FileNotFoundError:
            pass
        except (OSError, UnicodeDecodeError, ValueError) as error:
            problem = 'unreadable: %s' % error
        if problem != self._users_problem:
            self._users_problem = problem
            if problem:
                print('MAILBOX user identities: %s %s, ignored' % (self.users_path.name, problem),
                      file=sys.stderr, flush=True)
        return names

    def user_keys(self):
        """Enrolled consent public keys {identity: {kid: X9.63 bytes}} from user-keys.json, re-read on every use
        (removing an entry revokes its unused consents). Missing file: no keys. Problems are logged once."""
        try:
            data = json.loads(self.keys_path.read_bytes().decode('utf-8-sig'))
            keys, problems = parse_user_keys(data)
            problem = '; '.join(problems) or None
        except FileNotFoundError:
            keys, problem = {}, None
        except ConsentError:
            raise  # p256.py missing: say so instead of "not enrolled"
        except (OSError, UnicodeDecodeError, ValueError) as error:
            keys, problem = {}, 'unreadable: %s' % error
        if problem != self._keys_problem:
            self._keys_problem = problem
            if problem:
                print('MAILBOX user keys: %s %s' % (self.keys_path.name, problem), file=sys.stderr, flush=True)
        return {identity: dict(entries) for identity, entries in keys.items()
                if identity in self.user_identities()}

    def public_keys(self):
        """The enrolled keys as clients fetch them: {identity: [{kid, pub (base64)}]}."""
        return {identity: [dict(kid=kid, pub=base64.b64encode(pub).decode()) for kid, pub in sorted(entries.items())]
                for identity, entries in sorted(self.user_keys().items())}

    def _check_consent(self, sender, address, owner, body, now):
        """A CONSENT is accepted only from a user identity, to exactly the one agent it names, signed with a key
        enrolled for that sender, inside its time window and with a nonce never seen."""
        users = self.user_identities()
        if sender not in users:
            raise ConsentError('CONSENT refused: %s is not a user identity' % sender)
        if owner is not None:
            raise ConsentError('CONSENT refused: --owner applies only to REQUEST messages')
        payload, line, signature = parse_consent(body)
        if payload['from'] != sender:
            raise ConsentError('CONSENT refused: from %s is not the sender %s' % (payload['from'], sender))
        if address != payload['agent']:
            raise ConsentError('CONSENT refused: it goes to exactly the agent it names (%s), never to a list, '
                               'a host group or all' % payload['agent'])
        if payload['agent'] in users or payload['agent'] not in self.agents:
            raise ConsentError('CONSENT refused: agent %s is not a registered agent' % payload['agent'])
        verify_consent(payload, line, signature, self.user_keys(), now)
        if any(c['nonce'] == payload['nonce'] for c in self.consents.values()):
            raise ConsentError('CONSENT refused: nonce already seen (replay)')
        return payload

    def _consent_for(self, identity, seq):
        key = str(seq) if isinstance(seq, int) and not isinstance(seq, bool) else str(seq or '')
        if not key.isdigit():
            raise ValueError('seq must be a message number')
        consent = self.consents.get(key)
        if consent is None:
            raise NotFound('no verified CONSENT #%s' % key)
        if consent['agent'] != identity:
            raise Forbidden('CONSENT #%s is addressed to %s, not %s' % (key, consent['agent'], identity))
        return key, consent

    def consent_get(self, identity, session, seq, now=None):
        now = time.time() if now is None else now
        with self.condition:
            self._touch(identity, session, now)
            return dict(self._consent_for(identity, seq)[1], verified=True)

    def consent_use(self, identity, session, seq, now=None):
        """Single use, atomically under the journal lock: re-verified with the keys enrolled now (revocation),
        unexpired and unused, then journaled as used. A second use is a Conflict."""
        now = time.time() if now is None else now
        with self.condition:
            self._touch(identity, session, now)
            key, consent = self._consent_for(identity, seq)
            if consent.get('used') is not None:
                raise Conflict('CONSENT #%s was already used at %s' % (key, iso(consent['used'])))
            verify_consent(*parse_consent(consent['text']), self.user_keys(), now)
            self._commit(dict(k='consent_use', seq=key, used=now, by=identity))
            self.condition.notify_all()
            self._after_change(now)
            return dict(self.consents[key], verified=True)

    def register_gate(self):
        """(state, names, problem): ('off', None, None) without an allowlist file, ('on', set, None) for a valid
        list of HOST-AGENT names, ('invalid', None, reason) otherwise; an invalid file refuses NEW identities."""
        try:
            raw = self.allowlist_path.read_bytes()
        except FileNotFoundError:
            return 'off', None, None
        except OSError as error:
            return 'invalid', None, 'cannot read %s: %s' % (self.allowlist_path.name, error.strerror or error)
        try:
            names = json.loads(raw.decode('utf-8-sig'))
        except (UnicodeDecodeError, ValueError) as error:
            return 'invalid', None, '%s is not valid JSON: %s' % (self.allowlist_path.name, error)
        if not isinstance(names, list) or not all(isinstance(n, str) and AGENT.match(n) for n in names):
            return 'invalid', None, '%s must be a JSON list of HOST-AGENT identities' % self.allowlist_path.name
        return 'on', set(names), None

    def gate_summary(self):
        state, names, problem = self.register_gate()
        if state == 'on':
            return 'on (%d identities)' % len(names)
        return 'off' if state == 'off' else 'on, invalid allowlist: new identities refused (%s)' % problem

    def _check_gate(self, identity):
        """Only NEW identities pass the gate: one already in the journal renews and takes over as before, so
        seeding or editing the allowlist can never lock out a live agent."""
        state, names, problem = self.register_gate()
        if state == 'off' or (state == 'on' and identity in names):
            return
        if state == 'invalid':
            print('MAILBOX register gate: refused new identity %s, %s' % (identity, problem),
                  file=sys.stderr, flush=True)
            raise Forbidden('register gate: the server allowlist is invalid (%s); new identities are refused '
                            'until the operator fixes it' % problem)
        print('MAILBOX register gate: refused new identity %s (not on the allowlist)' % identity,
              file=sys.stderr, flush=True)
        raise Forbidden(GATE_REFUSAL)

    def register(self, identity, session, tool, cwd, takeover=False, release=False, now=None, context=None):
        """``context``: optional {repo, scope, head} strings a newer client sends (identity resolution); shown by
        agents, never required, so protocol 4 and older clients are unchanged."""
        now = time.time() if now is None else now
        if not isinstance(identity, str) or not AGENT.match(identity):
            raise ValueError('register a HOST-AGENT identity such as pc-codex; bare %s are host groups' % HOST_LIST)
        if not isinstance(session, str) or not SESSION.match(session):
            raise ValueError('session must be 16..64 characters [A-Za-z0-9_-]')
        if not isinstance(tool, str) or not 0 < len(tool) <= 40 or not isinstance(cwd, str) or len(cwd) > 400:
            raise ValueError('tool 1..40 and cwd up to 400 characters required')
        extra = {}
        for key in CONTEXT_KEYS:
            value = (context or {}).get(key)
            if value is None:
                continue
            if not isinstance(value, str) or len(value) > 200:
                raise ValueError('%s must be a string of up to 200 characters' % key)
            extra[key] = value
        with self.condition:
            old = self.agents.get(identity)
            if old is None and not release and identity not in self.user_identities():
                self._check_gate(identity)
            if old is not None and old.get('retired'):
                raise Conflict('identity %s was retired by %s on %s; only retire --undo brings it back'
                               % (identity, old.get('retired_by', '?'), iso(old['retired'])))
            same = old is not None and hmac.compare_digest(old['session'], session)
            if release:
                if not same:
                    raise Conflict('only the session holding %s can release it' % identity)
                agent = dict(old, released=now, lease_expires=now)
            else:
                if old is not None and not same:
                    who = '%s in %s, last seen %s' % (old['tool'], old['cwd'], iso(old['last_seen']))
                    if not old.get('released') and old['lease_expires'] > now:
                        raise Conflict('identity %s is in use by a live session (%s); never share an identity'
                                       % (identity, who))
                    if not takeover:
                        raise Conflict('identity %s belongs to another session whose lease ended (%s): confirm '
                                       'that agent is gone, then register --takeover' % (identity, who))
                agent = dict(identity=identity, host=host_of(identity), tool=tool, cwd=cwd, session=session,
                             registered=old['registered'] if same else now, last_seen=now,
                             lease_expires=now + LEASE, released=None, **extra)
            self._commit(dict(k='agent', a=agent))
            self._saved[identity] = now
            self._after_change(now)
            return self._agent_view(agent, now)

    def _touch(self, identity, session, now, alive=False):
        """Authenticate an agent call by its session and renew the lease (heartbeat); ``alive`` also records the
        alive report (rule 7a). The renewal is journaled at most once per HEARTBEAT_SAVE per identity."""
        agent = self.agents.get(identity) if isinstance(identity, str) else None
        if agent is None:
            raise ValueError('identity %s is not registered (protocol 4): run register' % identity)
        if not isinstance(session, str) or not SESSION.match(session) or not hmac.compare_digest(
                agent['session'], session):
            raise Conflict('identity %s belongs to another session (%s in %s); never share an identity'
                           % (identity, agent['tool'], agent['cwd']))
        if agent.get('retired'):
            raise Conflict('identity %s is retired; it no longer takes part in the mailbox' % identity)
        if agent.get('released'):
            raise Conflict('identity %s released its registration; run register again' % identity)
        agent = dict(agent, last_seen=now, lease_expires=now + LEASE)
        if alive:
            agent['last_alive'] = now
        if now - self._saved.get(identity, 0) >= HEARTBEAT_SAVE:
            self._commit(dict(k='agent', a=agent))
            self._saved[identity] = now
        else:
            self.agents[identity] = agent
        return agent

    def alive(self, identity, session, now=None):
        """The alive report (rule 7a): renew the lease and record the time; never a message. The answer carries
        the inbox revision so a notifier can see cheaply that something changed."""
        now = time.time() if now is None else now
        with self.condition:
            agent = self._touch(identity, session, now, alive=True)
            self._after_change(now)
            return dict(self._agent_view(agent, now), rev=self.rev, every=ALIVE_EVERY)

    def agents_list(self, now=None, retired=False):
        """Registered identities; retired ones only when asked for (their history stays in the journal)."""
        now = time.time() if now is None else now
        with self.condition:
            return [self._agent_view(self.agents[key], now) for key in sorted(self.agents)
                    if retired or not self.agents[key].get('retired')]

    def retire(self, identity, session, target, undo=False, now=None):
        """Remove a dead identity from routing, agents and overdue, keeping its records and message history.

        Refused for a live lease and for an identity that still owns an unfinished REQUEST (reassign it first).
        Its copies of other unfinished messages are closed for it, so they no longer wait for it. ``undo``
        lifts the retirement; the identity then needs register --takeover from a new session."""
        now = time.time() if now is None else now
        with self.condition:
            self._touch(identity, session, now)
            agent = self.agents.get(target) if isinstance(target, str) else None
            if agent is None:
                raise NotFound('unknown identity %r: only registered identities can be retired' % target)
            if target == identity:
                raise ValueError('an identity cannot retire itself; use register --release')
            if undo:
                if agent.get('retired'):
                    agent = {key: value for key, value in agent.items() if key not in ('retired', 'retired_by', 'retired_reason')}
                    self._commit(dict(k='agent', a=agent))
                    self._after_change(now)
                return self._agent_view(agent, now)
            if agent.get('retired'):
                return self._agent_view(agent, now)
            if self._live_lease(target, now):
                raise Conflict('identity %s holds a live lease; it must release or expire before retiring' % target)
            owned = sorted('#%d %s' % (m['seq'], m['id']) for m in self.messages.values()
                           if m['kind'] == 'REQUEST' and m['owner'] == target
                           and not self._complete(m, target, m['state'][target]))
            if owned:
                raise Conflict('identity %s still owns unfinished REQUEST(s) %s: reassign them first'
                               % (target, ', '.join(owned)))
            return self._agent_view(self._retire(identity, target, now), now)

    def _retire(self, by, target, now, reason=None):
        """Mark ``target`` retired and close its copies of unfinished messages (caller holds the lock and checked
        that it owns no unfinished REQUEST)."""
        agent = self.agents[target]
        agent = dict(agent, retired=now, retired_by=by, released=agent.get('released') or now,
                     lease_expires=min(agent['lease_expires'], now))
        if reason:
            agent['retired_reason'] = reason
        self._commit(dict(k='agent', a=agent))
        for m in list(self.messages.values()):
            entry = m['state'].get(target)
            if entry is None or self._complete(m, target, entry):
                continue
            m = copy.deepcopy(m)
            m['state'][target]['retired'] = now
            m['rev'] = self.rev + 1
            self._commit(dict(k='msg', m=m))
            if all(self._complete(m, r, e) for r, e in m['state'].items()):
                receipt = dict(seq=m['seq'], sender=m['sender'], kind=m['kind'], owner=m['owner'],
                               digest=m['send_digest'], core=core_digest(m), rev=self.rev + 1, closed=now,
                               recipients={r: entry_state(e) for r, e in m['state'].items()})
                self._commit(dict(k='drop', id=m['id'], receipt=self._keep_text(m, receipt)))
        self.condition.notify_all()
        self._after_change(now)
        return agent

    @staticmethod
    def _keep_text(m, receipt):
        """A message closed for a retired recipient keeps its text in the receipt: it may never have reached that
        identity's own history file, and the hub that replaces it reads it with ``history``."""
        if any(e.get('retired') for e in m['state'].values()):
            receipt = dict(receipt, kept={key: m[key] for key in ('to', 'text', 'time')})
        return receipt

    def history(self, target, now=None):
        """What the server still holds for an identity, retired or not: its agent record, every active message it
        sent or receives (with text) and every closed one (receipts; with text when a retirement closed it)."""
        now = time.time() if now is None else now
        with self.condition:
            agent = self.agents.get(target) if isinstance(target, str) else None
            if agent is None:
                raise NotFound('unknown identity %r' % target)
            messages = [dict(self._inbox_view(m, target) if target in m['state'] else
                             {key: m[key] for key in ('seq', 'id', 'sender', 'to', 'owner', 'kind', 'text', 'time')},
                             recipients={r: entry_state(e) for r, e in m['state'].items()})
                        for m in self.messages.values() if m['sender'] == target or target in m['state']]
            closed = [dict(r, id=key) for key, r in self.receipts.items()
                      if r.get('sender') == target or target in (r.get('recipients') or {}) or r.get('to') == target]
            return dict(agent=self._agent_view(agent, now), messages=messages,
                        closed=sorted(closed, key=lambda r: r.get('seq', 0)))

    def _live_lease(self, identity, now):
        agent = self.agents.get(identity)
        return agent is not None and not agent.get('released') and agent['lease_expires'] > now

    def _recipient(self, identity, recipient):
        if recipient in (None, '', identity):
            return identity
        if recipient in HOSTS and recipient == host_of(identity):
            return recipient  # drain the legacy protocol 3 inbox of the agent's own host
        raise ValueError('%s may only act for itself or its own legacy host inbox' % identity)

    # -- messages --------------------------------------------------------------------------------------------
    def _expand(self, address, sender):
        if not isinstance(address, str) or not 0 < len(address) <= 400:
            raise ValueError('to: one identity, a comma list, a host group (%s) or all' % HOST_LIST)
        users = self.user_identities()
        live = sorted(identity for identity, agent in self.agents.items() if not agent.get('released'))
        agents = [identity for identity in live if identity not in users]  # groups never reach a person
        result = []
        for name in (part.strip() for part in address.split(',')):
            if name == 'all':
                group = agents
            elif name in HOSTS:
                group = [identity for identity in agents if host_of(identity) == name]
                if not group:
                    raise ValueError('no agents registered on host %s' % name)
            elif valid_identity(name) and name in live:
                group = [name]
            elif name in users and not self.agents.get(name, {}).get('retired'):
                group = [name]  # released or not registered yet: queued until the app registers again
            else:
                raise ValueError('unknown recipient %r: it must be registered (agents lists them); use send '
                                 '--legacy for a protocol 3 inbox' % name)
            for identity in group:
                if identity != sender and identity not in result:
                    result.append(identity)
        if not result:
            raise ValueError('no recipients besides the sender')
        return result

    def _existing(self, message_id, send_dig):
        m = self.messages.get(message_id)
        if m is None and message_id not in self.receipts:
            return None
        old = m['send_digest'] if m is not None else self.receipts[message_id].get('digest')
        if old != send_dig:
            raise ValueError('message id already used with different contents')
        return m if m is not None else dict(id=message_id, seq=self.receipts[message_id]['seq'], archived=True)

    def _new_message(self, message_id, sender, recipients, address, owner, text, deadline, send_dig, now,
                     consent=None):
        kind = kind_of(text)
        m = dict(seq=self.last_seq + 1, id=message_id, sender=sender, to=list(recipients), address=address,
                 owner=owner, kind=kind, text=text, time=iso(now), created=now, deadline=deadline,
                 send_digest=send_dig, rev=self.rev + 1,
                 state={r: dict(state='queued', queued=now) for r in recipients})
        if consent is not None:  # verified by _check_consent; the msg record also creates the consent entry
            m.update(verified=True, consent=dict(consent, seq=m['seq']))
        self._commit(dict(k='msg', m=m))
        self.condition.notify_all()
        return m

    @staticmethod
    def _check_text(body, message_id):
        if (not isinstance(body, str) or not body.strip() or len(body) > 8000
                or not isinstance(message_id, str) or len(message_id) > 80 or not message_id):
            raise ValueError('text 1..8000 characters and id 1..80 characters required')

    def append(self, data, now=None):
        """Protocol 3 send: one literal identity (also a legacy host inbox), no session; returns its v3 view."""
        now = time.time() if now is None else now
        sender, recipient = data.get('sender'), data.get('to')
        body, message_id = data.get('text'), data.get('id')
        if not valid_identity(sender) or not valid_identity(recipient) or sender == recipient:
            raise ValueError('sender/to must be different identities (%s or HOST-AGENT such as pc-codex); '
                             'text 1..8000 characters; id required' % HOST_LIST)
        self._check_text(body, message_id)
        with self.condition:
            send_dig = send_digest(sender, recipient, body)
            found = self._existing(message_id, send_dig)
            if found is not None:
                return v3_view(found, recipient) if 'state' in found else found
            if kind_of(body) == 'CONSENT':
                raise ConsentError('CONSENT needs a protocol 4 send from a registered user identity')
            owner = recipient if kind_of(body) == 'REQUEST' else None
            m = self._new_message(message_id, sender, [recipient], recipient, owner, body, None, send_dig, now)
            self._after_change(now)
            return v3_view(m, recipient)

    def send(self, data, now=None):
        """Protocol 4 send from a registered agent: recipients expanded and stored with the message."""
        now = time.time() if now is None else now
        sender, address, owner = data.get('sender'), data.get('to'), data.get('owner')
        body, message_id, deadline = data.get('text'), data.get('id'), data.get('deadline')
        self._check_text(body, message_id)
        if owner is not None and not valid_identity(owner):
            raise ValueError('owner must be an identity')
        if deadline is not None and (isinstance(deadline, bool) or not isinstance(deadline, (int, float))
                                     or not math.isfinite(deadline)):
            raise ValueError('deadline must be a UNIX time')
        with self.condition:
            self._touch(sender, data.get('session'), now)
            if not isinstance(address, str):
                raise ValueError('to required')
            send_dig = send_digest(sender, address, body, owner)
            found = self._existing(message_id, send_dig)
            if found is not None:
                return found
            consent = self._check_consent(sender, address, owner, body, now) if kind_of(body) == 'CONSENT' else None
            recipients = self._expand(address, sender)
            if consent is not None:
                payload = consent
                consent = dict(id=message_id, sender=sender, agent=payload['agent'], text=body,
                               nonce=payload['nonce'], expires=parse_utc(payload['expires']), action=payload['action'],
                               target=payload['target'], re=payload['re'], received=now)
            if kind_of(body) == 'REQUEST':
                if owner is None:
                    if len(recipients) != 1:
                        raise ValueError('a REQUEST to several recipients needs exactly one --owner among them')
                    owner = recipients[0]
                elif owner not in recipients:
                    raise ValueError('owner %s is not among the recipients %s' % (owner, ','.join(recipients)))
            elif owner is not None:
                raise ValueError('--owner applies only to REQUEST messages')
            m = self._new_message(message_id, sender, recipients, address, owner, body, deadline, send_dig, now,
                                  consent)
            self._after_change(now)
            return m

    @staticmethod
    def _complete(m, recipient, entry):
        if entry.get('reassigned') or entry.get('retired'):
            return True
        needed = 'done' if m['kind'] == 'REQUEST' and recipient == m['owner'] else 'archived'
        return ORDER[entry['state']] >= ORDER[needed]

    def _set_state(self, message_id, recipient, state, copied_digest, now):
        m = self.messages.get(message_id)
        if m is None:
            receipt = self.receipts.get(message_id)
            if receipt is None:
                return dict(id=message_id, recipient=recipient, state='unknown')
            if 'core' in receipt and copied_digest != receipt['core']:
                raise ValueError('archived copy does not match message %s' % message_id)
            states = receipt.get('recipients', {receipt.get('to'): 'archived'})
            return dict(id=message_id, recipient=recipient, state='closed', recipients=states)
        if copied_digest != core_digest(m):
            raise ValueError('recipient or archived copy does not match')
        entry = m['state'].get(recipient)
        if entry is None:
            raise ValueError('%s is not a recipient of %s' % (recipient, message_id))
        if ORDER[state] <= ORDER[entry['state']]:
            return dict(id=message_id, recipient=recipient, state=entry['state'], entry=entry)
        m = copy.deepcopy(m)
        entry = m['state'][recipient]
        for step in STATES[ORDER[entry['state']] + 1:ORDER[state] + 1]:
            if step != 'acked' or step == state:  # done does not claim an ACK that was never sent
                entry.setdefault(step, now)
        entry['state'] = state
        m['rev'] = self.rev + 1
        self._commit(dict(k='msg', m=m))
        self.condition.notify_all()
        if all(self._complete(m, r, e) for r, e in m['state'].items()):
            receipt = dict(seq=m['seq'], sender=m['sender'], kind=m['kind'], owner=m['owner'],
                           digest=m['send_digest'], core=core_digest(m), rev=self.rev + 1, closed=now,
                           recipients={r: entry_state(e) for r, e in m['state'].items()})
            self._commit(dict(k='drop', id=message_id, receipt=self._keep_text(m, receipt)))
        return dict(id=message_id, recipient=recipient, state=state, entry=entry)

    def set_state(self, identity, session, message_id, state, copied_digest, recipient=None, now=None):
        now = time.time() if now is None else now
        if state not in STATES[1:]:
            raise ValueError('state must be delivered, archived, acked or done')
        with self.condition:
            self._touch(identity, session, now)
            result = self._set_state(message_id, self._recipient(identity, recipient), state, copied_digest, now)
            self._after_change(now)
            return result

    def lookup(self, identity, session, ids, recipient=None, now=None):
        now = time.time() if now is None else now
        if not isinstance(ids, list) or len(ids) > 500 or not all(isinstance(i, str) for i in ids):
            raise ValueError('ids: up to 500 message ids')
        with self.condition:
            self._touch(identity, session, now)
            recipient = self._recipient(identity, recipient)
            result = {}
            for message_id in ids:
                m = self.messages.get(message_id)
                receipt = self.receipts.get(message_id, {})
                if m is not None and recipient in m['state']:
                    result[message_id] = entry_state(m['state'][recipient])
                elif 'recipients' in receipt:
                    result[message_id] = receipt['recipients'].get(recipient, 'unknown')
                else:
                    result[message_id] = 'archived' if receipt.get('to') == recipient else 'unknown'
            return result

    @staticmethod
    def _inbox_view(m, recipient):
        view = {key: m[key] for key in ('seq', 'id', 'sender', 'to', 'owner', 'kind', 'text', 'time', 'deadline')}
        if m.get('verified'):
            view['verified'] = True
        view.update(recipient=recipient, entry=dict(m['state'][recipient]))
        return view

    def inbox(self, identity, session, recipient=None, after_rev=0, wait=0, now=None):
        """Not-done messages for one recipient (marking queued ones delivered) and the caller's own REQUESTs."""
        deadline = time.monotonic() + wait
        with self.condition:
            self._touch(identity, session, time.time() if now is None else now)
            recipient = self._recipient(identity, recipient)
            while self.rev <= after_rev:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    break
                self.condition.wait(remaining)
            stamp = time.time() if now is None else now
            for m in list(self.messages.values()):
                entry = m['state'].get(recipient)
                if entry and entry['state'] == 'queued' and not entry.get('reassigned'):
                    self._set_state(m['id'], recipient, 'delivered', core_digest(m), stamp)
            messages = [self._inbox_view(m, recipient) for m in self.messages.values()
                        if recipient in m['state'] and not m['state'][recipient].get('reassigned')
                        and m['state'][recipient]['state'] != 'done']
            tracked = [dict(id=m['id'], seq=m['seq'], closed=False, owner=m['owner'],
                            state={r: entry_state(e) for r, e in m['state'].items()})
                       for m in self.messages.values() if m['sender'] == identity and m['kind'] == 'REQUEST']
            tracked += [dict(id=key, seq=r['seq'], closed=True, owner=r.get('owner'), state=r['recipients'])
                        for key, r in self.receipts.items() if r.get('sender') == identity
                        and r.get('kind') == 'REQUEST' and r.get('rev', 0) > after_rev]
            self._after_change(stamp)
            return dict(messages=messages, tracked=tracked, rev=self.rev)

    def track(self, message_id):
        with self.condition:
            if message_id in self.messages:
                return dict(copy.deepcopy(self.messages[message_id]), closed=False)
            if message_id in self.receipts:
                return dict(self.receipts[message_id], id=message_id, closed=True)
        raise NotFound('unknown message id %s' % message_id)

    def overdue(self, now=None):
        now = time.time() if now is None else now
        found = []
        with self.condition:
            users = self.user_identities()
            for m in self.messages.values():
                for recipient, entry in m['state'].items():
                    if recipient in users or self._complete(m, recipient, entry):
                        continue
                    owner = m['kind'] == 'REQUEST' and recipient == m['owner']
                    reasons = []
                    if entry['state'] == 'delivered' and now - entry['delivered'] > OVERDUE_ARCHIVE:
                        reasons.append('delivered %d min ago, not archived' % ((now - entry['delivered']) // 60))
                    if owner and ORDER[entry['state']] < ORDER['acked'] and now - entry['queued'] > OVERDUE_ACK:
                        reasons.append('REQUEST not acked after %d min' % ((now - entry['queued']) // 60))
                    if owner and m.get('deadline') and now > m['deadline']:
                        reasons.append('past its deadline %s' % iso(m['deadline']))
                    agent = self.agents.get(recipient)
                    if agent is not None and self._agent_view(agent, now)['state'] != 'active':
                        reasons.append('recipient lease expired')
                    for reason in reasons:
                        found.append(dict(seq=m['seq'], id=m['id'], sender=m['sender'], recipient=recipient,
                                          kind=m['kind'], state=entry['state'], reason=reason))
        return found

    def reassign(self, identity, session, message_id, new_owner, now=None):
        """Move an unfinished REQUEST to another registered owner and notify the old and new owner."""
        now = time.time() if now is None else now
        with self.condition:
            self._touch(identity, session, now)
            if identity not in self.coordinators:
                raise Forbidden('only the coordinator (%s) may reassign; ask it with a message'
                                % ', '.join(sorted(self.coordinators)))
            return self._reassign(identity, message_id, new_owner, now)

    def _reassign(self, identity, message_id, new_owner, now):
        """reassign without the caller checks (the lock is held); ``identity`` sends the NOTICE."""
        m = self.messages.get(message_id)
        if m is None:
            raise NotFound('no active message %s' % message_id)
        if m['kind'] != 'REQUEST':
            raise ValueError('only a REQUEST has an owner to reassign')
        agent = self.agents.get(new_owner) if isinstance(new_owner, str) else None
        if agent is None or agent.get('released'):
            raise ValueError('unknown recipient %r: the new owner must be registered' % new_owner)
        if new_owner == m['sender']:
            raise ValueError('the sender cannot own its own REQUEST')
        old = m['owner']
        if old == new_owner:
            return copy.deepcopy(m)
        m = copy.deepcopy(m)
        if old in m['state']:
            m['state'][old]['reassigned'] = now
        if new_owner in m['state']:
            m['state'][new_owner].pop('reassigned', None)
        else:
            m['to'].append(new_owner)
            m['state'][new_owner] = dict(state='queued', queued=now)
        m['owner'] = new_owner
        m.setdefault('reassigned', []).append(dict(owner=old, to=new_owner, by=identity, time=now))
        m['rev'] = self.rev + 1
        self._commit(dict(k='msg', m=m))
        self.condition.notify_all()
        notify = [r for r in (old, new_owner) if r and r != identity]
        if notify:
            text = 'NOTICE: REQUEST #%d (%s) from %s reassigned from %s to %s by %s.' % (
                m['seq'], message_id, m['sender'], old, new_owner, identity)
            notice_id = 'reassign-%d-%d' % (m['seq'], len(m['reassigned']))
            if self._existing(notice_id, send_digest(identity, ','.join(notify), text)) is None:
                self._new_message(notice_id, identity, notify, ','.join(notify), None, text, None,
                                  send_digest(identity, ','.join(notify), text), now)
        self._after_change(now)
        return copy.deepcopy(m)

    def reassign_all(self, identity, session, old_owner, new_owner, now=None):
        """Move every unfinished REQUEST owned by ``old_owner`` (live, released or retired) to ``new_owner`` in one
        step, e.g. a retired per-repo identity's work to its machine hub. Each move is a ``reassign`` (same checks,
        same NOTICE); REQUESTs sent by the new owner itself are skipped and listed."""
        now = time.time() if now is None else now
        with self.condition:
            self._touch(identity, session, now)
            if identity not in self.coordinators:
                raise Forbidden('only the coordinator (%s) may reassign; ask it with a message'
                                % ', '.join(sorted(self.coordinators)))
            if not isinstance(old_owner, str) or old_owner not in self.agents:
                raise NotFound('unknown identity %r: only registered identities own REQUESTs' % old_owner)
            if old_owner == new_owner:
                raise ValueError('--from and --to are the same identity')
            agent = self.agents.get(new_owner) if isinstance(new_owner, str) else None
            if agent is None or agent.get('released') or agent.get('retired'):
                raise ValueError('unknown recipient %r: the new owner must be registered' % new_owner)
            owned = [m for m in self.messages.values() if m['kind'] == 'REQUEST' and m['owner'] == old_owner
                     and not self._complete(m, old_owner, m['state'][old_owner])]
            moved = [self.reassign(identity, session, m['id'], new_owner, now=now)
                     for m in owned if m['sender'] != new_owner]
            return dict(moved=moved, skipped=[dict(seq=m['seq'], id=m['id'], reason='sent by %s' % new_owner)
                                              for m in owned if m['sender'] == new_owner])

    # -- automatic retirement (rule 7a) ----------------------------------------------------------------------
    def _fallback_owner(self, target, sender):
        """Who takes a silent identity's open REQUEST: its machine hub if registered, else the coordinator(s)."""
        for name in ['%s-hub' % host_of(target), self.coordinator] + sorted(self.coordinators):
            agent = self.agents.get(name)
            if (name not in (target, sender) and agent is not None and not agent.get('released')
                    and not agent.get('retired')):
                return name
        return None

    def sweep(self, retire_after=RETIRE_AFTER_DAYS * 86400, now=None):
        """Retire every agent identity (user identities excluded) with no alive report or other call for more than
        ``retire_after`` seconds while this server ran: its open REQUESTs go to <host>-hub when registered, else to
        the coordinator; history is kept; every active identity gets a NOTICE naming it. Returns the retirements."""
        now = time.time() if now is None else now
        done = []
        with self.condition:
            users = self.user_identities()
            for target in sorted(self.agents):
                agent = self.agents[target]
                quiet = now - max(agent.get('last_seen') or 0, self.started)
                if agent.get('retired') or target in users or self._live_lease(target, now) or quiet <= retire_after:
                    continue
                owned = sorted((m for m in self.messages.values() if m['kind'] == 'REQUEST'
                                and m['owner'] == target and not self._complete(m, target, m['state'][target])),
                               key=lambda m: m['seq'])
                plan = [(m, self._fallback_owner(target, m['sender'])) for m in owned]
                if any(owner is None for _m, owner in plan):
                    print('MAILBOX sweep: %s is silent but has a REQUEST nobody can take; not retired' % target,
                          file=sys.stderr, flush=True)
                    continue
                moved = [(m['seq'], self._reassign(self.coordinator, m['id'], owner, now)['owner'])
                         for m, owner in plan]
                days = quiet / 86400
                self._retire(self.coordinator, target, now, reason='no alive report for %.1f days' % days)
                done.append(dict(identity=target, last_seen=agent.get('last_seen'), moved=moved))
                active = [name for name in sorted(self.agents) if name not in users and self._live_lease(name, now)]
                text = ('NOTICE: identity %s retired automatically (rule 7a): no alive report for %.1f days, last '
                        'seen %s. Its history is kept%s. To bring it back: retire --undo %s, then register '
                        '--takeover.' % (target, days, iso(agent.get('last_seen') or 0),
                                         '; its open REQUESTs were reassigned: ' + ', '.join(
                                             '#%d to %s' % item for item in moved) if moved else '', target))
                notice_id = 'retired-%s-%d' % (target, int(now))
                if active and self._existing(notice_id, send_digest(self.coordinator, ','.join(active), text)) is None:
                    self._new_message(notice_id, self.coordinator, active, ','.join(active), None, text, None,
                                      send_digest(self.coordinator, ','.join(active), text), now)
                print('MAILBOX sweep: retired %s (%.1f days silent; %d REQUEST(s) reassigned)'
                      % (target, days, len(moved)), file=sys.stderr, flush=True)
            if done:
                self._after_change(now)
        return done

    # -- protocol 3 interoperation ---------------------------------------------------------------------------
    def remove(self, seq, peer, copied_digest, now=None):
        """Protocol 3 archive: marks only that recipient archived; the message stays for the others."""
        now = time.time() if now is None else now
        if not isinstance(seq, int) or not valid_identity(peer):
            raise ValueError('unknown message or wrong recipient')
        with self.condition:
            m = next((m for m in self.messages.values() if m['seq'] == seq), None)
            if m is None:
                if any(r.get('seq') == seq and (r.get('to') == peer or peer in r.get('recipients', {}))
                       for r in self.receipts.values()):
                    return dict(removed=False, seq=seq)
                raise ValueError('unknown message or wrong recipient')
            if peer not in m['state'] or copied_digest != digest(v3_view(m, peer)):
                raise ValueError('recipient or archived copy does not match')
            if self._live_lease(peer, now):
                raise Conflict('%s is registered by a live protocol 4 session; only that agent collects it' % peer)
            if ORDER[m['state'][peer]['state']] >= ORDER['archived']:
                return dict(removed=False, seq=seq)
            self._set_state(m['id'], peer, 'archived', core_digest(m), now)
            self._after_change(now)
            return dict(removed=True, seq=seq)

    def events(self, after, wait):
        """Protocol 3 event list: one view per recipient that has not archived the message yet."""
        deadline = time.monotonic() + wait
        with self.condition:
            while True:
                events, count = [], 0
                for m in self.messages.values():
                    if m['seq'] <= after:
                        continue
                    views = [v3_view(m, r) for r, e in m['state'].items()
                             if ORDER[e['state']] < ORDER['archived'] and not e.get('reassigned')]
                    if views:
                        events.extend(views)
                        count += 1
                        if count >= 100:
                            break
                remaining = deadline - time.monotonic()
                if events or remaining <= 0:
                    return events
                self.condition.wait(remaining)

    # -- locks -----------------------------------------------------------------------------------------------
    def _prune(self, now):
        expired = [name for name, lock in self.locks.items() if lock['expires'] <= now]
        for name in expired:
            self._commit(dict(k='lock', name=name, lock=None))
        return bool(expired)

    def lock(self, action, name, holder, ttl=None, reason='', now=None, session=None, identity=None):
        """Acquire (or renew, by the same holder), release or list shared-resource locks. A lock held by another
        agent raises LockBusy; it expires by itself after its TTL, so a crashed agent cannot block for ever.

        With a session (protocol 4 clients) the call is authenticated as the holder and the lock is bound: only
        the holder's live session may renew or release it. Session-less (older) clients still work on unbound
        locks, but can no longer release or renew a bound one by naming its holder."""
        now = time.time() if now is None else now
        with self.condition:
            self._prune(now)
            if action == 'list':
                return sorted(self.locks.values(), key=lambda l: l['name'])
            if not isinstance(name, str) or not LOCK_NAME.match(name) or not valid_identity(holder):
                raise ValueError('lock name [a-z0-9._-] up to 40 characters and a valid holder identity required')
            if identity is not None and identity != holder:
                raise ValueError('a session may only take or release locks for its own identity')
            if session is not None:
                self._touch(holder, session, now)
            current = self.locks.get(name)
            if current and current['holder'] == holder and current.get('bound') and session is None:
                raise Conflict('lock %s is bound to the live session of %s: only that session may renew or release '
                               'it (update this client)' % (name, holder))
            if action == 'acquire':
                if isinstance(ttl, bool) or not isinstance(ttl, (int, float)) or not LOCK_TTL[0] <= ttl <= LOCK_TTL[1]:
                    raise ValueError('ttl must be %d..%d seconds' % LOCK_TTL)
                if not isinstance(reason, str) or not reason.strip() or len(reason) > 200:
                    raise ValueError('reason 1..200 characters required')
                if current and current['holder'] != holder:
                    raise LockBusy(current)
                lock = dict(name=name, holder=holder, reason=reason,
                            since=current['since'] if current else now, expires=now + ttl)
                if session is not None:
                    lock['bound'] = True
                self._commit(dict(k='lock', name=name, lock=lock))
                result = dict(lock, acquired=True)
            elif action == 'release':
                if current and current['holder'] != holder:
                    raise LockBusy(current)
                if current:
                    self._commit(dict(k='lock', name=name, lock=None))
                result = dict(name=name, released=current is not None)
            else:
                raise ValueError('lock action must be acquire, release or list')
            self._after_change(now)
            return result

    def health(self, now=None):
        now = time.time() if now is None else now
        with self.condition:
            active = sum(1 for a in self.agents.values() if self._agent_view(a, now)['state'] == 'active')
            return {'ok': True, 'protocol': PROTOCOL, 'messages': len(self.messages), 'last_seq': self.last_seq,
                    'agents': active, 'overdue': len(self.overdue(now)), 'register_gate': self.gate_summary(),
                    'user_identities': sorted(self.user_identities()),
                    'coordinators': sorted(self.coordinators), 'consent': 1 if consent_supported() else 0,
                    'lease': LEASE, 'alive_every': ALIVE_EVERY, 'retire_after_days': self.retire_after / 86400}


def start_sweeper(journal, every=SWEEP_EVERY):
    """Background retirement sweep (rule 7a) every ``every`` seconds; off when journal.retire_after is 0."""
    def loop():
        while True:
            time.sleep(every)
            try:
                journal.sweep(journal.retire_after)
            except Exception as error:  # a failed sweep must never stop the server
                print('MAILBOX sweep failed: %r' % error, file=sys.stderr, flush=True)
    if journal.retire_after <= 0:
        return None
    thread = threading.Thread(target=loop, name='mailbox-sweep', daemon=True)
    thread.start()
    return thread


def make_server(host, port, journal, token, artifact_dir=None):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass  # No credentials, message contents or idle poll noise in server logs.

        def reply(self, status, data, content_type='application/json'):
            payload = data if isinstance(data, bytes) else json.dumps(data).encode()
            self.send_response(status)
            self.send_header('Content-Type', content_type)
            self.send_header('Content-Length', str(len(payload)))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            try:
                self.wfile.write(payload)
            except (BrokenPipeError, ConnectionResetError):
                pass

        def authorized(self):
            given = self.headers.get('Authorization', '').encode('utf-8', 'surrogateescape')
            if hmac.compare_digest(given, ('Bearer ' + token).encode('utf-8')):
                return True
            self.reply(401, {'error': 'unauthorized'})
            return False

        def guarded(self, action):
            try:
                return self.reply(200, action())
            except NotFound as e:
                return self.reply(404, {'error': str(e)})
            except Forbidden as e:
                return self.reply(403, {'error': str(e)})
            except Conflict as e:
                return self.reply(409, dict(e.detail, error=str(e)))
            except (ValueError, TypeError) as e:
                return self.reply(400, {'error': str(e)})

        def do_GET(self):
            url = urllib.parse.urlsplit(self.path)
            # Bootstrap only this public script. Never expose directories, config or journal files.
            if url.path == '/client.py':
                return self.reply(200, Path(__file__).read_bytes(), 'text/x-python; charset=utf-8')
            if not self.authorized():
                return
            args = {key: values[-1] for key, values in urllib.parse.parse_qs(url.query).items()}
            if url.path == '/artifact' and artifact_dir is not None:
                name = args.get('name', '')
                if (not name or Path(name).name != name or '/' in name or '\\' in name
                        or Path(name).suffix not in ('.png', '.log', '.txt')):
                    return self.reply(400, {'error': 'invalid artifact filename'})
                path = Path(artifact_dir) / name
                if not path.is_file() or path.is_symlink():
                    return self.reply(404, {'error': 'artifact not found'})
                return self.reply(200, path.read_bytes(), 'application/octet-stream')
            if url.path == '/health':
                return self.reply(200, journal.health())
            if url.path == '/locks':
                return self.guarded(lambda: {'locks': journal.lock('list', None, None)})
            if url.path == '/agents':
                return self.reply(200, {'agents': journal.agents_list(retired=args.get('retired') == '1'),
                                        'register_gate': journal.gate_summary(),
                                        'user_identities': sorted(journal.user_identities())})
            if url.path == '/overdue':
                return self.reply(200, {'overdue': journal.overdue()})
            if url.path == '/user-keys':  # public keys only: any client re-verifies a CONSENT itself
                return self.guarded(lambda: {'keys': journal.public_keys()})
            if url.path == '/consent':
                return self.guarded(lambda: journal.consent_get(args.get('identity'), args.get('session'),
                                                                args.get('seq')))
            if url.path == '/track':
                return self.guarded(lambda: journal.track(args.get('id', '')))
            if url.path == '/history':
                return self.guarded(lambda: journal.history(args.get('identity', '')))
            if url.path == '/inbox':
                try:
                    after_rev, wait = int(args.get('after_rev', '0')), int(args.get('wait', '0'))
                    if after_rev < 0 or not 0 <= wait <= 25:
                        raise ValueError()
                except ValueError:
                    return self.reply(400, {'error': 'invalid after_rev or wait'})
                return self.guarded(lambda: journal.inbox(args.get('identity'), args.get('session'),
                                                          args.get('recipient'), after_rev, wait))
            if url.path != '/events':
                return self.reply(404, {'error': 'not found'})
            try:
                after = int(args.get('after', '0'))
                wait = int(args.get('wait', '0'))
                if not 0 <= after <= journal.last_seq or not 0 <= wait <= 25:
                    raise ValueError()
            except ValueError:
                return self.reply(400, {'error': 'invalid cursor or wait'})
            self.reply(200, {'events': journal.events(after, wait)})

        def do_POST(self):
            if not self.authorized():
                return
            routes = {
                '/messages': lambda d: journal.send(d) if d.get('v') == 4 else journal.append(d),
                '/archive': lambda d: journal.remove(d.get('seq'), d.get('peer'), d.get('digest')),
                '/locks': lambda d: journal.lock(d.get('action'), d.get('name'), d.get('holder'),
                                                 d.get('ttl'), d.get('reason', ''), session=d.get('session'),
                                                 identity=d.get('identity')),
                '/register': lambda d: journal.register(d.get('identity'), d.get('session'), d.get('tool'),
                                                        d.get('cwd', ''), bool(d.get('takeover')),
                                                        bool(d.get('release')),
                                                        context={k: d.get(k) for k in CONTEXT_KEYS}),
                '/state': lambda d: journal.set_state(d.get('identity'), d.get('session'), d.get('id'),
                                                      d.get('state'), d.get('digest'), d.get('recipient')),
                '/lookup': lambda d: journal.lookup(d.get('identity'), d.get('session'), d.get('ids'),
                                                    d.get('recipient')),
                '/reassign': lambda d: (journal.reassign_all(d.get('identity'), d.get('session'), d['from'],
                                                             d.get('to')) if d.get('from') is not None else
                                        journal.reassign(d.get('identity'), d.get('session'), d.get('id'),
                                                         d.get('to'))),
                '/consent/use': lambda d: journal.consent_use(d.get('identity'), d.get('session'), d.get('seq')),
                '/alive': lambda d: journal.alive(d.get('identity'), d.get('session')),
                '/retire': lambda d: journal.retire(d.get('identity'), d.get('session'), d.get('target'),
                                                    bool(d.get('undo'))),
            }
            if self.path not in routes:
                return self.reply(404, {'error': 'not found'})
            try:
                length = int(self.headers.get('Content-Length', '0'))
                if not 0 < length <= MAX_BODY:
                    raise ValueError('message too large or empty')
                data = json.loads(self.rfile.read(length))
                if not isinstance(data, dict):
                    raise ValueError('expected object')
            except ValueError as e:
                return self.reply(400, {'error': str(e)})
            self.guarded(lambda: routes[self.path](data))

    class Server(ThreadingHTTPServer):
        daemon_threads = True
        allow_reuse_address = True

        def finish_request(self, request, client_address):
            request.settimeout(35)
            super().finish_request(request, client_address)

    return Server((host, port), Handler)


# -- WSL .local fallback -----------------------------------------------------------------------------------------
# WSL2 in NAT mode has no mDNS (no nss-mdns, no sudo to add it), so getaddrinfo('NAME.local') fails while the
# Windows host resolves it. Only there, and only for .local names, ask Windows (Resolve-DnsName) and connect to
# that address; the URL, the Host header and the config keep the hostname. Nothing changes off WSL.
WSL_POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
LOCAL_NAME = re.compile(r'^(?=.{1,253}$)(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)+local$', re.I)
WSL_RESOLVE_TIMEOUT = 5.0
WSL_CACHE_TTL = 60.0
_wsl_cache = {}  # name -> (monotonic expiry, [IPv4]); short so a link change is seen again within a minute
_wsl_cache_lock = threading.Lock()


def on_wsl():
    """True inside WSL with the Windows PowerShell reachable through interop."""
    if not sys.platform.startswith('linux') or not os.path.isfile(WSL_POWERSHELL):
        return False
    if os.path.exists('/proc/sys/fs/binfmt_misc/WSLInterop'):
        return True
    try:
        with open('/proc/version', encoding='utf-8', errors='replace') as f:
            return 'microsoft' in f.read().lower()
    except OSError:
        return False


def wsl_fallback_applies(host):
    return bool(host) and LOCAL_NAME.match(host) is not None and on_wsl()


def parse_windows_ipv4(text):
    """IPv4 lines of Resolve-DnsName output (CRLF, several answers), usable unicast only, in order."""
    out = []
    for line in text.splitlines():
        line = line.strip()
        try:
            address = ipaddress.IPv4Address(line)
        except ValueError:
            continue
        if address.is_loopback or address.is_unspecified or address.is_multicast or address.is_reserved:
            continue
        if str(address) not in out:
            out.append(str(address))
    return out


def windows_ipv4(host, timeout=WSL_RESOLVE_TIMEOUT):
    """Resolve a validated .local name through the Windows host; raises socket.gaierror on any failure."""
    if not LOCAL_NAME.match(host or ''):
        raise socket.gaierror(socket.EAI_NONAME, 'not a .local hostname: %r' % host)
    key = host.lower()
    now = time.monotonic()
    with _wsl_cache_lock:
        cached = _wsl_cache.get(key)
        if cached and cached[0] > now:
            return list(cached[1])
    command = ("(Resolve-DnsName -Name '%s' -Type A -ErrorAction SilentlyContinue).IPAddress" % host)
    try:
        result = subprocess.run([WSL_POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', command],
                                stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise socket.gaierror(socket.EAI_AGAIN, 'Windows Resolve-DnsName timed out for %s' % host)
    except OSError as error:
        raise socket.gaierror(socket.EAI_FAIL, 'Windows Resolve-DnsName failed for %s: %s' % (host, error))
    addresses = parse_windows_ipv4(result.stdout.decode('utf-8', 'replace'))
    if not addresses:
        raise socket.gaierror(socket.EAI_NONAME, 'Windows Resolve-DnsName found no IPv4 for %s' % host)
    with _wsl_cache_lock:
        _wsl_cache[key] = (now + WSL_CACHE_TTL, list(addresses))
    return addresses


def resolve_ipv4_with_source(host):
    """([IPv4], resolver) via getaddrinfo, or on WSL for .local names via Windows; raises OSError."""
    try:
        return sorted({r[4][0] for r in socket.getaddrinfo(host, None, socket.AF_INET)}), 'getaddrinfo'
    except socket.gaierror:
        if not wsl_fallback_applies(host):
            raise
    return windows_ipv4(host), 'Windows Resolve-DnsName'


class WslHTTPConnection(http.client.HTTPConnection):
    """HTTPConnection that, when local resolution of a .local name fails on WSL, connects to Windows' answer."""
    def connect(self):
        try:
            return super().connect()
        except socket.gaierror:
            if not wsl_fallback_applies(self.host):
                raise
        error = None
        for address in windows_ipv4(self.host):
            try:
                self.sock = socket.create_connection((address, self.port), self.timeout, self.source_address)
                break
            except OSError as e:
                error = e
        else:
            raise error
        try:
            self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError:
            pass
        if self._tunnel_host:
            self._tunnel()


class WslHTTPHandler(urllib.request.HTTPHandler):
    def http_open(self, req):
        return self.do_open(WslHTTPConnection, req)


def url_opener():
    """No environment proxy or persistent connection; on WSL add the .local fallback (unchanged elsewhere)."""
    handlers = [urllib.request.ProxyHandler({})]
    if on_wsl():
        handlers.append(WslHTTPHandler())
    return urllib.request.build_opener(*handlers)


# -- client ----------------------------------------------------------------------------------------------------
def request_bytes(config, route, payload=None):
    """Re-resolve on bounded transport retries; IDs/digests make mutation retries safe."""
    for attempt in range(3):
        req = urllib.request.Request(config['url'].rstrip('/') + route, data=payload,
                                     headers={'Authorization': 'Bearer ' + config['token'],
                                              'Content-Type': 'application/json'})
        # No environment proxy or persistent connection: resolve the LAN hostname on each attempt.
        opener = url_opener()
        try:
            with opener.open(req, timeout=35) as response:
                return response.read()
        except urllib.error.HTTPError as error:
            if error.code < 500 or attempt == 2:
                raise
            error.close()
        except (OSError, http.client.IncompleteRead):
            if attempt == 2:
                raise
        time.sleep(.5 * (attempt + 1))


def request(config, route, data=None):
    payload = None if data is None else json.dumps(data).encode()
    return json.loads(request_bytes(config, route, payload))


def refusal(error):
    """Turn a 4xx HTTPError into a MailboxError carrying the server's message."""
    try:
        message = json.loads(error.read() or b'{}').get('error', error.reason)
    except ValueError:
        message = str(error.reason)
    error.close()
    return MailboxError(error.code, message)


def paths(config_path):
    config_path = Path(config_path)
    return dict(session=config_path.with_suffix('.session.json'), history=config_path.with_suffix('.history.md'),
                done=config_path.with_suffix('.done.json'), handled=config_path.with_suffix('.handled.json'),
                cursor=config_path.with_suffix('.cursor.json'), track=config_path.with_suffix('.track.json'),
                inbox=config_path.with_suffix('.inbox.jsonl'))


def require_agent(config):
    if not AGENT.match(config.get('peer', '')):
        raise ValueError('protocol 4 needs a HOST-AGENT identity (pc-codex), not %r: init a config of your own '
                         'with the same url/token and drain this one with collect --legacy-inbox'
                         % config.get('peer'))


def identity_module():
    """tools/agent_identity.py next to this file (identity resolution, state dir)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        import agent_identity
    finally:
        sys.path.pop(0)
    return agent_identity


def session_context(cwd=None):
    """{repo, scope, head} of the cwd for register; empty when nothing is known (never fatal)."""
    try:
        info = identity_module().resolve(cwd)
    except Exception:  # an unreadable checkout must never block register
        return {}
    out = {}
    if info.get('repo'):
        out['repo'] = info['repo']
        out['scope'] = info.get('scope') or ''
    if info.get('head'):
        out['head'] = info['head'][:12]
    return out


def register(config, config_path, tool=None, takeover=False, release=False):
    require_agent(config)
    session_path = paths(config_path)['session']
    saved = read_json(session_path, {})
    session = saved.get('session') or secrets.token_hex(16)
    tool = tool or saved.get('tool') or config['peer'].split('-', 1)[1]
    try:
        result = request(config, '/register', dict(identity=config['peer'], session=session, tool=tool,
                                                   cwd=os.getcwd(), takeover=takeover, release=release,
                                                   **session_context()))
    except urllib.error.HTTPError as error:
        if error.code >= 500:
            raise
        raise refusal(error)
    write_json(session_path, dict(session=session, tool=tool))
    return result


def ensure_session(config, config_path):
    saved = read_json(paths(config_path)['session'], {})
    if not saved.get('session'):
        register(config, config_path)
        saved = read_json(paths(config_path)['session'], {})
    return saved['session']


def agent_request(config, config_path, route, data=None, query=None):
    """An identity-scoped call: adds identity/session (the heartbeat) and re-registers a lost registration."""
    require_agent(config)
    for attempt in (0, 1):
        session = ensure_session(config, config_path)
        auth = dict(identity=config['peer'], session=session)
        try:
            if data is None:
                return request(config, route + '?' + urllib.parse.urlencode(dict(query or {}, **auth)))
            return request(config, route, dict(data, **auth))
        except urllib.error.HTTPError as error:
            if error.code >= 500:
                raise
            failure = refusal(error)
            if attempt or failure.code != 400 or 'not registered' not in str(failure):
                raise failure
            register(config, config_path)  # same session: the server lost or never had the registration


def legacy_request(config, route, data):
    try:
        return request(config, route, data)
    except urllib.error.HTTPError as error:
        if error.code >= 500:
            raise
        raise refusal(error)


def send_message(config, config_path, to, text, owner=None, deadline=None, message_id=None, legacy=False):
    message_id = message_id or str(uuid.uuid4())
    if legacy:  # protocol 3 form: one literal identity, e.g. a legacy mac/pc inbox
        return legacy_request(config, '/messages', dict(id=message_id, sender=config['peer'], to=to, text=text))
    return agent_request(config, config_path, '/messages', dict(v=4, id=message_id, sender=config['peer'], to=to,
                                                                text=text, owner=owner, deadline=deadline))


def fetch_user_keys(config):
    """The server's enrolled public keys, parsed and checked here (kid = fingerprint, point on P-256)."""
    listing = request(config, '/user-keys')
    keys, _problems = parse_user_keys(listing.get('keys', {}))
    return keys


def consent_record(config, config_path, seq):
    return agent_request(config, config_path, '/consent', query=dict(seq=str(seq)))


def check_consent(config, config_path, seq, action, target, now=None):
    """The payload of CONSENT #seq when it is verified, addressed to this identity, unexpired, unused and its
    action and target equal these byte for byte. The signature is verified here with the public keys, not
    taken from the server's flag alone. ConsentError (or MailboxError) otherwise."""
    now = time.time() if now is None else now
    try:
        record = consent_record(config, config_path, seq)
    except MailboxError as error:
        raise ConsentError('CONSENT #%s: %s' % (seq, error))
    payload, line, signature = parse_consent(record.get('text'))
    if record.get('verified') is not True:
        raise ConsentError('CONSENT #%s is not verified by the server' % seq)
    if payload['agent'] != config['peer'] or record.get('agent') != config['peer']:
        raise ConsentError('CONSENT #%s is addressed to %s, not %s' % (seq, payload['agent'], config['peer']))
    if record.get('sender') != payload['from']:
        raise ConsentError('CONSENT #%s was sent by %s, not by its signer %s' % (seq, record.get('sender'),
                                                                                payload['from']))
    if record.get('used') is not None:
        raise ConsentError('CONSENT #%s was already used at %s' % (seq, iso(record['used'])))
    if payload['action'].encode('utf-8') != str(action).encode('utf-8', 'surrogateescape'):
        raise ConsentError('CONSENT #%s is for action %s, not %s' % (seq, payload['action'], action))
    if payload['target'].encode('utf-8') != str(target).encode('utf-8', 'surrogateescape'):
        raise ConsentError('CONSENT #%s is for target %s, not %s' % (seq, payload['target'], target))
    verify_consent(payload, line, signature, fetch_user_keys(config), now)
    return payload


def use_consent(config, config_path, seq):
    """Consume CONSENT #seq on the server (single use, journaled); immediately before the guarded action."""
    return agent_request(config, config_path, '/consent/use', dict(seq=int(seq)))


def history_messages(path):
    path = Path(path)
    if not path.exists():
        return []
    return [json.loads(base64.b64decode(encoded)) for encoded in
            re.findall(r'^<!-- mailbox-event:([A-Za-z0-9+/=]+) -->$', path.read_text(encoding='utf-8'), re.M)]


def recipient_of(item):
    return item.get('recipient') or item['to']


def history_item(m):
    item = {key: m[key] for key in ('seq', 'id', 'sender', 'to', 'owner', 'kind', 'text', 'time', 'deadline',
                                    'recipient')}
    if m.get('verified') is True:  # a CONSENT the server verified (consent check re-verifies it anyway)
        item['verified'] = True
    return item


def archive_message(path, item):
    """Local history is keyed by message id and recipient; a retry never duplicates an entry."""
    path = Path(path)
    key = (item['id'], recipient_of(item))
    previous = next((m for m in history_messages(path) if (m['id'], recipient_of(m)) == key), None)
    if previous:
        if core_digest(previous) != core_digest(item):
            raise ValueError('history has different contents for message %s' % item['id'])
        return
    text = path.read_text(encoding='utf-8') if path.exists() else '# Agent mailbox history\n\n'
    encoded = base64.b64encode(json.dumps(item, ensure_ascii=False).encode()).decode()
    text += ('## #{seq} {sender} → {recipient} — {time}\n\n'.format(**dict(item, recipient=recipient_of(item)))
             + '\n'.join('> ' + line for line in item['text'].splitlines())
             + '\n\n<!-- mailbox-event:' + encoded + ' -->\n\n')
    replace_text(path, text)


def import_legacy_history(config_path, history_path, host):
    """Copy unhandled items of the old shared host config's history (protocol 3) into this agent's history."""
    config_path = Path(config_path)
    through = read_json(config_path.with_name(host + '.handled.json'), {}).get('through', 0)
    for item in history_messages(config_path.with_name(host + '.history.md')):
        if item.get('to') == host and item['seq'] > through:
            archive_message(history_path, dict(item, recipient=host))


def collect(config, config_path, acknowledge=True, legacy_inbox=False):
    """Archive every not-yet-archived incoming copy to the Markdown history, then record archived on the server
    (never deleting other recipients' copies); ACK each REQUEST this agent owns. Prints what it archived."""
    history_path = paths(config_path)['history']
    recipients = [config['peer']]
    if legacy_inbox:
        recipients.append(host_of(config['peer']))
        import_legacy_history(config_path, history_path, host_of(config['peer']))
    done = set(read_json(paths(config_path)['done'], {}).get('ids', []))
    for recipient in recipients:
        messages = agent_request(config, config_path, '/inbox', query=dict(recipient=recipient))['messages']
        for m in messages:
            if ORDER[m['entry']['state']] < ORDER['archived']:
                archive_message(history_path, history_item(m))  # flushed and replaced BEFORE the server records it
                agent_request(config, config_path, '/state', dict(id=m['id'], recipient=recipient, state='archived',
                                                                   digest=core_digest(m)))
                print('MAILBOX #{seq} {sender} -> {recipient} [{kind} {time}] archived to history\n{text}'.format(**m),
                      flush=True)
            if (acknowledge and m['kind'] == 'REQUEST' and m['owner'] == recipient
                    and ORDER[m['entry']['state']] < ORDER['acked'] and m['id'] not in done):
                legacy_request(config, '/messages', dict(
                    id='ack-%s-%d' % (config['peer'], m['seq']), sender=config['peer'], to=m['sender'],
                    text='ACK #%d (%s): copied to local history; %s is working on your request.'
                         % (m['seq'], m['id'], config['peer'])))
                agent_request(config, config_path, '/state', dict(id=m['id'], recipient=recipient, state='acked',
                                                                   digest=core_digest(m)))
    return history_path


def pending_messages(config, config_path):
    """Messages not done by this agent: local history plus server copies, minus local and server done marks
    (the server mark survives a lost local file). Protocol 3 history honours its old handled watermark."""
    files = paths(config_path)
    done = set(read_json(files['done'], {}).get('ids', []))
    through = read_json(files['handled'], {}).get('through', 0)
    merged = {}
    for item in history_messages(files['history']):
        if 'kind' not in item and item['seq'] <= through:
            continue
        merged[(item['id'], recipient_of(item))] = item
    on_server = set()
    for m in agent_request(config, config_path, '/inbox', query={})['messages']:
        merged.setdefault((m['id'], m['recipient']), history_item(m))
        on_server.add((m['id'], m['recipient']))
    candidates = {key: item for key, item in merged.items() if key[0] not in done}
    by_recipient = {}
    for key in candidates:
        if key not in on_server:
            by_recipient.setdefault(key[1], []).append(key[0])
    for recipient, ids in by_recipient.items():
        for start in range(0, len(ids), 500):
            states = agent_request(config, config_path, '/lookup', dict(ids=ids[start:start + 500],
                                                                        recipient=recipient))
            for message_id, state in states.items():
                if state == 'done':
                    candidates.pop((message_id, recipient), None)
    return sorted(candidates.values(), key=lambda item: (item['seq'], recipient_of(item)))


def mark_done(config, config_path, message_id=None, seq=None):
    """Mark one message done by id (or sequence), in any order, on the server and in the local done file."""
    items = [item for item in pending_messages(config, config_path)
             if (message_id is not None and item['id'] == message_id) or (seq is not None and item['seq'] == seq)]
    if not items:
        raise ValueError('message %s is not pending; inspect pending first' % (message_id or '#%s' % seq))
    for item in items:
        agent_request(config, config_path, '/state', dict(id=item['id'], recipient=recipient_of(item), state='done',
                                                           digest=core_digest(item)))
    done_path = paths(config_path)['done']
    ids = read_json(done_path, {}).get('ids', [])
    write_json(done_path, {'ids': ids + sorted({item['id'] for item in items} - set(ids))})
    return items


def watch(config, config_path, once=False, continuous=True, wait=25, slice_seconds=None):
    """Long-poll this agent's inbox (renewing its lease), print new incoming messages and the acked/done changes
    of its own REQUESTs. Reloads the private config on every poll; transport outages retry when continuous.
    ``wait`` is the long-poll of one call (0..25 s); ``slice_seconds`` returns after about that long even when
    nothing arrived (the daemon's 10 s slices)."""
    config_path = Path(config_path)
    end = None if slice_seconds is None else time.monotonic() + slice_seconds
    files = paths(config_path)
    cursor = read_json(files['cursor'], {})
    first = 'rev' not in cursor  # a new watcher does not replay every old closed REQUEST
    rev, seen = cursor.get('rev', 0), set(cursor.get('seen', []))
    tracked_cache = read_json(files['track'], {})
    outage = False
    while True:
        try:
            if config_path.exists():
                updated = json.loads(config_path.read_text(encoding='utf-8'))
                if updated['peer'] != config['peer']:
                    raise Conflict('cannot change peer identity while a watcher is running')
                config = updated  # Reload endpoint/token on retry; urllib resolves the hostname for each request.
            poll = max(0, min(25, int(wait))) if continuous else 0
            if end is not None:
                poll = max(0, min(poll, math.ceil(end - time.monotonic())))
            data = agent_request(config, config_path, '/inbox', query=dict(after_rev=rev, wait=poll))
            if outage:
                print('MAILBOX reconnected', file=sys.stderr, flush=True)
            outage = False
        except (MailboxError, Conflict):
            raise
        except (OSError, ValueError) as e:
            if not continuous or isinstance(e, urllib.error.HTTPError) and e.code < 500:
                raise
            if not outage:
                print('MAILBOX offline; retrying: ' + str(e), file=sys.stderr, flush=True)
            outage = True
            if end is not None and time.monotonic() + 3 >= end:
                return
            time.sleep(3)
            continue
        found = False
        for m in data['messages']:
            if m['id'] in seen:
                continue
            files['inbox'].parent.mkdir(parents=True, exist_ok=True)
            with files['inbox'].open('a', encoding='utf-8') as f:
                f.write(json.dumps(history_item(m), ensure_ascii=False) + '\n')
                f.flush()
                os.fsync(f.fileno())
            print('\aMAILBOX #{seq} {sender} -> {recipient} [{kind} {time}]\n{text}'.format(**m), flush=True)
            found = True
        current = {}
        for t in data['tracked']:
            before = tracked_cache.get(t['id'], {})
            for recipient, state in t['state'].items():
                if (state != before.get(recipient) and state in ('acked', 'done', 'reassigned')
                        and not (first and t['closed'])):
                    print('MAILBOX TRACK #%d %s: %s %s' % (t['seq'], t['id'], recipient, state), flush=True)
                    found = True
            if not t['closed']:
                current[t['id']] = t['state']
        tracked_cache, first = current, False
        seen = {m['id'] for m in data['messages']}
        rev = data['rev']
        write_json(files['cursor'], {'rev': rev, 'seen': sorted(seen)})
        write_json(files['track'], tracked_cache)
        if not continuous or once and found or end is not None and time.monotonic() >= end:
            return


NOTIFY_EVERY = 5  # s: the notifier's poll; each poll renews the lease, an alive report goes at most this often
NOTIFY_PREVIEW = 100  # characters of the text in a notifier line


def send_alive(config, config_path):
    """One alive report (rule 7a): renews the lease, never a message. None from an older server without /alive
    (its lease is then renewed by the inbox and collect calls, as before)."""
    try:
        return agent_request(config, config_path, '/alive', {})
    except MailboxError as error:
        if error.code == 404:
            return None
        raise


def notify_line(identity, m):
    text = ' '.join(str(m.get('text', '')).split())
    return 'new mail for %s: #%s %s from %s: %s' % (identity, m['seq'], m.get('kind', 'INFO'), m['sender'],
                                                    text[:NOTIFY_PREVIEW])


def notify(config, config_path, every=NOTIFY_EVERY, polls=None, out=None):
    """The interactive session's notifier (rule 7b): reports alive and long-polls the inbox every few seconds,
    printing exactly one flushed line per new incoming message (``notify_line``), for a background monitor. The
    first poll lists what is not archived yet. Never archives, ACKs or marks done: that stays the session's job.
    Returns 3 with one ``notify ... stopped`` line when the identity belongs to another session or was released
    or retired (HTTP 409); transport outages are retried. ``polls`` bounds the loop (tests)."""
    out = out or sys.stdout
    config_path = Path(config_path)
    identity = config['peer']
    seen, rev, alive_at, alive_ok, outage, count = None, 0, 0.0, True, False, 0
    print('MAILBOX notify armed for %s (every %d s)' % (identity, every), file=sys.stderr, flush=True)
    while polls is None or count < polls:
        count += 1
        try:
            if config_path.exists():
                updated = json.loads(config_path.read_text(encoding='utf-8'))
                if updated.get('peer') != identity:
                    raise Conflict('the config now names %s, not %s' % (updated.get('peer'), identity))
                config = updated
            if alive_ok and time.monotonic() - alive_at >= every:
                alive_ok = send_alive(config, config_path) is not None
                alive_at = time.monotonic()
            data = agent_request(config, config_path, '/inbox', query=dict(after_rev=rev, wait=every))
            if outage:
                print('MAILBOX notify for %s reconnected' % identity, file=sys.stderr, flush=True)
            outage = False
        except (MailboxError, Conflict) as error:
            if isinstance(error, Conflict) or error.code == 409:
                print('MAILBOX notify for %s stopped: identity taken by another session or no longer held '
                      '(HTTP 409): %s' % (identity, error), file=out, flush=True)
                return 3
            raise
        except (OSError, ValueError) as error:
            if isinstance(error, urllib.error.HTTPError) and error.code < 500:
                raise
            if not outage:
                print('MAILBOX notify for %s: server unreachable, retrying: %s' % (identity, error),
                      file=sys.stderr, flush=True)
            outage = True
            time.sleep(3)
            continue
        current = {m['id'] for m in data['messages']}
        for m in data['messages']:
            new = (ORDER[m['entry']['state']] < ORDER['archived']) if seen is None else m['id'] not in seen
            if new:
                print(notify_line(identity, m), file=out, flush=True)
        seen = current
        rev = data['rev']
    return 0


# -- identity resolution: whoami, claim, unclaim (tools/agent_identity.py) ---------------------------------------------
LEGACY_CONFIG = 'build/agent-mailbox/config.json'  # the old --config default, used when nothing resolves
CLAIM_MINUTES = 720  # the daemon pause a claim takes; the daemon clears it earlier once the holder exits


def daemon_module():
    """tools/agent_daemon.py next to this file: claim pauses and unclaim resumes through its own code path."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        import agent_daemon
    finally:
        sys.path.pop(0)
    return agent_daemon


def same_process(a, b):
    return bool(a and b and a.get('pid') and a.get('pid') == b.get('pid') and a.get('host') == b.get('host')
                and str(a.get('start')) == str(b.get('start')))


def describe_process(holder):
    return '%s PID %s on %s' % (holder.get('name') or 'process', holder.get('pid'), holder.get('host') or '?')


def config_paths(args):
    """--config as given; else the identities --identity names or the cwd resolves to (state dir first,
    build/agent-mailbox/ fallback); else the old default. init without --config writes into the state dir."""
    ident = identity_module()
    if args.config:
        return [Path(args.config)], None
    if args.command == 'init':
        return [ident.state_dir() / (args.peer + '.json')], None
    info = ident.resolve()
    names = ident.split_identities(args.identity) if args.identity else info['identities']
    if not names:
        if args.command in ('claim', 'unclaim'):
            raise ValueError('cannot resolve this session\'s identity: %s (pass --identity or --config)'
                             % info['error'])
        return [Path(LEGACY_CONFIG)], info
    return [ident.config_path(n, worktree=info['worktree']) for n in names], info


def whoami(args):
    """Resolve and print, send nothing. rc 2 when no identity resolves."""
    ident = identity_module()
    info = ident.resolve()
    names = ident.split_identities(args.identity) if args.identity else info['identities']
    if args.config:
        names = names or [Path(args.config).stem]
    out = dict(info, identities=[])
    for name in names:
        path = Path(args.config) if args.config else ident.config_path(name, worktree=info['worktree'])
        out['identities'].append(dict(identity=name, config=str(path), config_exists=path.is_file(),
                                      candidates=[str(p) for p in ident.config_candidates(
                                          name, worktree=info['worktree'])],
                                      home=ident.read_home(path)))
    print(json.dumps(out, indent=2))
    return 0 if names else 2


def claim(config, config_path, info=None, minutes=CLAIM_MINUTES, daemon=None, holder=None, env=None):
    """Take this identity for the calling session, never from a live one.

    Refused (reported, nothing changed) when a live local session holds it (home.json or the daemon pause names
    a running process other than the caller) or the server lease belongs to a live session elsewhere (409).
    Otherwise: register (--takeover when the old lease ended), write <identity>.home.json, pause the daemon
    (agent_daemon.pause, holder = the caller), collect + pending, and INFO HANDOVER to all for a new session."""
    env = os.environ if env is None else env
    identity = config.get('peer')
    if env.get('AGENT_DAEMON_RUN') == '1':
        return dict(identity=identity, state='skipped',
                    detail='headless daemon run (AGENT_DAEMON_RUN=1): the daemon already owns the identity')
    require_agent(config)
    ident = identity_module()
    info = info if info is not None else ident.resolve()
    daemon = daemon or daemon_module()
    me = daemon.find_holder() if holder is None else holder
    home = ident.read_home(config_path) or {}
    f = daemon.files(config_path)
    paused = daemon.read_json(f['pause'], {}) if daemon.paused_until(f) else {}
    for where, other in (('home.json', None if home.get('released') else home.get('holder')),
                         ('daemon pause', paused.get('holder'))):
        if other and not same_process(other, me) and daemon.holder_state(other) == 'alive':
            return dict(identity=identity, state='held-locally',
                        detail='%s names a live session: %s in %s; not taken over' % (
                            where, describe_process(other), home.get('worktree') or '?'))
    previous = None
    try:
        previous = next((a for a in request(config, '/agents')['agents'] if a.get('identity') == identity), None)
    except Exception:  # an older or unreachable listing only loses the "was" detail
        pass
    try:
        register(config, config_path)  # same session file (a dead local session or the daemon): no takeover
        how = 'registered'
    except MailboxError as error:
        if error.code != 409 or 'lease ended' not in str(error):
            if error.code == 409 and 'live session' in str(error):
                return dict(identity=identity, state='alive-elsewhere', detail=str(error))
            raise
        register(config, config_path, takeover=True)
        how = 'takeover'
    session = read_json(paths(config_path)['session'], {}).get('session', '')
    record = dict(identity=identity, worktree=info.get('worktree') or os.getcwd(), repo=info.get('repo'),
                  scope=info.get('scope') or '', branch=info.get('branch'), head=info.get('head'),
                  session=hashlib.sha256(session.encode('utf-8')).hexdigest()[:12], pid=(me or {}).get('pid'),
                  holder=me, time=iso(time.time()), how=how)
    write_json(ident.home_path(config_path), record)
    daemon.pause(f, minutes, by='claim', holder=me)
    collect(config, config_path)
    items = pending_messages(config, config_path)
    handover = None
    if not same_process(home.get('holder'), me):
        if home.get('worktree'):
            was = '%s in %s' % (describe_process(home['holder']) if home.get('holder') else 'a session',
                                home['worktree'])
        elif previous:
            was = '%s in %s, %s' % (previous.get('tool', '?'), previous.get('cwd', '?'), previous.get('state', '?'))
        else:
            was = 'no earlier session'
        listed = ', '.join('#%s %s' % (i['seq'], i['id']) for i in items) or 'none'
        if len(listed) > HANDOVER_TEXT:
            listed = listed[:HANDOVER_TEXT] + ' ... (%d in all)' % len(items)
        handover = 'handover-%s-%s' % (identity, datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ'))
        try:
            send_message(config, config_path, 'all', 'INFO HANDOVER: %s claimed by a new session in %s (was %s); '
                         'pending: %s' % (identity, record['worktree'], was, listed), message_id=handover)
        except MailboxError as error:  # e.g. nobody else registered: the claim itself stands
            print('MAILBOX warning: INFO HANDOVER not sent: %s' % error, file=sys.stderr)
            handover = None
    return dict(identity=identity, state='claimed', how=how, worktree=record['worktree'], pending=len(items),
                handover=handover)


def unclaim(config, config_path, daemon=None, holder=None, env=None):
    """Give the identity back to the daemon (agent_daemon.resume); home.json keeps the worktree for its runs.
    A pause held by another live session is left alone."""
    env = os.environ if env is None else env
    identity = config.get('peer')
    if env.get('AGENT_DAEMON_RUN') == '1':
        return dict(identity=identity, state='skipped', detail='headless daemon run (AGENT_DAEMON_RUN=1)')
    ident = identity_module()
    daemon = daemon or daemon_module()
    me = daemon.find_holder() if holder is None else holder
    f = daemon.files(config_path)
    paused = daemon.read_json(f['pause'], {}) if daemon.paused_until(f) else {}
    other = paused.get('holder')
    if other and not same_process(other, me) and daemon.holder_state(other) == 'alive':
        return dict(identity=identity, state='held-locally',
                    detail='the daemon pause belongs to %s; not resumed' % describe_process(other))
    daemon.resume(f)
    home = ident.read_home(config_path)
    if home is not None:
        home.update(holder=None, pid=None, released=iso(time.time()))
        write_json(ident.home_path(config_path), home)
    return dict(identity=identity, state='released', worktree=(home or {}).get('worktree'))


def show_track(item):
    lines = ['TRACK #%d %s %s from %s owner=%s%s' % (item['seq'], item['id'], item.get('kind', '?'),
                                                    item.get('sender', '?'), item.get('owner'),
                                                    ' (closed)' if item.get('closed') else '')]
    for recipient, entry in (item.get('state') or {}).items():
        times = ', '.join('%s %s' % (s, iso(entry[s])) for s in STATES if s in entry)
        lines.append('  %s: %s (%s)' % (recipient, entry_state(entry), times))
    for recipient, state in (item.get('recipients') or {}).items():
        lines.append('  %s: %s' % (recipient, state))
    return '\n'.join(lines)


def show_overdue(items):
    return ['OVERDUE #{seq} {id} {kind} {sender} -> {recipient} ({state}): {reason}'.format(**i) for i in items]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', help='This identity\'s config. Default: the identity --identity names or the cwd '
                        'resolves to (AGENT_IDENTITY, .agent-bus.toml + the state dir host file), its <identity>.json '
                        'in the state dir, else build/agent-mailbox/; with nothing resolved ' + LEGACY_CONFIG)
    parser.add_argument('--identity', help='Use this identity (or comma list for claim/unclaim) instead of resolving')
    sub = parser.add_subparsers(dest='command', required=True)
    init = sub.add_parser('init')
    init.add_argument('--url', required=True)
    init.add_argument('--peer', required=True, help='This agent\'s own identity: HOST-AGENT such as pc-codex')
    init.add_argument('--token', help='The server\'s shared token (required for a client config; without it a '
                      'new random token is generated, which only suits the config a server is started with)')
    serve = sub.add_parser('serve')
    serve.add_argument('--bind', default='127.0.0.1',
                       help='Use 0.0.0.0 on a trusted LAN to follow interface IP changes; default is loopback only')
    serve.add_argument('--port', type=int, default=50380)
    serve.add_argument('--journal', default='build/agent-mailbox/shared.jsonl')
    serve.add_argument('--artifacts', default='build/agent-mailbox/evidence')
    serve.add_argument('--allowlist', help='Register gate file (default: allowlist.json next to the journal); '
                       'without the file every identity may register')
    serve.add_argument('--user-identity', action='append', default=[], metavar='NAME',
                       help='A USER identity (a person\'s app, e.g. mac-user): always addressable, queued while '
                       'away, never in all/host groups or overdue; repeat it. Also read from user-identities.json '
                       'next to the journal')
    serve.add_argument('--coordinator', action='append', default=[], metavar='NAME',
                       help='Identity allowed to reassign REQUESTs (repeat it; default pi-hub and pc-hub); the '
                       'first one sends the NOTICEs of automatic retirements')
    serve.add_argument('--retire-after-days', type=float, default=RETIRE_AFTER_DAYS, metavar='DAYS',
                       help='Retire agent identities with no alive report for this long while the server ran '
                       '(rule 7a; user identities never); 0 turns the sweep off. Default %(default)s')
    reg = sub.add_parser('register', help='Register this identity and take its exclusive session lease')
    reg.add_argument('--tool', help='claude, codex ... (default: the AGENT part of the identity)')
    reg.add_argument('--takeover', action='store_true', help='Only after the old session is confirmed dead')
    reg.add_argument('--release', action='store_true', help='Give the identity up so another session may take it')
    lister = sub.add_parser('agents', help='List registered identities, tool, last heartbeat and state')
    lister.add_argument('--retired', action='store_true', help='Also list retired identities')
    retiring = sub.add_parser('retire', help='Operator: drop a dead identity from agents/routing, keep history')
    retiring.add_argument('identity')
    retiring.add_argument('--undo', action='store_true', help='Lift the retirement (then register --takeover)')
    past = sub.add_parser('history', help="Everything the server still holds for an identity (retired ones too)")
    past.add_argument('identity')
    send = sub.add_parser('send')
    send.add_argument('--to', required=True, help='pc-hub, a comma list, a host group (%s) or all' % HOST_LIST)
    send.add_argument('--owner', help='The one recipient that owns a REQUEST (required with several recipients)')
    send.add_argument('--deadline', type=float, help='Minutes until an unfinished REQUEST is overdue')
    send.add_argument('--legacy', action='store_true', help='Protocol 3 form to one literal identity (old mac/pc)')
    content = send.add_mutually_exclusive_group(required=True)
    content.add_argument('--text')
    content.add_argument('--file', type=Path)
    send.add_argument('--id', default=None, help='Reuse this id when retrying an uncertain send')
    fetch = sub.add_parser('fetch', help='Download a named authenticated evidence PNG/log/text file')
    fetch.add_argument('--name', required=True)
    fetch.add_argument('--out', type=Path, required=True)
    sub.add_parser('status', help='Server health, agents and overdue items')
    sub.add_parser('overdue', help='List overdue deliveries and requests')
    tracker = sub.add_parser('track', help='Show each recipient\'s state and times for a message')
    tracker.add_argument('--id', required=True)
    move = sub.add_parser('reassign', help='Give an unfinished REQUEST (or all of one owner) to another owner; '
                          'notifies both')
    which = move.add_mutually_exclusive_group(required=True)
    which.add_argument('--id')
    which.add_argument('--from', dest='from_owner', help='Every unfinished REQUEST this identity owns '
                       '(e.g. a retired one, to its hub)')
    move.add_argument('--to', required=True)
    sub.add_parser('inbox', help='Print incoming messages once without archiving them')
    collector = sub.add_parser('collect', help='Archive incoming messages to Markdown and ACK owned requests')
    collector.add_argument('--no-ack', action='store_true', help='For migration of messages already acknowledged')
    collector.add_argument('--legacy-inbox', action='store_true',
                           help='Also drain the protocol 3 inbox of this host (mac/pc) once, with its old history')
    sub.add_parser('pending', help='List messages this agent has not marked done')
    done = sub.add_parser('done', help='Mark a message done after its work/result is complete')
    which = done.add_mutually_exclusive_group(required=True)
    which.add_argument('--id')
    which.add_argument('--seq', type=int)
    lock_help = ('Acquire or release a shared-resource lock before using that resource: pi-deploy, ksp-gamedata, '
                 'board-flash, push-main, ios-simulator; names are free-form ([a-z0-9._-], up to 40 characters)')
    locker = sub.add_parser('lock', help=lock_help, description=lock_help)
    locker.add_argument('action', choices=('acquire', 'release'))
    locker.add_argument('name')
    locker.add_argument('--ttl', type=int, default=1800, help='Seconds until it expires by itself (60..14400)')
    locker.add_argument('--reason', default='')
    sub.add_parser('locks', help='List held locks with holder, reason and expiry')
    consent_help = ('Signed user consent (approved, not in force; agent-bus-handbook docs/protocol/consent.rst): '
                    'check re-verifies CONSENT #N for this identity, use consumes it once')
    consenter = sub.add_parser('consent', help=consent_help, description=consent_help)
    consent_sub = consenter.add_subparsers(dest='consent_command', required=True)
    checker = consent_sub.add_parser('check', help='Exit 0 only for a verified, unused, unexpired CONSENT #N to '
                                     'this identity whose action and target match byte for byte')
    checker.add_argument('--seq', type=int, required=True)
    checker.add_argument('--action', required=True, choices=CONSENT_ACTIONS)
    checker.add_argument('--target', required=True)
    user = consent_sub.add_parser('use', help='Consume CONSENT #N (single use) right before the guarded action')
    user.add_argument('--seq', type=int, required=True)
    sub.add_parser('whoami', help='Resolve this session\'s identity, config and home pointer; sends nothing')
    claimer = sub.add_parser('claim', help='Take the resolved identity(ies) for this session, never from a live one')
    claimer.add_argument('--minutes', type=float, default=CLAIM_MINUTES, help='daemon pause length')
    sub.add_parser('unclaim', help='Give the identity(ies) back to the daemon (resume)')
    watcher = sub.add_parser('watch')
    watcher.add_argument('--once', action='store_true',
                         help='Exit when a message or a tracked change arrives; re-arm after handling it')
    watcher.add_argument('--wait', type=int, default=25, help='Long-poll seconds per call (0..25, default 25)')
    watcher.add_argument('--slice', type=float, help='Return after about this many seconds even when nothing '
                         'arrived (the daemon uses 10 s slices)')
    sub.add_parser('alive', help='Report alive once (rule 7a): renews the lease, journaled at most once a minute')
    notifier = sub.add_parser('notify', help='Interactive session notifier (rule 7b): alive + inbox every few '
                              'seconds, one line per new message; run it under a background monitor')
    notifier.add_argument('--every', type=int, default=NOTIFY_EVERY, help='Seconds per poll (1..10, default %(default)s)')
    args = parser.parse_args(argv)
    if args.command == 'whoami':
        return whoami(args)
    configs, info = config_paths(args)
    if args.command in ('claim', 'unclaim'):
        rc = 0
        for path in configs:
            config = json.loads(path.read_text(encoding='utf-8'))
            if args.command == 'claim':
                result = claim(config, path, info, args.minutes)
            else:
                result = unclaim(config, path)
            print('MAILBOX %s %s: %s%s' % (args.command, result['identity'], result['state'],
                                          ' (%s)' % result['detail'] if result.get('detail') else ''))
            print(json.dumps(result))
            rc = rc or (3 if result['state'] in ('held-locally', 'alive-elsewhere') else 0)
        return rc
    if len(configs) > 1:
        parser.error('several identities resolve (%s): pass --identity or --config'
                     % ', '.join(p.stem for p in configs))
    config_path = configs[0]
    if args.command == 'init':
        if config_path.exists():
            parser.error('configuration already exists; use another path instead of rotating a live token')
        if not valid_identity(args.peer):
            parser.error('identity must be HOST-AGENT such as pc-codex (bare %s are legacy)' % HOST_LIST)
        parsed = urllib.parse.urlsplit(args.url)
        if parsed.scheme not in ('http', 'https') or not parsed.hostname or parsed.username or parsed.query or parsed.fragment:
            parser.error('expected an HTTP(S) server URL without credentials or query')
        if not args.token:
            print('MAILBOX warning: no --token, so a new random token was generated. Only the config a server is '
                  'started with (serve) may do that; a client must use the server\'s token or every call gets 401.',
                  file=sys.stderr)
        write_json(config_path, {'url': args.url.rstrip('/'), 'peer': args.peer,
                                 'token': args.token or secrets.token_urlsafe(32)})
        print('Created ' + str(config_path) + ' (private; do not commit)')
        return
    config = json.loads(config_path.read_text(encoding='utf-8'))
    if args.command == 'serve':
        if args.retire_after_days < 0:
            parser.error('--retire-after-days must be 0 (off) or positive')
        journal = Journal(args.journal, args.allowlist, args.user_identity, coordinators=args.coordinator)
        journal.retire_after = args.retire_after_days * 86400
        server = make_server(args.bind, args.port, journal, config['token'], args.artifacts)
        start_sweeper(journal)
        print('MAILBOX protocol %d listening on %s:%s; journal %s; register gate %s; users %s; coordinators %s; '
              'lease %d s; retire after %s' % (
                  PROTOCOL, *server.server_address, args.journal, journal.gate_summary(),
                  ','.join(sorted(journal.user_identities())) or 'none', ','.join(sorted(journal.coordinators)),
                  LEASE, '%g days' % args.retire_after_days if args.retire_after_days else 'never (sweep off)'),
            flush=True)
        try:
            server.serve_forever()
        finally:
            server.server_close()
    elif args.command == 'register':
        print(json.dumps(register(config, config_path, args.tool, args.takeover, args.release)))
    elif args.command == 'agents':
        listing = request(config, '/agents' + ('?retired=1' if args.retired else ''))
        print('MAILBOX register gate: %s' % listing.get('register_gate', 'unknown (older server)'))
        if 'user_identities' in listing:
            print('MAILBOX user identities: %s' % (', '.join(listing['user_identities']) or 'none'))
        for agent in listing['agents']:
            print('AGENT {identity} {state} tool={tool} cwd={cwd}{context} last={last} alive={alive}{retired}'
                  '{kindtag}'.format(
                kindtag=' kind=user' if agent.get('kind') == 'user' else '',
                alive=iso(agent['last_alive']) if agent.get('last_alive') else 'never',
                context=''.join(' %s=%s' % (k, agent[k] or '.') for k in CONTEXT_KEYS if k in agent),
                last=iso(agent['last_seen']), **dict(agent, retired=' RETIRED %s by %s' % (
                    iso(agent['retired']), agent.get('retired_by', '?')) if agent.get('retired') else '')))
    elif args.command == 'alive':
        agent = send_alive(config, config_path)
        if agent is None:
            print('MAILBOX alive: the server has no /alive (older server); watch and collect renew the lease')
            return 1
        print('MAILBOX alive %s %s, lease until %s' % (agent['identity'], agent['state'], iso(agent['lease_expires'])))
    elif args.command == 'notify':
        if not 1 <= args.every <= 10:
            parser.error('--every must be 1..10 seconds (rule 7a: alive at least every 10 s)')
        return notify(config, config_path, args.every)
    elif args.command == 'retire':
        agent = agent_request(config, config_path, '/retire', dict(target=args.identity, undo=args.undo))
        print('%s %s (state %s)' % (agent['identity'], 'retired' if agent.get('retired') else 'not retired',
                                    agent['state']))
    elif args.command == 'lock':
        data = dict(action=args.action, name=args.name, holder=config['peer'], ttl=args.ttl, reason=args.reason)
        if AGENT.match(config.get('peer', '')):
            result = agent_request(config, config_path, '/locks', data)  # bound to this identity's session
        else:
            result = legacy_request(config, '/locks', data)
        print(json.dumps(result))
    elif args.command == 'locks':
        for lock in request(config, '/locks')['locks']:
            print('LOCK {name} held by {holder} until {until}: {reason}'.format(until=iso(lock['expires']), **lock))
    elif args.command == 'send':
        body = args.text if args.text is not None else args.file.read_text(encoding='utf-8')
        deadline = None if args.deadline is None else time.time() + 60 * args.deadline
        item = send_message(config, config_path, args.to, body, args.owner, deadline, args.id, args.legacy)
        to = item.get('to', '?')
        print('Stored message #%s (%s) for %s; receipt is not an acknowledgement: use track --id' % (
            item['seq'], item['id'], ','.join(to) if isinstance(to, list) else to))
    elif args.command == 'fetch':
        payload = request_bytes(config, '/artifact?' + urllib.parse.urlencode({'name': args.name}))
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_bytes(payload)
        print('Saved evidence to ' + str(args.out))
    elif args.command == 'status':
        health = request(config, '/health')
        print(json.dumps(health))
        print('MAILBOX register gate: %s' % health.get('register_gate', 'unknown (older server)'))
        for line in show_overdue(request(config, '/overdue')['overdue']):
            print(line)
    elif args.command == 'overdue':
        items = request(config, '/overdue')['overdue']
        print('MAILBOX: %d overdue item(s)' % len(items))
        for line in show_overdue(items):
            print(line)
    elif args.command == 'track':
        try:
            print(show_track(request(config, '/track?' + urllib.parse.urlencode({'id': args.id}))))
        except urllib.error.HTTPError as error:
            raise refusal(error)
    elif args.command == 'reassign' and args.from_owner:
        result = agent_request(config, config_path, '/reassign', {'from': args.from_owner, 'to': args.to})
        for item in result['moved']:
            print(show_track(item))
        for item in result['skipped']:
            print('SKIPPED #%d %s: %s' % (item['seq'], item['id'], item['reason']))
        print('MOVED %d REQUEST(s) from %s to %s' % (len(result['moved']), args.from_owner, args.to))
    elif args.command == 'reassign':
        print(show_track(agent_request(config, config_path, '/reassign', dict(id=args.id, to=args.to))))
    elif args.command == 'history':
        result = request(config, '/history?' + urllib.parse.urlencode({'identity': args.identity}))
        agent = result['agent']
        print('HISTORY %s %s%s' % (agent['identity'], agent['state'], ' RETIRED %s by %s' % (
            iso(agent['retired']), agent.get('retired_by', '?')) if agent.get('retired') else ''))
        for m in result['messages']:
            print('#%d %s %s %s -> %s: %s' % (m['seq'], m['id'], m['kind'], m['sender'], ','.join(m['to']),
                                             m['text']))
        for r in result['closed']:
            kept = r.get('kept') or {}
            print('#%s %s %s %s closed %s%s' % (r.get('seq', '?'), r['id'], r.get('kind', '?'), r.get('sender', '?'),
                                               iso(r['closed']) if r.get('closed') else '?',
                                               ': ' + kept['text'] if kept else ''))
    elif args.command == 'collect':
        collect(config, config_path, acknowledge=not args.no_ack, legacy_inbox=args.legacy_inbox)
    elif args.command == 'pending':
        pending = pending_messages(config, config_path)
        print('MAILBOX: %d pending incoming message(s)' % len(pending))
        for item in pending:
            print('PENDING #{seq} {id} {sender} -> {recipient} [{time}]\n{text}'.format(
                **dict(item, recipient=recipient_of(item))), flush=True)
    elif args.command == 'consent':
        if args.consent_command == 'check':
            try:
                payload = check_consent(config, config_path, args.seq, args.action, args.target)
            except ConsentError as error:
                print('CONSENT #%d refused: %s' % (args.seq, error))
                return 1
            print('CONSENT #%d ok: %s %s for %s, re #%d, expires %s' % (
                args.seq, payload['action'], payload['target'], payload['agent'], payload['re'], payload['expires']))
        else:
            record = use_consent(config, config_path, args.seq)
            print('CONSENT #%d used at %s: %s %s' % (args.seq, iso(record['used']), record['action'],
                                                      record['target']))
    elif args.command == 'done':
        for item in mark_done(config, config_path, args.id, args.seq):
            print('Marked message #%d (%s) done' % (item['seq'], item['id']))
    else:
        watch(config, config_path, once=getattr(args, 'once', False), continuous=args.command == 'watch',
              wait=getattr(args, 'wait', 25), slice_seconds=getattr(args, 'slice', None))


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
    except urllib.error.HTTPError as error:
        print('MAILBOX error: ' + str(refusal(error) if error.code < 500 else error), file=sys.stderr)
        sys.exit(1)
    except (OSError, ValueError) as error:
        print('MAILBOX error: ' + str(error), file=sys.stderr)
        sys.exit(1)
