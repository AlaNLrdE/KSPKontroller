"""Exercise durability, authenticated transport, protocol 4 delivery state and protocol 3 interoperation."""
import contextlib
import io
import json
import os
import socket
import subprocess
import sys
from pathlib import Path
import tempfile
import threading
import time
import unittest
from unittest.mock import patch
import urllib.error
import urllib.parse
import urllib.request

import agent_daemon
import agent_identity
import agent_mailbox
from agent_mailbox import (Journal, LockBusy, Conflict, MailboxError, make_server, request, digest, core_digest,
                           register, send_message, collect, pending_messages, mark_done, watch, history_messages,
                           LEASE, OVERDUE_ARCHIVE, OVERDUE_ACK)

S1, S2 = 'session-one-0000000001', 'session-two-0000000002'
ME_HOLDER = dict(host=socket.gethostname(), pid=31337, start='me', name='claude', how='session')


class V3Client:
    """The protocol 3 client's collect logic (commit 979130f): events filtered by `to`, archive by digest."""
    def __init__(self, config):
        self.config, self.history = config, []

    def collect(self):
        after, events = 0, []
        while True:
            page = request(self.config, '/events?' + urllib.parse.urlencode({'after': after, 'wait': 0}))['events']
            events.extend(page)
            if len(page) < 100:
                break
            after = page[-1]['seq']
        for item in events:
            if item['to'] == self.config['peer']:
                self.history.append(item)
                request(self.config, '/archive', dict(seq=item['seq'], peer=self.config['peer'], digest=digest(item)))


class MailboxTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.journal = Journal(self.root / 'shared.jsonl')
        self.server = make_server('127.0.0.1', 0, self.journal, 'test-only-secret', self.root / 'evidence')
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.config = dict(url='http://127.0.0.1:%s' % self.server.server_port,
                           token='test-only-secret', peer='pc')  # a legacy protocol 3 identity
        self.quiet = contextlib.redirect_stdout(io.StringIO())
        self.quiet.__enter__()
        self.extra = []  # further journals, closed before the temporary folder is removed (Windows)

    def tearDown(self):
        self.quiet.__exit__(None, None, None)
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()
        self.journal.close()
        for journal in self.extra:
            journal.close()
        self.temp.cleanup()

    def agent(self, identity, name=None):
        """A protocol 4 agent: its own config file (hence own session, history and done files)."""
        path = self.root / ((name or identity) + '.json')
        config = dict(self.config, peer=identity)
        path.write_text(json.dumps(config))
        register(config, path)
        return config, path

    # -- identity resolution: register context, claim, unclaim ---------------------------------------------------
    def test_register_context_is_optional_and_shown_by_agents(self):
        view = self.journal.register('pc-claude', S1, 'claude', '/w', context=dict(repo='KSPKontroller',
                                                                                   scope='tools', head='abc'))
        self.assertEqual((view['repo'], view['scope'], view['head']), ('KSPKontroller', 'tools', 'abc'))
        old = self.journal.register('pc-codex', S2, 'codex', '/w')  # an old client sends none of them
        self.assertNotIn('repo', old)
        with self.assertRaises(ValueError):
            self.journal.register('pc-other', S2, 'x', '/w', context=dict(repo='x' * 201))
        config, path = self.agent('pi-claude')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            agent_mailbox.main(['--config', str(path), 'agents'])
        self.assertIn('repo=KSPKontroller scope=tools head=abc', out.getvalue())

    def claimant(self, identity='pc-claude', folder='new'):
        path = self.root / folder / (identity + '.json')
        path.parent.mkdir(parents=True, exist_ok=True)
        config = dict(self.config, peer=identity)
        path.write_text(json.dumps(config))
        return config, path

    def test_claim_never_takes_an_identity_alive_elsewhere(self):
        self.agent('pc-claude')  # a live lease from another config (another machine's session)
        config, path = self.claimant()
        result = agent_mailbox.claim(config, path, dict(worktree=str(self.root)), holder=ME_HOLDER, env={})
        self.assertEqual(result['state'], 'alive-elsewhere')
        self.assertIsNone(agent_identity.read_home(path))
        self.assertFalse(agent_daemon.files(path)['pause'].exists())

    def test_claim_never_takes_an_identity_from_a_live_local_session(self):
        config, path = self.claimant()
        other = dict(ME_HOLDER, pid=4242, start='other')
        agent_mailbox.write_json(agent_identity.home_path(path), dict(worktree='/old', holder=other, pid=4242))
        with patch.object(agent_daemon, 'holder_state', return_value='alive'):
            result = agent_mailbox.claim(config, path, dict(worktree=str(self.root)), holder=ME_HOLDER, env={})
        self.assertEqual(result['state'], 'held-locally')
        self.assertIn('4242', result['detail'])
        self.assertEqual(agent_identity.read_home(path)['worktree'], '/old')  # unchanged

    def test_claim_of_a_dead_identity_takes_over_and_announces_it(self):
        self.journal.register('pc-claude', S1, 'claude', '/old/checkout', now=time.time() - 4000)
        pi, pi_path = self.agent('pi-claude')
        send_message(pi, pi_path, 'pc-claude', 'REQUEST: please do x', message_id='req-x')
        config, path = self.claimant()
        dead = dict(ME_HOLDER, pid=4242, start='gone')
        agent_mailbox.write_json(agent_identity.home_path(path), dict(worktree='/old/checkout', holder=dead))
        info = dict(worktree=str(self.root), repo='KSPKontroller', scope='tools', branch='main', head='abc')
        with patch.object(agent_daemon, 'holder_state', return_value='gone'):
            result = agent_mailbox.claim(config, path, info, holder=ME_HOLDER, env={})
        self.assertEqual((result['state'], result['how'], result['pending']), ('claimed', 'takeover', 1))
        home = agent_identity.read_home(path)
        self.assertEqual((home['worktree'], home['repo'], home['scope'], home['branch'], home['pid']),
                         (str(self.root), 'KSPKontroller', 'tools', 'main', ME_HOLDER['pid']))
        self.assertNotIn(read_session(path), json.dumps(home))  # only a digest of the session secret
        pause = json.loads(agent_daemon.files(path)['pause'].read_text(encoding='utf-8'))
        self.assertEqual((pause['by'], pause['holder']), ('claim', ME_HOLDER))
        collect(pi, pi_path)
        texts = [m['text'] for m in pending_messages(pi, pi_path)]
        handover = [t for t in texts if t.startswith('INFO HANDOVER: pc-claude claimed by a new session in ')]
        self.assertEqual(len(handover), 1, texts)
        self.assertIn('(was claude PID 4242 on %s in /old/checkout)' % ME_HOLDER['host'], handover[0])
        self.assertIn('pending: #', handover[0])
        self.assertIn('req-x', handover[0])
        # the same session claiming again announces nothing new
        again = agent_mailbox.claim(config, path, info, holder=ME_HOLDER, env={})
        self.assertEqual((again['state'], again['how'], again['handover']), ('claimed', 'registered', None))

    def test_claim_and_unclaim_are_skipped_inside_a_daemon_run(self):
        config, path = self.claimant()
        for call in (agent_mailbox.claim, agent_mailbox.unclaim):
            result = call(config, path, holder=ME_HOLDER, env={'AGENT_DAEMON_RUN': '1'})
            self.assertEqual(result['state'], 'skipped')
        self.assertIsNone(agent_identity.read_home(path))

    def test_unclaim_resumes_the_daemon_and_keeps_the_worktree(self):
        config, path = self.claimant()
        agent_mailbox.claim(config, path, dict(worktree=str(self.root)), holder=ME_HOLDER, env={})
        f = agent_daemon.files(path)
        self.assertTrue(agent_daemon.paused_until(f))
        other = dict(ME_HOLDER, pid=99, start='x')
        with patch.object(agent_daemon, 'holder_state', return_value='alive'):
            refused = agent_mailbox.unclaim(config, path, holder=other, env={})
        self.assertEqual(refused['state'], 'held-locally')
        result = agent_mailbox.unclaim(config, path, holder=ME_HOLDER, env={})
        self.assertEqual(result['state'], 'released')
        self.assertFalse(agent_daemon.paused_until(f))
        home = agent_identity.read_home(path)
        self.assertEqual((home['worktree'], home['holder']), (str(self.root), None))

    def send(self, **changes):
        data = dict(sender='mac', to='pc', text='Ready to test: Δv', id='one')
        data.update(changes)
        return request(self.config, '/messages', data)

    def assertRefused(self, code, call, *args, **kwargs):
        with self.assertRaises((MailboxError, urllib.error.HTTPError)) as caught:
            call(*args, **kwargs)
        self.assertEqual(caught.exception.code, code)
        if isinstance(caught.exception, urllib.error.HTTPError):
            caught.exception.close()
        return caught.exception

    def reopen(self):
        restarted = Journal(self.journal.path)
        self.addCleanup(restarted.close)
        return restarted

    # -- registration --------------------------------------------------------------------------------------------
    def test_two_clients_on_one_identity_are_refused(self):
        first, first_path = self.agent('pc-codex')
        second, second_path = dict(self.config, peer='pc-codex'), self.root / 'other-pc-codex.json'
        second_path.write_text(json.dumps(second))
        error = self.assertRefused(409, register, second, second_path)
        self.assertIn('live session', str(error))
        self.assertRefused(409, register, second, second_path, takeover=True)  # never while the lease is alive
        self.assertRefused(409, collect, second, second_path)
        collect(first, first_path)  # the holder keeps working
        names = [(a['identity'], a['state'], a['tool']) for a in request(self.config, '/agents')['agents']]
        self.assertEqual(names, [('pc-codex', 'active', 'codex')])
        self.assertNotIn('session', json.dumps(request(self.config, '/agents')))
        # Journal level, with controlled time: lease expiry and explicit release allow a confirmed takeover
        j = self.journal
        j.register('mac-claude', S1, 'claude', '/a', now=1000.0)
        with self.assertRaises(Conflict):
            j.register('mac-claude', S2, 'claude', '/b', takeover=True, now=1000.0 + LEASE - 1)
        with self.assertRaises(Conflict):  # expired, but taking over must be explicit
            j.register('mac-claude', S2, 'claude', '/b', now=1000.0 + LEASE + 1)
        self.assertEqual(j.register('mac-claude', S2, 'claude', '/b', takeover=True, now=1100.0)['cwd'], '/b')
        with self.assertRaises(Conflict):  # the old session is now refused
            j.inbox('mac-claude', S1, now=1101.0)
        j.register('mac-claude', S2, 'claude', '/b', release=True, now=1102.0)
        self.assertEqual(j.register('mac-claude', S1, 'claude', '/a', takeover=True, now=1103.0)['state'], 'active')
        for bad in ('pc', 'pc_codex', 'laptop-claude'):
            with self.assertRaises(ValueError):
                j.register(bad, S1, 'x', '/')

    # -- register gate (mailbox #807) ------------------------------------------------------------------------------
    def gate(self, content):
        path = self.root / 'allowlist.json'
        if content is None:
            if path.exists():
                path.unlink()
        else:
            path.write_bytes(content if isinstance(content, bytes) else json.dumps(content).encode())

    def test_register_gate_is_off_without_an_allowlist(self):
        self.agent('pc-newcomer')  # current behaviour: any HOST-AGENT identity registers
        self.assertEqual(request(self.config, '/health')['register_gate'], 'off')
        self.assertEqual(request(self.config, '/agents')['register_gate'], 'off')

    def test_register_gate_refuses_unknown_and_admits_listed_identities(self):
        self.gate(['pc-claude', 'pi-claude'])
        stranger, stranger_path = dict(self.config, peer='pc-stranger'), self.root / 'pc-stranger.json'
        stranger_path.write_text(json.dumps(stranger))
        with contextlib.redirect_stderr(io.StringIO()) as log:
            error = self.assertRefused(403, register, stranger, stranger_path)
        self.assertIn(agent_mailbox.GATE_REFUSAL, str(error))
        self.assertIn('refused new identity pc-stranger', log.getvalue())  # the server log line
        self.assertNotIn('pc-stranger', self.journal.agents)
        self.assertFalse(stranger_path.with_suffix('.session.json').exists())
        self.agent('pc-claude')
        self.assertEqual(request(self.config, '/health')['register_gate'], 'on (2 identities)')
        self.gate(['pc-claude', 'pi-claude', 'pc-stranger'])  # re-read on each register: no restart
        register(stranger, stranger_path)
        self.assertEqual(request(self.config, '/agents')['register_gate'], 'on (3 identities)')

    def test_register_gate_never_locks_out_a_journal_identity(self):
        j = self.journal
        j.register('pc-claude', S1, 'claude', '/a', now=1000.0)
        j.register('mac-claude', S1, 'claude', '/m', now=1000.0)
        self.gate(['pc-claude'])  # mac-claude is live but was left off the list during the rollout
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(j.register('pc-claude', S1, 'claude', '/a', now=1010.0)['state'], 'active')  # renew
            self.assertEqual(j.register('pc-claude', S2, 'claude', '/b', takeover=True,
                                        now=1200.0)['cwd'], '/b')  # takeover
            self.assertEqual(j.register('mac-claude', S1, 'claude', '/m', now=1020.0)['state'], 'active')
            j.inbox('mac-claude', S1, now=1021.0)  # its lease renewal (heartbeat) keeps working
            self.assertEqual(j.register('mac-claude', S2, 'claude', '/n', takeover=True,
                                        now=1021.0 + LEASE + 1)['cwd'], '/n')
            with self.assertRaises(Conflict):  # the other gates (live lease) still apply
                j.register('pc-claude', S1, 'claude', '/a', takeover=True, now=1210.0)
            with self.assertRaises(agent_mailbox.Forbidden):
                j.register('mac-codex', S1, 'codex', '/x', now=1030.0)

    def test_invalid_allowlist_fails_closed_for_new_identities_only(self):
        self.journal.register('pc-claude', S1, 'claude', '/a', now=time.time())
        newcomer, newcomer_path = dict(self.config, peer='pc-newcomer'), self.root / 'pc-newcomer.json'
        newcomer_path.write_text(json.dumps(newcomer))
        for bad in (b'["pc-claude",', b'{"pc-claude": true}', ['pc-claude', 'pc'], ['pc-claude', 7], b'\xff\xfe'):
            self.gate(bad)
            with contextlib.redirect_stderr(io.StringIO()) as log:
                error = self.assertRefused(403, register, newcomer, newcomer_path)
                self.assertEqual(self.journal.register('pc-claude', S1, 'claude', '/a')['state'], 'active')
            self.assertIn('allowlist is invalid', str(error))
            self.assertIn('refused new identity pc-newcomer', log.getvalue())
            self.assertIn('invalid allowlist', request(self.config, '/health')['register_gate'])
        self.assertTrue(request(self.config, '/health')['ok'])  # the server never crashed
        self.gate(None)
        register(newcomer, newcomer_path)

    def test_register_gate_cli_shows_state_and_exits_non_zero_on_403(self):
        import subprocess
        import sys
        config, path = self.agent('pi-claude')
        self.gate(['pi-claude'])
        out = io.StringIO()
        with patch('sys.argv', ['agent_mailbox.py']), contextlib.redirect_stdout(out):
            agent_mailbox.main(['--config', str(path), 'agents'])
            agent_mailbox.main(['--config', str(path), 'status'])
        self.assertEqual(out.getvalue().count('MAILBOX register gate: on (1 identities)'), 2)
        stranger = self.root / 'pc-stranger.json'
        stranger.write_text(json.dumps(dict(self.config, peer='pc-stranger')))
        script = Path(agent_mailbox.__file__).resolve()
        with contextlib.redirect_stderr(io.StringIO()):
            run = subprocess.run([sys.executable, str(script), '--config', str(stranger), 'register'],
                                 capture_output=True, text=True, timeout=60, cwd=str(self.root))
        self.assertEqual(run.returncode, 1)
        self.assertIn('MAILBOX error: HTTP 403: ' + agent_mailbox.GATE_REFUSAL, run.stderr)

    def test_agents_on_one_host_have_separate_identities_and_inboxes(self):
        mac, mac_path = self.agent('mac-claude')
        claude, claude_path = self.agent('pc-claude')
        codex, codex_path = self.agent('pc-codex')
        send_message(mac, mac_path, 'pc-claude', 'REQUEST bridge', message_id='c1')
        send_message(mac, mac_path, 'pc-codex', 'REQUEST pi setup', message_id='x1')
        collect(claude, claude_path, acknowledge=False)
        self.assertEqual([m['text'] for m in pending_messages(claude, claude_path)], ['REQUEST bridge'])
        self.assertEqual([m['text'] for m in pending_messages(codex, codex_path)], ['REQUEST pi setup'])
        for bad in ('pc_codex', 'PC', 'laptop', 'pc-', 'pc-' + 'x' * 21):
            self.assertRefused(400, self.send, sender='mac', to=bad, id='bad-' + bad)

    # -- addressing ----------------------------------------------------------------------------------------------
    def test_broadcast_to_three_agents_is_read_by_each_separately(self):
        mac, mac_path = self.agent('mac-claude')
        others = [self.agent(name) for name in ('pc-claude', 'pc-codex', 'pi-claude')]
        sent = send_message(mac, mac_path, 'pc-claude,pc-codex,pi-claude', 'NOTICE: main is at 6f887e7', message_id='b1')
        self.assertEqual(sent['to'], ['pc-claude', 'pc-codex', 'pi-claude'])
        for index, (config, path) in enumerate(others):
            self.assertIn('b1', self.journal.messages)  # others' copies survive every earlier collect
            collect(config, path)
            self.assertEqual([m['id'] for m in history_messages(path.with_suffix('.history.md'))], ['b1'])
            states = request(self.config, '/track?id=b1')
            if index < 2:
                self.assertEqual(states['state'][config['peer']]['state'], 'archived')
        self.assertNotIn('b1', self.journal.messages)  # compacted once the last recipient archived it
        self.assertEqual(sorted(self.journal.receipts['b1']['recipients']), ['pc-claude', 'pc-codex', 'pi-claude'])

    def test_host_group_and_all_expand_to_registered_agents_at_send_time(self):
        mac, mac_path = self.agent('mac-claude')
        self.agent('pc-claude')
        self.agent('pc-codex')
        self.assertEqual(send_message(mac, mac_path, 'pc', 'INFO to PC', message_id='g1')['to'],
                         ['pc-claude', 'pc-codex'])
        self.agent('pi-claude')
        self.assertEqual(send_message(mac, mac_path, 'all', 'INFO to all', message_id='g2')['to'],
                         ['pc-claude', 'pc-codex', 'pi-claude'])  # sender excluded
        self.assertEqual(self.journal.messages['g1']['to'], ['pc-claude', 'pc-codex'])  # fixed when sent
        self.assertEqual(send_message(mac, mac_path, 'pc,pc-codex,pi', 'INFO dedup', message_id='g3')['to'],
                         ['pc-claude', 'pc-codex', 'pi-claude'])

    def test_alienware_is_a_host(self):
        # user decision 2026-12-13: alienware joins as the fourth host, its hub is alienware-hub
        mac, mac_path = self.agent('mac-hub')
        self.assertRefused(400, send_message, mac, mac_path, 'alienware', 'nobody registered on alienware yet')
        hub, hub_path = self.agent('alienware-hub')
        self.assertIn('alienware-hub', [a['identity'] for a in request(self.config, '/agents')['agents']])
        self.assertEqual(send_message(mac, mac_path, 'alienware', 'INFO to alienware', message_id='aw1')['to'],
                         ['alienware-hub'])
        self.assertEqual(send_message(hub, hub_path, 'mac-hub', 'INFO from alienware', message_id='aw2')['to'],
                         ['mac-hub'])
        self.assertTrue(agent_mailbox.valid_identity('alienware'))
        for bad in ('foo-hub', 'foo', 'alien-hub', 'alienwarex-hub'):
            self.assertFalse(agent_mailbox.valid_identity(bad), bad)
        with self.assertRaises(ValueError):
            self.journal.register('foo-hub', S1, 'claude', '/w')
        stranger, stranger_path = dict(self.config, peer='foo-hub'), self.root / 'foo-hub.json'
        stranger_path.write_text(json.dumps(stranger))
        with self.assertRaises(ValueError):  # the client refuses before it asks the server
            register(stranger, stranger_path)
        self.assertRefused(400, send_message, mac, mac_path, 'foo', 'not a host group')

    def test_unknown_recipient_and_empty_group_are_rejected(self):
        mac, mac_path = self.agent('mac-claude')
        self.agent('pc-claude')
        before = dict(self.journal.messages)
        self.assertIn('unknown recipient', str(self.assertRefused(400, send_message, mac, mac_path, 'pc-cluade', 'x')))
        self.assertRefused(400, send_message, mac, mac_path, 'pi', 'nobody registered on the Pi')
        self.assertRefused(400, send_message, mac, mac_path, 'pc-claude,laptop', 'one bad name refuses all')
        self.assertRefused(400, send_message, mac, mac_path, 'mac', 'only the sender on that host')
        self.assertEqual(self.journal.messages, before)

    def test_request_needs_exactly_one_owner_among_recipients(self):
        mac, mac_path = self.agent('mac-claude')
        claude, claude_path = self.agent('pc-claude')
        codex, codex_path = self.agent('pc-codex')
        self.assertRefused(400, send_message, mac, mac_path, 'pc', 'REQUEST: deploy')
        self.assertRefused(400, send_message, mac, mac_path, 'pc', 'REQUEST: deploy', owner='pi-claude')
        self.assertRefused(400, send_message, mac, mac_path, 'pc', 'INFO with owner', owner='pc-codex')
        self.assertEqual(send_message(mac, mac_path, 'pc-claude', 'REQUEST solo', message_id='solo')['owner'],
                         'pc-claude')  # a single recipient owns it by default
        m = send_message(mac, mac_path, 'pc', 'REQUEST: deploy', owner='pc-codex', message_id='r1')
        self.assertEqual((m['owner'], m['to']), ('pc-codex', ['pc-claude', 'pc-codex']))
        collect(claude, claude_path)
        collect(codex, codex_path)
        acks = [x for x in self.journal.messages.values() if x['kind'] == 'ACK']
        self.assertEqual([(a['sender'], a['to']) for a in acks], [('pc-claude', ['mac-claude']),
                                                                  ('pc-codex', ['mac-claude'])])
        self.assertEqual(acks[1]['text'].split()[1], '#%d' % m['seq'])  # only the owner ACKs r1
        self.assertIn('r1', self.journal.messages)  # informational copy archived, owner not done yet
        mark_done(codex, codex_path, message_id='r1')
        self.assertNotIn('r1', self.journal.messages)

    # -- per-recipient state -------------------------------------------------------------------------------------
    def test_collect_copies_before_archiving_and_requests_survive_until_done(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        first = send_message(mac, mac_path, 'pc-claude', 'REQUEST: investigate orbit', message_id='q1')
        history = collect(pc, pc_path)
        self.assertEqual([(m['id'], m['recipient']) for m in history_messages(history)], [('q1', 'pc-claude')])
        entry = self.journal.messages['q1']['state']['pc-claude']
        self.assertEqual(entry['state'], 'acked')
        self.assertLessEqual(entry['delivered'], entry['archived'])
        ack = self.journal.messages['ack-pc-claude-%d' % first['seq']]
        self.assertEqual((ack['to'], ack['kind']), (['mac-claude'], 'ACK'))
        collect(pc, pc_path)
        self.assertEqual(sum(m['kind'] == 'ACK' for m in self.journal.messages.values()), 1)  # no ACK multiplication
        self.assertEqual(len(history_messages(history)), 1)
        self.assertEqual([m['id'] for m in pending_messages(pc, pc_path)], ['q1'])
        mark_done(pc, pc_path, message_id='q1')
        self.assertEqual(pending_messages(pc, pc_path), [])
        self.assertEqual(self.journal.receipts['q1']['recipients'], {'pc-claude': 'done'})
        collect(mac, mac_path)  # the sender archives the ACK; ACKs never trigger ACKs
        self.assertEqual(self.journal.messages, {})

    def test_delivered_messages_stay_pending_until_done_in_any_order(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        send_message(mac, mac_path, 'pc-claude', 'First', message_id='one')
        send_message(mac, mac_path, 'pc-claude', 'Another request', message_id='two')
        watch(pc, pc_path, continuous=False)
        self.assertEqual(self.journal.messages['one']['state']['pc-claude']['state'], 'delivered')
        self.assertEqual([m['id'] for m in pending_messages(pc, pc_path)], ['one', 'two'])
        mark_done(pc, pc_path, seq=self.journal.messages['two']['seq'])  # per message, not "the oldest"
        self.assertEqual([m['id'] for m in pending_messages(pc, pc_path)], ['one'])
        with self.assertRaises(ValueError):
            mark_done(pc, pc_path, message_id='two')
        mark_done(pc, pc_path, message_id='one')
        self.assertEqual(pending_messages(pc, pc_path), [])

    def test_pending_ignores_outgoing_messages(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        session = json.loads(pc_path.with_suffix('.session.json').read_text())['session']
        for i in range(102):
            self.journal.send(dict(v=4, sender='pc-claude', session=session, to='mac-claude', text='Outgoing',
                                   id=str(i)))
        incoming = send_message(mac, mac_path, 'pc-claude', 'Incoming', message_id='incoming')
        self.assertEqual([m['seq'] for m in pending_messages(pc, pc_path)], [incoming['seq']])
        mark_done(pc, pc_path, message_id='incoming')
        self.assertEqual(pending_messages(pc, pc_path), [])

    def test_crash_between_archive_and_done_is_recovered_from_the_server(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        send_message(mac, mac_path, 'pc-claude', 'REQUEST: rebuild', message_id='crash')
        real = agent_mailbox.request
        def fail_state(config, route, data=None):
            if route == '/state':
                raise OSError('connection lost after the local history write')
            return real(config, route, data)
        with patch('agent_mailbox.request', side_effect=fail_state):
            with self.assertRaises(OSError):
                collect(pc, pc_path)
        self.assertEqual(self.journal.messages['crash']['state']['pc-claude']['state'], 'delivered')
        collect(pc, pc_path)  # the retry archives on the server without duplicating local history
        self.assertEqual(len(history_messages(pc_path.with_suffix('.history.md'))), 1)
        self.assertEqual(self.journal.messages['crash']['state']['pc-claude']['state'], 'acked')
        pc_path.with_suffix('.history.md').unlink()  # local files lost: the server still lists the work
        self.assertEqual([m['id'] for m in pending_messages(pc, pc_path)], ['crash'])
        mark_done(pc, pc_path, message_id='crash')
        pc_path.with_suffix('.done.json').unlink()
        collect(pc, pc_path)
        self.assertEqual(pending_messages(pc, pc_path), [])  # the done mark on the server survives
        self.assertEqual(self.journal.track('crash')['recipients'], {'pc-claude': 'done'})

    def test_archive_failure_leaves_server_state_and_wrong_recipient_cannot_archive(self):
        first = self.send(text='REQUEST: important')
        pc, pc_path = self.agent('pc-claude')
        request(self.config, '/messages', dict(sender='mac', to='pc-claude', text='REQUEST: two', id='two'))
        with patch('agent_mailbox.archive_message', side_effect=OSError('disk full')):
            with self.assertRaises(OSError):
                collect(pc, pc_path)
        self.assertEqual(self.journal.messages['two']['state']['pc-claude']['state'], 'delivered')
        self.assertEqual(self.journal.events(0, 0), [first, dict(first, seq=2, id='two', to='pc-claude',
                                                                 text='REQUEST: two',
                                                                 time=self.journal.messages['two']['time'])])
        with self.assertRaises(ValueError):
            self.journal.remove(1, 'mac', digest(first))
        with self.assertRaises(ValueError):
            self.journal.remove(1, 'pc', 'wrong copied digest')

    def test_tracking_and_watcher_report_acked_and_done(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        send_message(mac, mac_path, 'pc-claude', 'REQUEST: run tests', message_id='t1')
        self.assertEqual(request(self.config, '/track?id=t1')['state']['pc-claude']['state'], 'queued')
        collect(pc, pc_path)
        with contextlib.redirect_stdout(io.StringIO()) as out:
            watch(mac, mac_path, continuous=False)
        self.assertIn('MAILBOX TRACK #1 t1: pc-claude acked', out.getvalue())
        self.assertIn('ACK #1', out.getvalue())  # the ACK itself is an incoming message for the sender
        mark_done(pc, pc_path, message_id='t1')
        with contextlib.redirect_stdout(io.StringIO()) as out:
            watch(mac, mac_path, continuous=False)
        self.assertIn('MAILBOX TRACK #1 t1: pc-claude done', out.getvalue())
        with contextlib.redirect_stdout(io.StringIO()) as out:
            watch(mac, mac_path, continuous=False)
        self.assertEqual(out.getvalue(), '')  # each change is reported once
        self.assertTrue(request(self.config, '/track?id=t1')['closed'])
        self.assertRefused(404, request, self.config, '/track?id=nothing')

    def test_lease_expiry_and_stale_items_are_overdue(self):
        j = self.journal
        j.register('mac-claude', S1, 'claude', '/m', now=1000.0)
        j.register('pc-claude', S2, 'claude', '/p', now=1000.0)
        j.send(dict(v=4, sender='mac-claude', session=S1, to='pc-claude', text='REQUEST: flash', id='o1',
                    deadline=1000.0 + 20), now=1000.0)
        self.assertEqual(j.overdue(now=1001.0), [])
        reasons = lambda t: sorted(i['reason'].split(' ')[0] for i in j.overdue(now=t) if i['id'] == 'o1')
        self.assertEqual(reasons(1000.0 + LEASE + 1), ['past', 'recipient'])  # deadline 20 s, lease 35 s
        j.inbox('pc-claude', S2, now=1001.0 + LEASE)  # heartbeat + delivered
        self.assertEqual(reasons(1002.0 + LEASE), ['past'])
        t = 1001.0 + max(OVERDUE_ACK, LEASE + OVERDUE_ARCHIVE) + 1
        j.inbox('pc-claude', S2, now=t - 1)  # alive, but neither archived nor acked
        self.assertEqual(reasons(t), ['REQUEST', 'delivered', 'past'])
        self.assertEqual(request(self.config, '/health')['protocol'], 4)

    def test_retire_drops_a_dead_identity_from_routing_and_keeps_history(self):
        j, now = self.journal, 1000.0
        j.register('pi-hub', S1, 'claude', '/p', now=now)
        j.register('pc-codex', S2, 'codex', '/c', now=now)
        j.register('mac-claude', 'session-mac-000000000003', 'claude', '/m', now=now)
        send = lambda text, mid, to='all', owner=None, t=now: j.send(  # noqa: E731
            dict(v=4, sender='pi-hub', session=S1, to=to, owner=owner, text=text, id=mid), now=t)
        send('REQUEST: owned by codex', 'r1', to='pc-codex')
        send('INFO: to everybody', 'i1')
        later = now + LEASE + 10
        with self.assertRaises(Conflict):  # a live lease is refused
            j.retire('pi-hub', S1, 'pc-codex', now=now + 1)
        with self.assertRaises(Conflict) as caught:  # an owned unfinished REQUEST must be reassigned first
            j.retire('pi-hub', S1, 'pc-codex', now=later)
        self.assertIn('r1', str(caught.exception))
        with self.assertRaises(ValueError):
            j.retire('pi-hub', S1, 'pi-hub', now=later)
        j.reassign('pi-hub', S1, 'r1', 'mac-claude', now=later)
        retired = j.retire('pi-hub', S1, 'pc-codex', now=later)
        self.assertEqual((retired['retired'], retired['retired_by'], retired['state']), (later, 'pi-hub', 'gone'))
        self.assertEqual(j.retire('pi-hub', S1, 'pc-codex', now=later + 1)['retired'], later)  # idempotent
        self.assertEqual([a['identity'] for a in j.agents_list(now=later)], ['mac-claude', 'pi-hub'])
        self.assertIn('pc-codex', [a['identity'] for a in j.agents_list(now=later, retired=True)])
        self.assertTrue(j.messages['i1']['state']['pc-codex']['retired'])  # no longer waits for codex
        self.assertNotIn('pc-codex', [o['recipient'] for o in j.overdue(now=later + 10 * OVERDUE_ARCHIVE)])
        self.assertNotIn('pc-codex', send('INFO: after', 'i2', t=later)['to'])
        with self.assertRaises(ValueError):
            send('INFO: direct', 'i3', to='pc-codex', t=later)
        with self.assertRaises(Conflict):  # its old session and a takeover are both refused
            j.inbox('pc-codex', S2, now=later)
        with self.assertRaises(Conflict):
            j.register('pc-codex', 'session-new-000000000004', 'codex', '/c', takeover=True, now=later)
        restarted = Journal(j.path)
        try:
            self.assertEqual(restarted.agents['pc-codex']['retired'], later)  # durable
        finally:
            restarted.close()  # before tearDown: Windows cannot delete an open journal
        self.assertIn('i1', j.messages)  # history kept for the other recipients
        j.retire('pi-hub', S1, 'pc-codex', undo=True, now=later + 2)
        self.assertEqual(j.register('pc-codex', 'session-new-000000000004', 'codex', '/c', takeover=True,
                                    now=later + 3)['state'], 'active')

    def test_retire_command_over_http(self):
        pi, pi_path = self.agent('pi-hub')
        self.journal.register('pc-codex', S2, 'codex', '/c', now=0.0)  # lease long expired
        with patch('sys.argv', ['agent_mailbox.py']):
            agent_mailbox.main(['--config', str(pi_path), 'retire', 'pc-codex'])
            agent_mailbox.main(['--config', str(pi_path), 'agents', '--retired'])
        self.assertEqual([a['identity'] for a in request(self.config, '/agents')['agents']], ['pi-hub'])
        self.assertEqual(len(request(self.config, '/agents?retired=1')['agents']), 2)
        self.assertRefused(404, agent_mailbox.agent_request, pi, pi_path, '/retire', dict(target='pc-nobody'))

    def test_retired_identity_history_stays_readable(self):
        pi, pi_path = self.agent('pi-hub')
        j, now, S1 = self.journal, time.time(), read_session(pi_path)  # noqa: N806 (the coordinator's session)
        for identity, session in (('pc-workbench', S2), ('pc-hub', 'session-hub-000000000005')):
            j.register(identity, session, 'claude', '/x', now=now)
        j.send(dict(v=4, sender='pi-hub', session=S1, to='pc-workbench', text='INFO: never collected',
                    id='i1'), now=now)
        j.send(dict(v=4, sender='pc-workbench', session=S2, to='pi-hub', text='RESULT: sent by it',
                    id='r1'), now=now)
        later = now + LEASE + 10
        j.retire('pi-hub', S1, 'pc-workbench', now=later)
        self.assertNotIn('i1', j.messages)  # closed by the retirement ...
        self.assertEqual(j.receipts['i1']['kept']['text'], 'INFO: never collected')  # ... with its text kept
        j.set_state('pi-hub', S1, 'r1', 'archived', core_digest(j.messages['r1']), now=later)
        self.assertNotIn('kept', j.receipts['r1'])  # nobody retired among its recipients: a plain receipt
        history = j.history('pc-workbench', now=later)
        self.assertTrue(history['agent']['retired'])
        self.assertEqual([r['id'] for r in history['closed']], ['i1', 'r1'])
        restarted = Journal(j.path)
        try:
            self.assertEqual(restarted.history('pc-workbench')['closed'][0]['kept']['text'], 'INFO: never collected')
        finally:
            restarted.close()
        out = io.StringIO()
        with contextlib.redirect_stdout(out), patch('sys.argv', ['agent_mailbox.py']):
            agent_mailbox.main(['--config', str(pi_path), 'history', 'pc-workbench'])
        self.assertIn('HISTORY pc-workbench gone RETIRED', out.getvalue())
        self.assertIn('INFO: never collected', out.getvalue())
        with self.assertRaises(agent_mailbox.NotFound):
            j.history('pc-nobody')

    def test_reassign_from_moves_every_open_request_of_an_identity(self):
        pi, pi_path = self.agent('pi-hub')
        j, now, S1 = self.journal, time.time(), read_session(pi_path)  # noqa: N806 (the coordinator's session)
        hub = 'session-hub-000000000005'
        for identity, session in (('pc-workbench', S2), ('pc-hub', hub),
                                  ('mac-claude', 'session-mac-000000000003')):
            j.register(identity, session, 'claude', '/x', now=now)
        send = lambda mid, sender='mac-claude', session='session-mac-000000000003', kind='REQUEST': j.send(  # noqa
            dict(v=4, sender=sender, session=session, to='pc-workbench', text='%s: %s' % (kind, mid), id=mid), now=now)
        for mid in ('q1', 'q2'):
            send(mid)
        send('q3', sender='pc-hub', session=hub)
        send('i1', kind='INFO')
        send('q4')
        j.set_state('pc-workbench', S2, 'q4', 'done', core_digest(j.messages['q4']), now=now)  # finished: stays
        with self.assertRaises(agent_mailbox.Forbidden):
            j.reassign_all('mac-claude', 'session-mac-000000000003', 'pc-workbench', 'pc-hub', now=now)
        with self.assertRaises(ValueError):
            j.reassign_all('pi-hub', S1, 'pc-workbench', 'pc-nobody', now=now)
        with self.assertRaises(agent_mailbox.NotFound):
            j.reassign_all('pi-hub', S1, 'pc-nobody', 'pc-hub', now=now)
        result = j.reassign_all('pi-hub', S1, 'pc-workbench', 'pc-hub', now=now)
        self.assertEqual([m['id'] for m in result['moved']], ['q1', 'q2'])
        self.assertEqual([s['id'] for s in result['skipped']], ['q3'])  # the hub cannot own its own REQUEST
        self.assertEqual([j.messages[m]['owner'] for m in ('q1', 'q2', 'q3')], ['pc-hub', 'pc-hub', 'pc-workbench'])
        self.assertEqual(j.messages['reassign-1-1']['kind'], 'NOTICE')
        self.assertEqual(j.reassign_all('pi-hub', S1, 'pc-workbench', 'pc-hub', now=now)['moved'], [])
        # retire then works once q3 is answered; the retired identity's requests may also move afterwards
        j.set_state('pc-workbench', S2, 'q3', 'done', core_digest(j.messages['q3']), now=now)
        j.retire('pi-hub', S1, 'pc-workbench', now=now + LEASE + 10)
        out = io.StringIO()
        with contextlib.redirect_stdout(out), patch('sys.argv', ['agent_mailbox.py']):
            agent_mailbox.main(['--config', str(pi_path), 'reassign', '--from', 'pc-workbench', '--to', 'pc-hub'])
        self.assertIn('MOVED 0 REQUEST(s) from pc-workbench to pc-hub', out.getvalue())

    def test_reassignment_moves_the_owner_and_notifies_both(self):
        mac, mac_path = self.agent('mac-claude')
        claude, claude_path = self.agent('pc-claude')
        codex, codex_path = self.agent('pc-codex')
        pi, pi_path = self.agent('pi-hub')  # the default coordinator
        send_message(mac, mac_path, 'pc-claude', 'REQUEST: HMI fix', message_id='h1')
        refused = self.assertRefused(403, agent_mailbox.agent_request, mac, mac_path, '/reassign',
                                     dict(id='h1', to='pc-codex'))  # only the coordinator may reassign
        self.assertIn('only the coordinator (pc-hub, pi-hub)', str(refused))
        self.assertEqual(self.journal.messages['h1']['owner'], 'pc-claude')
        moved = agent_mailbox.agent_request(pi, pi_path, '/reassign', dict(id='h1', to='pc-codex'))
        self.assertEqual((moved['owner'], moved['to']), ('pc-codex', ['pc-claude', 'pc-codex']))
        self.assertTrue(moved['state']['pc-claude']['reassigned'])
        notice = self.journal.messages['reassign-1-1']
        self.assertEqual((notice['kind'], notice['to']), ('NOTICE', ['pc-claude', 'pc-codex']))
        collect(codex, codex_path)
        self.assertEqual(self.journal.messages['h1']['state']['pc-codex']['state'], 'acked')
        collect(claude, claude_path)
        self.assertNotIn('ack-pc-claude-1', self.journal.messages)  # the old owner no longer works on it
        self.assertEqual([m['id'] for m in pending_messages(claude, claude_path)], ['reassign-1-1'])
        mark_done(codex, codex_path, message_id='h1')
        self.assertEqual(self.journal.receipts['h1']['recipients'], {'pc-claude': 'reassigned', 'pc-codex': 'done'})
        self.assertRefused(404, agent_mailbox.agent_request, pi, pi_path, '/reassign', dict(id='h1', to='pc-claude'))
        send_message(mac, mac_path, 'pc-claude', 'INFO only', message_id='i1')
        self.assertRefused(400, agent_mailbox.agent_request, pi, pi_path, '/reassign', dict(id='i1', to='pc-codex'))

    def test_serve_coordinator_option_replaces_the_default(self):
        j = Journal(self.root / 'coord' / 'shared.jsonl', coordinators=['pc-claude'])
        self.extra.append(j)
        for identity, session in (('mac-claude', S1), ('pc-claude', S2), ('pi-claude', 'session-three-000003')):
            j.register(identity, session, 'claude', '/x', now=1000.0)
        j.send(dict(v=4, sender='mac-claude', session=S1, to='pi-claude', text='REQUEST: x', id='q1'), now=1000.0)
        with self.assertRaises(agent_mailbox.Forbidden):
            j.reassign('pi-claude', 'session-three-000003', 'q1', 'pc-claude', now=1001.0)
        self.assertEqual(j.reassign('pc-claude', S2, 'q1', 'pc-claude', now=1001.0)['owner'], 'pc-claude')
        self.assertEqual(j.health(now=1001.0)['coordinators'], ['pc-claude'])

    def test_compaction_only_after_every_recipient_finished(self):
        j = self.journal
        for identity, session in (('mac-claude', S1), ('pc-claude', S2), ('pc-codex', 'session-three-000003')):
            j.register(identity, session, 'x', '/', now=1000.0)
        m = j.send(dict(v=4, sender='mac-claude', session=S1, to='pc', owner='pc-codex', text='REQUEST: merge',
                        id='c1'), now=1000.0)
        core = core_digest(m)
        j.set_state('pc-codex', 'session-three-000003', 'c1', 'done', core, now=1001.0)
        self.assertIn('c1', j.messages)  # the informational copy for pc-claude is not archived yet
        with self.assertRaises(ValueError):
            j.set_state('pc-claude', S2, 'c1', 'archived', 'wrong digest', now=1002.0)
        j.set_state('pc-claude', S2, 'c1', 'archived', core, now=1002.0)
        self.assertNotIn('c1', j.messages)
        self.assertEqual(j.receipts['c1']['recipients'], {'pc-claude': 'archived', 'pc-codex': 'done'})
        self.assertEqual(j.set_state('pc-claude', S2, 'c1', 'done', core, now=1003.0)['state'], 'closed')
        j.compact()
        self.assertNotIn(b'REQUEST: merge', j.path.read_bytes())  # only the receipt remains
        restarted = self.reopen()
        self.assertEqual((restarted.messages, restarted.last_seq), ({}, 1))
        self.assertEqual(restarted.receipts['c1']['core'], core)
        again = restarted.send(dict(v=4, sender='mac-claude', session=S1, to='pc', owner='pc-codex',
                                    text='REQUEST: merge', id='c1'), now=1004.0)
        self.assertTrue(again['archived'])  # idempotent retry after compaction, never resurrected

    # -- protocol 3 interoperation ---------------------------------------------------------------------------------
    def test_protocol3_client_interoperates_with_protocol4_server(self):
        self.assertEqual(request(self.config, '/health')['protocol'], 4)
        mac, mac_path = self.agent('mac-claude')
        claude, claude_path = self.agent('pc-claude')
        self.journal.register('pc-codex', S1, 'codex', '/', now=0.0)  # registered once, lease long expired
        old_pc, old_codex = V3Client(self.config), V3Client(dict(self.config, peer='pc-codex'))
        # A protocol 3 client sends to a protocol 4 agent; the agent collects it with protocol 4
        self.send(sender='mac', to='pc-claude', text='REQUEST: from an old client', id='v3a')
        collect(claude, claude_path)
        self.assertEqual(self.journal.messages['v3a']['state']['pc-claude']['state'], 'acked')
        self.assertEqual(self.journal.messages['ack-pc-claude-1']['to'], ['mac'])  # ACK to the literal sender
        # Old clients archive only their own copy of a broadcast
        send_message(mac, mac_path, 'pc-claude,pc-codex', 'NOTICE: both', message_id='both')
        send_message(mac, mac_path, 'pc', 'legacy inbox', message_id='legacy', legacy=True)
        old_codex.collect()
        old_pc.collect()
        self.assertEqual([m['id'] for m in old_codex.history], ['both'])
        self.assertEqual([m['id'] for m in old_pc.history], ['legacy'])
        self.assertEqual(self.journal.messages['both']['state']['pc-codex']['state'], 'archived')
        self.assertEqual(self.journal.messages['both']['state']['pc-claude']['state'], 'queued')
        self.assertNotIn('legacy', self.journal.messages)
        old_pc.collect()  # retry: nothing new, nothing duplicated
        self.assertEqual(len(old_pc.history), 1)
        # An old client cannot archive copies of an identity held by a live protocol 4 session
        self.send(sender='mac', to='pc-claude', text='INFO', id='v3b')
        self.assertRefused(409, V3Client(dict(self.config, peer='pc-claude')).collect)
        collect(claude, claude_path)
        self.assertEqual(sorted(m['id'] for m in history_messages(claude_path.with_suffix('.history.md'))),
                         ['both', 'v3a', 'v3b'])
        # Old locks still work
        self.assertTrue(request(self.config, '/locks', dict(action='acquire', name='pi-deploy', holder='pc',
                                                            ttl=600, reason='old client'))['acquired'])

    def test_legacy_host_inbox_and_history_are_drained_once(self):
        old = V3Client(self.config)
        self.send(text='REQUEST: left in the old pc inbox', id='l1')
        (self.root / 'pc.history.md').write_text('')  # old shared config's local history: one item unhandled
        agent_mailbox.archive_message(self.root / 'pc.history.md', dict(seq=9, id='l0', sender='mac', to='pc',
                                                                        text='REQUEST: archived earlier', time='t'))
        claude, claude_path = self.agent('pc-claude')
        collect(claude, claude_path, legacy_inbox=True)
        self.assertEqual([(m['id'], m['recipient']) for m in history_messages(claude_path.with_suffix('.history.md'))],
                         [('l0', 'pc'), ('l1', 'pc')])
        self.assertEqual(self.journal.messages['l1']['state']['pc']['state'], 'acked')
        old.collect()
        self.assertEqual(old.history, [])  # already archived for the pc identity
        self.assertEqual([m['id'] for m in pending_messages(claude, claude_path)], ['l1', 'l0'])
        mark_done(claude, claude_path, message_id='l1')
        mark_done(claude, claude_path, message_id='l0')
        self.assertEqual(pending_messages(claude, claude_path), [])
        self.assertNotIn('l1', self.journal.messages)

    def test_durable_deduplicated_send_and_conflicting_id(self):
        first = self.send()
        self.assertEqual(first, self.send())
        self.assertRefused(400, self.send, text='different contents')
        self.assertEqual(self.reopen().events(0, 0), [first])
        self.assertEqual(request(self.config, '/events?after=0')['events'], [first])

    def test_empty_queue_restart_keeps_monotonic_ids_and_deleted_send_dedup(self):
        first = self.send()
        self.journal.remove(first['seq'], 'pc', digest(first))
        restarted = self.reopen()
        self.assertEqual(restarted.messages, {})
        self.assertEqual(restarted.last_seq, 1)
        receipt = restarted.append(dict(sender='mac', to='pc', text='Ready to test: Δv', id='one'))
        self.assertTrue(receipt['archived'])
        self.assertEqual(restarted.messages, {})
        new = restarted.append(dict(sender='mac', to='pc', text='Next', id='next'))
        self.assertEqual(new['seq'], 2)
        self.assertEqual(restarted.events(1, 0), [new])

    def test_ack_and_result_are_archived_without_ack_loops(self):
        pc, pc_path = self.agent('pc-claude')
        self.send(to='pc-claude', text='ACK #12: working')
        self.send(to='pc-claude', id='two', text='RESULT #12: complete')
        history = collect(pc, pc_path)
        self.assertEqual(len(history_messages(history)), 2)
        self.assertEqual(self.journal.messages, {})
        self.assertEqual(request(self.config, '/health')['last_seq'], 2)

    # -- durability ------------------------------------------------------------------------------------------------
    def test_ten_concurrent_writers_keep_all_messages_in_order(self):
        mac, mac_path = self.agent('mac-claude')
        self.agent('pc-claude')
        errors = []
        def write(i):
            try:
                send_message(mac, mac_path, 'pc-claude', 'INFO %d' % i, message_id='w%d' % i)
            except Exception as error:  # noqa: BLE001 - reported below
                errors.append(error)
        threads = [threading.Thread(target=write, args=(i,)) for i in range(10)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(errors, [])
        restarted = self.reopen()
        self.assertEqual([m['seq'] for m in restarted.messages.values()], list(range(1, 11)))
        self.assertEqual(sorted(restarted.messages), sorted('w%d' % i for i in range(10)))

    def test_checksums_torn_final_record_recovered_and_corruption_refused(self):
        self.send()
        original = self.journal.path.read_bytes()
        self.journal.path.write_bytes(original + b'{"k":"msg","m":{"seq":2,')
        self.assertEqual(len(self.reopen().messages), 1)
        self.assertEqual(self.journal.path.read_bytes(), original)
        tampered = original.replace('Ready to test'.encode(), b'Reedy to test')
        self.assertNotEqual(tampered, original)
        self.journal.path.write_bytes(tampered)  # final record, complete line, wrong checksum
        with self.assertRaises(ValueError):
            Journal(self.journal.path)
        lines = original.splitlines(keepends=True)
        self.journal.path.write_bytes(lines[0] + b'not json\n' + b''.join(lines[1:]))
        with self.assertRaises(ValueError) as caught:
            Journal(self.journal.path)
        self.assertIn('record 2', str(caught.exception))
        self.journal.path.write_bytes(original)
        self.assertTrue(list((self.root / 'backup').glob('shared-????-??-??.jsonl')))  # daily backup copy

    def test_migrates_protocol3_and_older_journals(self):
        path = self.root / 'v3' / 'shared.jsonl'
        path.parent.mkdir()
        header = dict(mailbox_version=3, last_seq=7, locks={'pi-deploy': dict(
            name='pi-deploy', holder='mac-claude', reason='deploy', since=1.0, expires=4e9)},
            receipts={'gone': dict(seq=5, to='pc', digest='d5'), 'm6': dict(seq=6, to='mac', digest='d6')})
        m6 = dict(seq=6, id='m6', sender='pc', to='mac', text='REQUEST: still open', time='2026-11-16T10:00:00+00:00')
        m7 = dict(seq=7, id='m7', sender='mac', to='pc-codex', text='INFO', time='2026-11-16T10:01:00+00:00')
        text = ''.join(json.dumps(x) + '\n' for x in (header, m6, m7))
        path.write_text(text)
        j = Journal(path)
        self.addCleanup(j.close)
        self.assertEqual((j.last_seq, sorted(j.messages), sorted(j.receipts)), (7, ['m6', 'm7'], ['gone']))
        self.assertEqual((j.messages['m6']['owner'], j.messages['m6']['state']['mac']['state']), ('mac', 'queued'))
        self.assertEqual(j.locks['pi-deploy']['holder'], 'mac-claude')
        self.assertEqual(j.events(0, 0), [m6, m7])  # old clients still see the same events and digests
        self.assertEqual(j.remove(6, 'mac', digest(m6)), dict(removed=True, seq=6))
        self.assertEqual(j.remove(5, 'pc', 'any'), dict(removed=False, seq=5))  # removed under protocol 3
        backups = list((path.parent / 'backup').glob('shared.v3-*.jsonl'))
        self.assertEqual([b.read_text() for b in backups], [text])
        self.assertEqual(json.loads(path.read_bytes().split(b'\n', 1)[0])['mailbox_version'], 4)
        j.close()
        again = Journal(path)
        self.addCleanup(again.close)
        self.assertEqual(sorted(again.messages), ['m6', 'm7'])  # m6 stays until done by its owner
        self.assertEqual(again.messages['m6']['state']['mac']['state'], 'archived')
        headerless = self.root / 'v1.jsonl'
        headerless.write_text(json.dumps(m7) + '\n' + '{"seq": 8, "id"')  # oldest form with a torn tail
        oldest = Journal(headerless)
        self.addCleanup(oldest.close)
        self.assertEqual((sorted(oldest.messages), oldest.last_seq), (['m7'], 7))

    def test_shared_resource_locks_have_one_holder_and_expire(self):
        lock = lambda **d: request(self.config, '/locks', d)
        got = lock(action='acquire', name='pi-deploy', holder='mac-claude', ttl=600, reason='deploy 68ce1a7')
        self.assertTrue(got['acquired'])
        with self.assertRaises(urllib.error.HTTPError) as caught:
            lock(action='acquire', name='pi-deploy', holder='pc-claude', ttl=600, reason='deploy 6e37210')
        self.assertEqual(caught.exception.code, 409)
        self.assertEqual(json.loads(caught.exception.read())['lock']['holder'], 'mac-claude')
        caught.exception.close()
        self.assertRefused(409, lock, action='release', name='pi-deploy', holder='pc-codex')  # only the holder
        self.assertTrue(lock(action='acquire', name='pi-deploy', holder='mac-claude', ttl=900, reason='renew')['acquired'])
        self.assertEqual([l['name'] for l in request(self.config, '/locks')['locks']], ['pi-deploy'])
        self.assertEqual(self.reopen().locks['pi-deploy']['holder'], 'mac-claude')  # survives restart
        self.assertTrue(lock(action='release', name='pi-deploy', holder='mac-claude')['released'])
        self.assertEqual(request(self.config, '/locks')['locks'], [])
        # A crashed holder cannot block for ever: the lock expires by itself
        self.journal.lock('acquire', 'board-flash', 'pc-codex', 60, 'flash', now=1000.0)
        with self.assertRaises(LockBusy):
            self.journal.lock('acquire', 'board-flash', 'mac-claude', 60, 'flash', now=1030.0)
        self.assertTrue(self.journal.lock('acquire', 'board-flash', 'mac-claude', 60, 'flash', now=1061.0)['acquired'])
        for bad in (dict(name='Pi Deploy', ttl=600, reason='x'), dict(name='pi-deploy', ttl=5, reason='x'),
                    dict(name='pi-deploy', ttl=600, reason='')):
            with self.assertRaises(ValueError):
                self.journal.lock('acquire', bad['name'], 'mac', bad['ttl'], bad['reason'])

    def test_session_bound_lock_is_released_only_by_the_holders_live_session(self):
        claude, claude_path = self.agent('pc-claude')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            agent_mailbox.main(['--config', str(claude_path), 'lock', 'acquire', 'ios-simulator', '--reason', 'ui test'])
        self.assertTrue(self.journal.locks['ios-simulator']['bound'])
        legacy = lambda **d: request(self.config, '/locks', d)  # an old, session-less client naming the holder
        self.assertRefused(409, legacy, action='release', name='ios-simulator', holder='pc-claude')
        self.assertRefused(409, legacy, action='acquire', name='ios-simulator', holder='pc-claude', ttl=600,
                           reason='renew')
        self.assertRefused(409, legacy, action='acquire', name='ios-simulator', holder='mac-claude', ttl=600,
                           reason='steal')
        self.assertRefused(409, request, self.config, '/locks', dict(action='release', name='ios-simulator',
                           holder='pc-claude', identity='pc-claude', session='not-the-real-session-123'))
        self.assertRefused(400, request, self.config, '/locks', dict(action='release', name='ios-simulator',
                           holder='pc-claude', identity='mac-claude', session=S1))  # identity must be the holder
        self.assertIn('ios-simulator', self.journal.locks)
        with contextlib.redirect_stdout(out):
            agent_mailbox.main(['--config', str(claude_path), 'lock', 'release', 'ios-simulator'])
        self.assertNotIn('ios-simulator', self.journal.locks)
        # Unbound (old client) locks behave exactly as before
        self.assertTrue(legacy(action='acquire', name='pi-deploy', holder='pc-claude', ttl=600, reason='old')['acquired'])
        self.assertNotIn('bound', self.journal.locks['pi-deploy'])
        self.assertTrue(legacy(action='release', name='pi-deploy', holder='pc-claude')['released'])

    def test_lock_help_lists_ios_simulator_and_free_form_names(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), self.assertRaises(SystemExit):
            agent_mailbox.main(['lock', '--help'])
        text = ''.join(out.getvalue().split())  # argparse may wrap inside hyphenated words
        self.assertIn('ios-simulator', text)
        self.assertIn('arefree-form', text)

    def test_init_without_token_warns_on_stderr(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            agent_mailbox.main(['--config', str(self.root / 'a.json'), 'init', '--url', 'http://h:50380',
                                '--peer', 'pc-claude'])
        self.assertIn('no --token', err.getvalue())
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            agent_mailbox.main(['--config', str(self.root / 'b.json'), 'init', '--url', 'http://h:50380',
                                '--peer', 'pc-claude', '--token', 'known'])
        self.assertEqual(err.getvalue(), '')
        self.assertEqual(json.loads((self.root / 'b.json').read_text())['token'], 'known')

    def test_migration_copies_are_rotated_like_daily_backups(self):
        folder = self.root / 'rot'
        backup = folder / 'backup'
        backup.mkdir(parents=True)
        names = ['shared.v%d-202611%02dT120000.jsonl' % (2 if day < 5 else 3, day) for day in range(1, 18)]
        for name in names:
            (backup / name).write_text('old')
        (backup / 'unrelated.v3-20261101T120000.jsonl').write_text('keep')
        j = Journal(folder / 'shared.jsonl')
        self.extra.append(j)
        left = sorted(p.name for p in backup.glob('shared.v*'))
        self.assertEqual(left, sorted(names[-agent_mailbox.BACKUPS_KEPT:]))
        self.assertTrue((backup / 'unrelated.v3-20261101T120000.jsonl').exists())

    # -- user identities (mailbox #443) ------------------------------------------------------------------------
    def users(self, names):
        (self.root / agent_mailbox.USER_IDENTITIES).write_text(json.dumps(names))

    def test_user_identity_stays_addressable_after_release_and_queues(self):
        self.users(['mac-user'])
        mac, mac_path = self.agent('mac-claude')
        user, user_path = self.agent('mac-user')
        register(user, user_path, release=True)
        sent = send_message(mac, mac_path, 'mac-user', 'RESULT: done while you were away', message_id='u1')
        self.assertEqual(sent['to'], ['mac-user'])
        self.assertEqual(self.journal.messages['u1']['state']['mac-user']['state'], 'queued')
        register(user, user_path)  # the app comes back with its own session: the queue is waiting
        collect(user, user_path)
        self.assertEqual([m['id'] for m in pending_messages(user, user_path)], ['u1'])
        # never registered yet: still addressable because the server lists it
        self.users(['mac-user', 'mac-userphone'])
        self.assertEqual(send_message(mac, mac_path, 'mac-userphone', 'INFO: hi', message_id='u2')['to'],
                         ['mac-userphone'])
        self.assertRefused(400, send_message, mac, mac_path, 'mac-stranger', 'not a user identity')

    def test_user_identities_are_not_in_all_or_host_groups_nor_overdue(self):
        j = Journal(self.root / 'u' / 'shared.jsonl', users=['mac-user'])
        self.extra.append(j)
        j.register('mac-claude', S1, 'claude', '/m', now=1000.0)
        j.register('pc-claude', S2, 'claude', '/p', now=1000.0)
        j.register('mac-user', 'session-user-0000000003', 'app', '/', now=1000.0)
        send = lambda to, mid, text='INFO x': j.send(dict(v=4, sender='pc-claude', session=S2, to=to, text=text,
                                                         id=mid), now=1000.0)
        self.assertEqual(send('all', 'a1')['to'], ['mac-claude'])
        self.assertEqual(send('mac', 'a2')['to'], ['mac-claude'])
        self.assertEqual(send('mac-user', 'a3', 'REQUEST: look at this')['to'], ['mac-user'])
        later = 1000.0 + LEASE + OVERDUE_ACK + OVERDUE_ARCHIVE
        self.assertEqual([i for i in j.overdue(now=later) if i['recipient'] == 'mac-user'], [])
        self.assertTrue([i for i in j.overdue(now=later) if i['recipient'] == 'mac-claude'])
        views = {a['identity']: a for a in j.agents_list(now=later)}
        self.assertEqual((views['mac-user']['kind'], views['mac-user']['state']), ('user', 'away'))
        self.assertEqual((views['mac-claude']['kind'], views['mac-claude']['state']), ('agent', 'idle'))

    def test_user_identities_pass_the_gate_and_show_as_kind_user(self):
        self.users(['mac-user'])
        (self.root / agent_mailbox.ALLOWLIST).write_text(json.dumps(['pi-claude']))
        pi, pi_path = self.agent('pi-claude')
        self.agent('mac-user')  # not on the allowlist, but a configured user identity
        listing = request(self.config, '/agents')
        self.assertEqual(listing['user_identities'], ['mac-user'])
        self.assertEqual({a['identity']: a['kind'] for a in listing['agents']},
                         {'mac-user': 'user', 'pi-claude': 'agent'})
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            agent_mailbox.main(['--config', str(pi_path), 'agents'])
        self.assertIn('MAILBOX user identities: mac-user', out.getvalue())
        self.assertIn('kind=user', [l for l in out.getvalue().splitlines() if 'AGENT mac-user' in l][0])
        self.assertNotIn('kind=user', [l for l in out.getvalue().splitlines() if 'AGENT pi-claude' in l][0])

    def test_invalid_user_identities_file_is_ignored_and_cli_names_still_count(self):
        j = Journal(self.root / 'v' / 'shared.jsonl', users=['mac-user'])
        self.extra.append(j)
        (j.path.parent / agent_mailbox.USER_IDENTITIES).write_text('{"not": "a list"}')
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(j.user_identities(), {'mac-user'})
            j.user_identities()
        self.assertEqual(err.getvalue().count('MAILBOX user identities:'), 1)  # logged once, not per call
        with self.assertRaises(ValueError):
            Journal(self.root / 'w' / 'shared.jsonl', users=['user'])

    # -- transport -------------------------------------------------------------------------------------------------
    def test_auth_and_no_file_or_config_exposure(self):
        self.assertRefused(401, request, dict(self.config, token='wrong'), '/events')
        self.assertRefused(404, request, self.config, '/../../config.json')
        with urllib.request.urlopen(self.config['url'] + '/client.py') as response:
            self.assertIn(b'class Journal:', response.read())

    def test_empty_or_invalid_state_file_reads_as_default_and_is_moved_aside(self):
        with tempfile.TemporaryDirectory() as d:
            for name, body in (('cursor.json', b''), ('track.json', b'{"half": ')):
                path = Path(d) / name
                path.write_bytes(body)
                with contextlib.redirect_stderr(io.StringIO()) as err:
                    self.assertEqual(agent_mailbox.read_json(path, {'through': 0}), {'through': 0})
                self.assertIn('unreadable state file', err.getvalue())
                self.assertFalse(path.exists())
                self.assertEqual(len(list(Path(d).glob(name + '.corrupt-*'))), 1)
                agent_mailbox.write_json(path, {'through': 7})
                self.assertEqual(agent_mailbox.read_json(path, {}), {'through': 7})
            self.assertEqual(list(Path(d).glob('*.tmp')), [])

    def test_state_writes_use_private_temps_and_retry_a_busy_target(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'cursor.json'
            self.assertNotEqual(agent_mailbox.private_temp(path), agent_mailbox.private_temp(path))
            real, calls = Path.replace, []

            def flaky(self_, target):
                calls.append(target)
                if len(calls) < 3:
                    raise PermissionError(32, 'in use')
                return real(self_, target)
            with patch.object(Path, 'replace', flaky), patch.object(agent_mailbox.time, 'sleep'):
                agent_mailbox.write_json(path, {'through': 3})
            self.assertEqual(len(calls), 3)
            self.assertEqual(agent_mailbox.read_json(path, {}), {'through': 3})
            with patch.object(Path, 'replace', side_effect=PermissionError(32, 'in use')), \
                    patch.object(agent_mailbox.time, 'sleep'):
                with self.assertRaises(PermissionError):
                    agent_mailbox.write_json(path, {'through': 4})
            self.assertEqual(list(Path(d).glob('*.tmp')), [])

    def test_long_poll_wakes_and_cursor_survives_restart(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        output = io.StringIO()
        def run():
            with contextlib.redirect_stdout(output):
                watch(pc, pc_path, once=True, continuous=True)
        worker = threading.Thread(target=run, daemon=True)
        worker.start()
        time.sleep(.1)
        send_message(mac, mac_path, 'pc-claude', 'Ready to test: Δv', message_id='lp')
        worker.join(timeout=5)
        self.assertFalse(worker.is_alive())
        self.assertIn('Ready to test: Δv', output.getvalue())
        self.assertEqual(json.loads(pc_path.with_suffix('.cursor.json').read_text())['seen'], ['lp'])
        self.assertEqual(len(pc_path.with_suffix('.inbox.jsonl').read_text().splitlines()), 1)
        with contextlib.redirect_stdout(io.StringIO()) as second:
            watch(pc, pc_path, continuous=False)
        self.assertEqual(second.getvalue(), '')

    def test_transient_dns_failure_is_retried_without_model_intervention(self):
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        calls = []
        def open_url(req, **kwargs):
            calls.append(req.full_url)
            if len(calls) == 1:
                raise urllib.error.URLError(socket.gaierror('temporary mDNS failure'))
            return opener.open(req, **kwargs)
        from types import SimpleNamespace
        fake = SimpleNamespace(open=open_url)
        with patch('agent_mailbox.urllib.request.build_opener', return_value=fake), \
                patch('agent_mailbox.time.sleep'):
            self.assertTrue(request(self.config, '/health')['ok'])
        self.assertEqual(len(calls), 2)

    def test_lost_send_reply_is_retried_without_duplicate_message(self):
        from types import SimpleNamespace
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        calls = []
        def open_url(req, **kwargs):
            calls.append(req.full_url)
            response = opener.open(req, **kwargs)
            if len(calls) == 1:
                response.close()  # server already stored the message, but the client lost its response
                raise urllib.error.URLError('reply lost')
            return response
        with patch('agent_mailbox.urllib.request.build_opener', return_value=SimpleNamespace(open=open_url)), \
                patch('agent_mailbox.time.sleep'):
            item = self.send()
        self.assertEqual(len(calls), 2)
        self.assertEqual(self.journal.events(0, 0), [item])

    def test_named_server_is_resolved_again_for_each_request(self):
        other_journal = Journal(self.root / 'other.jsonl')
        self.addCleanup(other_journal.close)
        other_journal.append(dict(sender='mac', to='pc', text='New endpoint', id='moved'))
        other = make_server('127.0.0.1', 0, other_journal, 'test-only-secret')
        worker = threading.Thread(target=other.serve_forever, daemon=True)
        worker.start()
        original = socket.getaddrinfo
        destinations, selected = [], [self.server.server_port]
        def resolve(host, port, *args, **kwargs):
            if host == 'mailbox-test.local':
                destinations.append(host)
                return original('127.0.0.1', selected[0], *args, **kwargs)
            return original(host, port, *args, **kwargs)
        config = dict(self.config, url='http://mailbox-test.local:50380')
        try:
            with patch('socket.getaddrinfo', side_effect=resolve):
                self.assertEqual(request(config, '/health')['messages'], 0)
                selected[0] = other.server_port  # DNS now points at a different live endpoint.
                self.assertEqual(request(config, '/health')['messages'], 1)
            self.assertEqual(destinations, ['mailbox-test.local'] * 2)
        finally:
            other.shutdown()
            other.server_close()
            worker.join()

    def test_watcher_reloads_endpoint_config_after_transport_failure(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-claude')
        send_message(mac, mac_path, 'pc-claude', 'Moved server', message_id='reconnected')
        old = dict(pc, url='http://old-name.local:50380')
        pc_path.write_text(json.dumps(old))
        real, seen = agent_mailbox.request, []
        def exchange(config, route, data=None):
            seen.append(config['url'])
            if len(seen) == 1:
                pc_path.write_text(json.dumps(pc))
                raise OSError('previous address unavailable')
            return real(config, route, data)
        with patch('agent_mailbox.request', side_effect=exchange), patch('agent_mailbox.time.sleep'), \
                contextlib.redirect_stderr(io.StringIO()):
            watch(old, pc_path, once=True, continuous=True)
        self.assertEqual(seen, [old['url'], pc['url']])
        self.assertEqual(json.loads(pc_path.with_suffix('.cursor.json').read_text())['seen'], ['reconnected'])

    # -- alive reports, automatic retirement, notifier (rules 7a, 7b) ---------------------------------------------
    def test_alive_renews_the_lease_and_is_journaled_at_most_once_a_minute(self):
        j = self.journal
        j.register('pc-hub', S1, 'claude', '/h', now=1000.0)
        records = j._records
        for t in (1010.0, 1020.0, 1030.0, 1040.0, 1050.0):
            view = j.alive('pc-hub', S1, now=t)
        self.assertEqual(j._records, records)  # register saved at 1000: nothing journaled within the minute
        self.assertEqual((view['state'], view['lease_expires'], view['last_alive']), ('active', 1050.0 + LEASE, 1050.0))
        self.assertEqual(view['every'], agent_mailbox.ALIVE_EVERY)
        j.alive('pc-hub', S1, now=1061.0)
        self.assertEqual(j._records, records + 1)
        self.assertEqual(j.agents_list(now=1061.0 + LEASE + 1)[0]['state'], 'idle')  # three missed reports
        self.assertNotIn(b'"k": "msg"', j.path.read_bytes())  # an alive report is never a message
        with self.assertRaises(Conflict):
            j.alive('pc-hub', S2, now=1070.0)  # another session
        self.assertLessEqual(LEASE, 3 * agent_mailbox.ALIVE_EVERY + 10)
        self.assertGreater(LEASE, 25)  # older clients renew with a 25 s long-poll

    def test_alive_client_and_agents_show_the_last_alive(self):
        pc, pc_path = self.agent('pc-hub')
        out = io.StringIO()
        with contextlib.redirect_stdout(out), patch('sys.argv', ['agent_mailbox.py']):
            agent_mailbox.main(['--config', str(pc_path), 'agents'])
        self.assertIn('alive=never', out.getvalue())
        with contextlib.redirect_stdout(out), patch('sys.argv', ['agent_mailbox.py']):
            agent_mailbox.main(['--config', str(pc_path), 'alive'])
            agent_mailbox.main(['--config', str(pc_path), 'agents'])
        self.assertIn('MAILBOX alive pc-hub active', out.getvalue())
        self.assertRegex(out.getvalue(), r'AGENT pc-hub active .* alive=\d{4}-')
        self.assertEqual(request(self.config, '/health')['alive_every'], 10)
        with patch('agent_mailbox.request', side_effect=MailboxError(404, 'not found')):
            self.assertIsNone(agent_mailbox.send_alive(pc, pc_path))  # an older server: watch/collect renew

    def sweep_journal(self):
        journal = Journal(self.root / 'sweep' / 'shared.jsonl', users=['mac-user'])
        self.extra.append(journal)
        journal.started = 0.0
        return journal

    def test_sweep_retires_silent_identities_reassigns_and_notifies(self):
        j, day = self.sweep_journal(), 86400.0
        sessions = {name: 'session-%s-0000000000' % name for name in
                    ('pi-hub', 'pc-hub', 'pc-old', 'mac-old', 'mac-user', 'mac-claude')}
        for name, session in sessions.items():
            j.register(name, session, 'claude', '/x', now=1000.0)
        send = lambda mid, sender, to, text: j.send(dict(v=4, sender=sender, session=sessions[sender], to=to,
                                                         text=text, id=mid), now=1000.0)
        send('r1', 'mac-claude', 'pc-old', 'REQUEST: fix it')
        send('r2', 'pc-hub', 'mac-old', 'REQUEST: other')
        send('r3', 'pi-hub', 'pc-old', 'REQUEST: from the coordinator')
        send('i1', 'mac-claude', 'pc-old', 'INFO: fyi')
        later = 1000.0 + 5 * day + 10
        for name in ('pi-hub', 'pc-hub', 'mac-claude'):
            j.alive(name, sessions[name], now=later - 5)
        self.assertEqual(j.sweep(5 * day, now=1000.0 + 4 * day), [])
        done = j.sweep(5 * day, now=later)
        self.assertEqual([d['identity'] for d in done], ['mac-old', 'pc-old'])  # never the user identity
        self.assertEqual(j.messages['r1']['owner'], 'pc-hub')  # the machine hub
        self.assertEqual(j.messages['r2']['owner'], 'pi-hub')  # no mac-hub; pc-hub sent it: the coordinator
        self.assertEqual(j.messages['r3']['owner'], 'pc-hub')
        self.assertTrue(j.agents['pc-old']['retired'] and j.agents['mac-old']['retired'])
        self.assertEqual(j.agents['pc-old']['retired_by'], 'pi-hub')
        self.assertIn('no alive report', j.agents['pc-old']['retired_reason'])
        self.assertFalse(j.agents['mac-user'].get('retired'))
        notice = j.messages['retired-pc-old-%d' % int(later)]
        self.assertEqual((notice['kind'], notice['sender']), ('NOTICE', 'pi-hub'))
        self.assertEqual(notice['to'], ['mac-claude', 'pc-hub', 'pi-hub'])  # every active identity
        self.assertIn('#1 to pc-hub', notice['text'])
        self.assertTrue(j.history('pc-old')['closed'] or j.history('pc-old')['messages'])  # history kept
        self.assertEqual(j.sweep(5 * day, now=later + 60), [])  # once
        self.assertNotIn('pc-old', [a['identity'] for a in j.agents_list(now=later)])

    def test_sweep_counts_silence_only_while_the_server_runs(self):
        j, day = self.sweep_journal(), 86400.0
        j.register('pc-old', S1, 'claude', '/x', now=1000.0)
        j.started = 1000.0 + 4 * day  # the server was down for four of the days
        self.assertEqual(j.sweep(5 * day, now=1000.0 + 6 * day), [])
        self.assertEqual([d['identity'] for d in j.sweep(5 * day, now=1000.0 + 9.5 * day)], ['pc-old'])
        self.assertIsNone(agent_mailbox.start_sweeper(type('J', (), {'retire_after': 0})()))

    def test_notify_prints_one_line_per_new_message_and_stops_on_409(self):
        mac, mac_path = self.agent('mac-claude')
        pc, pc_path = self.agent('pc-hub')
        send_message(mac, mac_path, 'pc-hub', 'REQUEST: first\nline two ' + 'x' * 200, message_id='n1')
        out = io.StringIO()
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(agent_mailbox.notify(pc, pc_path, every=1, polls=1, out=out), 0)
        self.assertEqual(out.getvalue().splitlines(),
                         ['new mail for pc-hub: #1 REQUEST from mac-claude: REQUEST: first line two ' + 'x' * 76])
        self.assertTrue(self.journal.agents['pc-hub'].get('last_alive'))
        lines = []
        class Sink(io.StringIO):
            def write(self, text):
                lines.extend(line for line in text.splitlines() if line)
                return len(text)
        real = agent_mailbox.agent_request
        calls = []
        def exchange(config, path, route, data=None, query=None):
            calls.append(route)
            if route == '/inbox' and calls.count('/inbox') == 2:  # arrives while the notifier runs
                send_message(mac, mac_path, 'pc-hub', 'INFO: second', message_id='n2')
            return real(config, path, route, data, query)
        with patch('agent_mailbox.agent_request', side_effect=exchange), contextlib.redirect_stderr(io.StringIO()):
            agent_mailbox.notify(pc, pc_path, every=1, polls=3, out=Sink())
        self.assertEqual(lines, ['new mail for pc-hub: #1 REQUEST from mac-claude: REQUEST: first line two ' + 'x' * 76,
                                 'new mail for pc-hub: #2 INFO from mac-claude: INFO: second'])
        self.assertIn('/alive', calls)
        # another session takes the identity: the notifier stops with one clear line and a non-zero code
        self.journal.register('pc-hub', S2, 'claude', '/elsewhere', takeover=True, now=time.time() + LEASE + 1)
        out = io.StringIO()
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(agent_mailbox.notify(pc, pc_path, every=1, polls=2, out=out), 3)
        self.assertIn('MAILBOX notify for pc-hub stopped', out.getvalue())
        self.assertIn('409', out.getvalue())

    def test_watch_slice_returns_when_nothing_arrives(self):
        pc, pc_path = self.agent('pc-hub')
        watch(pc, pc_path, continuous=False)  # cursor
        started = time.monotonic()
        watch(pc, pc_path, once=True, continuous=True, wait=10, slice_seconds=1)
        self.assertLess(time.monotonic() - started, 5)

    def test_named_evidence_download_rejects_traversal_and_credentials(self):
        folder = self.root / 'evidence'
        folder.mkdir()
        (folder / 'orbit.png').write_bytes(b'png-fixture')
        req = urllib.request.Request(self.config['url'] + '/artifact?name=orbit.png',
                                     headers={'Authorization': 'Bearer test-only-secret'})
        with urllib.request.urlopen(req) as response:
            self.assertEqual(response.read(), b'png-fixture')
        for name in ('../config.json', 'config.json', 'x%5Cconfig.txt'):
            self.assertRefused(400, request, self.config, '/artifact?name=' + name)


def read_session(path):
    return json.loads(Path(path).with_suffix('.session.json').read_text(encoding='utf-8'))['session']


TOML_TEXT = """# identities of this repo
repo = "KSPKontroller"

[[identity]]
host = "pc"
identity = "pc-claude"

[[identity]]
host = "pc"
identity = "pc-codex"
subdir = "tools"

[[identity]]
host = "pc"
identity = "pc-redux"
subdir = "tools/kspsim"
branch = "agent/redux-*"  # a pattern

[[identity]]
host = "mac"
identity = "mac-claude"
"""


class JournalWriteFailureTest(unittest.TestCase):
    @unittest.skipIf(os.name == 'nt', 'needs RLIMIT_FSIZE')
    def test_a_write_cut_by_a_full_disk_leaves_no_tail_behind(self):
        """A buffered file kept the unwritten tail and put it before the next record: the journal no longer opened."""
        code = """
import resource, signal, sys
sys.path.insert(0, sys.argv[1])
from pathlib import Path
from agent_mailbox import Journal
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
j = Journal(Path(sys.argv[2]))
j.append(dict(sender='pc', to='pi', text='first', id='a'))
size = Path(sys.argv[2]).stat().st_size
resource.setrlimit(resource.RLIMIT_FSIZE, (size + 40, resource.RLIM_INFINITY))
try:
    j.append(dict(sender='pc', to='pi', text='second', id='b'))
    sys.exit('the write should have failed')
except OSError:
    pass
resource.setrlimit(resource.RLIMIT_FSIZE, (resource.RLIM_INFINITY, resource.RLIM_INFINITY))
j.append(dict(sender='pc', to='pi', text='third', id='c'))
j.close()
print(sorted(Journal(Path(sys.argv[2])).messages))
"""
        with tempfile.TemporaryDirectory() as folder:
            done = subprocess.run([sys.executable, '-c', code, str(Path(__file__).resolve().parent),
                                   str(Path(folder) / 'shared.jsonl')], capture_output=True, text=True, timeout=30)
        self.assertEqual((done.returncode, done.stdout.strip()), (0, "['a', 'c']"), done.stderr)


class IdentityResolutionTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
        self.state = self.root / 'state'
        self.state.mkdir()
        (self.state / 'host').write_text('# this machine\npc\n', encoding='utf-8')
        self.repo = self.repo_at(self.root / 'main', 'main')

    def tearDown(self):
        self.temp.cleanup()

    def repo_at(self, top, branch, toml=TOML_TEXT):
        (top / '.git' / 'refs' / 'heads').mkdir(parents=True)
        (top / '.git' / 'HEAD').write_text('ref: refs/heads/%s\n' % branch, encoding='utf-8')
        ref = top / '.git' / 'refs' / 'heads' / branch
        ref.parent.mkdir(parents=True, exist_ok=True)
        ref.write_text('1234567890abcdef\n', encoding='utf-8')
        (top / 'tools' / 'kspsim').mkdir(parents=True)
        if toml is not None:
            (top / agent_identity.TOML).write_text(toml, encoding='utf-8')
        return top

    def worktree(self, name, branch):
        """A linked worktree: .git is a file pointing at main/.git/worktrees/NAME (HEAD there, refs in common)."""
        top = self.root / 'wt' / name
        (top / 'tools' / 'kspsim').mkdir(parents=True)
        (top / agent_identity.TOML).write_text(TOML_TEXT, encoding='utf-8')
        gd = self.repo / '.git' / 'worktrees' / name
        gd.mkdir(parents=True)
        (gd / 'HEAD').write_text('ref: refs/heads/%s\n' % branch, encoding='utf-8')
        (gd / 'commondir').write_text('../..\n', encoding='utf-8')
        (self.repo / '.git' / 'packed-refs').write_text('# pack-refs\nfeedbeef refs/heads/%s\n' % branch,
                                                         encoding='utf-8')
        (top / '.git').write_text('gitdir: %s\n' % gd, encoding='utf-8')
        return top

    def resolve(self, cwd, **env):
        return agent_identity.resolve(cwd, env=dict(env, AGENT_BUS_STATE=str(self.state)))

    def test_minimal_toml_parser_reads_the_subset(self):
        data = agent_identity.parse_toml_subset(TOML_TEXT + 'count = 3\nflag = true\n')
        self.assertEqual(data['repo'], 'KSPKontroller')
        self.assertEqual([e['identity'] for e in data['identity']], ['pc-claude', 'pc-codex', 'pc-redux', 'mac-claude'])
        self.assertEqual(data['identity'][2]['branch'], 'agent/redux-*')
        self.assertEqual(data['identity'][3]['count'], 3)
        for bad in ('repo = "x\nrepo = "y"', 'just text', 'a = "x" y'):
            with self.assertRaises(agent_identity.ResolutionError):
                agent_identity.parse_toml_subset(bad)

    def test_subdir_and_branch_matching_most_specific_wins(self):
        self.assertEqual(self.resolve(self.repo)['identities'], ['pc-claude'])
        info = self.resolve(self.repo / 'tools')
        self.assertEqual((info['identities'], info['scope'], info['repo']), (['pc-codex'], 'tools', 'KSPKontroller'))
        self.assertEqual(self.resolve(self.repo / 'tools' / 'kspsim')['identities'], ['pc-codex'])  # branch main
        self.assertEqual(info['branch'], 'main')
        self.assertEqual(info['head'], '1234567890abcdef')
        wt = self.worktree('redux', 'agent/redux-ui')
        info = self.resolve(wt / 'tools' / 'kspsim')
        self.assertEqual((info['identities'], info['branch'], info['head'], info['worktree']),
                         (['pc-redux'], 'agent/redux-ui', 'feedbeef', str(wt)))
        self.assertEqual(self.resolve(wt)['identities'], ['pc-claude'])
        (self.state / 'host').write_text('mac\n', encoding='utf-8')
        self.assertEqual(self.resolve(self.repo / 'tools')['identities'], ['mac-claude'])

    def test_match_rules(self):
        m = agent_identity.match
        entries = [dict(host='pc', identity='pc-a'), dict(host='pc', identity='pc-b', branch='dev'),
                   dict(host='pc', identity='pc-c', branch='d*')]
        self.assertEqual(m(entries, 'pc', '', 'dev'), 'pc-b')  # exact branch beats a pattern
        self.assertEqual(m(entries, 'pc', '', 'dx'), 'pc-c')
        self.assertEqual(m(entries, 'pc', '', None), 'pc-a')  # detached HEAD: no branch matcher applies
        with self.assertRaises(agent_identity.ResolutionError):  # a prefix is per path component
            m([dict(host='pc', identity='pc-a', subdir='to')], 'pc', 'tools', None)
        with self.assertRaises(agent_identity.ResolutionError):
            m(entries, 'mac', '', 'dev')

    def test_a_tie_is_an_error_and_resolves_no_identity(self):
        tie = TOML_TEXT + '\n[[identity]]\nhost = "pc"\nidentity = "pc-other"\nsubdir = "tools"\n'
        (self.repo / agent_identity.TOML).write_text(tie, encoding='utf-8')
        info = self.resolve(self.repo / 'tools')
        self.assertEqual(info['identities'], [])
        self.assertIn('tie between pc-codex, pc-other', info['error'])
        self.assertEqual(self.resolve(self.repo)['identities'], ['pc-claude'])  # no tie at the top

    def test_agent_identity_overrides_including_a_comma_list(self):
        info = self.resolve(self.repo, AGENT_IDENTITY='pc-codex')
        self.assertEqual((info['identities'], info['source']), (['pc-codex'], 'AGENT_IDENTITY'))
        info = self.resolve(self.root, AGENT_IDENTITY=' pc-claude, pc-codex ,pc-claude')  # no repo, no host needed
        self.assertEqual(info['identities'], ['pc-claude', 'pc-codex'])
        self.assertIn('invalid identity', self.resolve(self.repo, AGENT_IDENTITY='pc-claude,Bad!')['error'])

    def test_host_file(self):
        self.assertEqual(agent_identity.read_host(self.state), 'pc')
        (self.state / 'host').unlink()
        self.assertIsNone(agent_identity.read_host(self.state))
        self.assertIn('no host file', self.resolve(self.repo)['error'])
        for bad in ('', '# only a comment\n', 'Not A Host\n'):
            (self.state / 'host').write_text(bad, encoding='utf-8')
            with self.assertRaises(agent_identity.ResolutionError):
                agent_identity.read_host(self.state)

    def test_the_walk_stops_at_a_repo_without_a_toml(self):
        inner = self.repo_at(self.repo / 'tools' / 'nested', 'main', toml=None)
        info = self.resolve(inner)
        self.assertEqual((info['identities'], info['worktree']), ([], str(inner)))
        self.assertIn('no .agent-bus.toml', info['error'])

    def test_state_dir_per_platform(self):
        sd = agent_identity.state_dir
        self.assertEqual(sd({'AGENT_BUS_STATE': '/run/x'}, 'linux'), Path('/run/x'))
        self.assertEqual(sd({'APPDATA': r'C:\Users\a\AppData\Roaming'}, 'win32'),
                         Path(r'C:\Users\a\AppData\Roaming') / 'agent-bus')
        self.assertEqual(sd({}, 'darwin'), Path.home() / '.config' / 'agent-bus')
        self.assertEqual(sd({}, 'linux'), Path.home() / '.config' / 'agent-bus')

    def test_config_path_state_dir_first_then_build_agent_mailbox(self):
        tools = self.root / 'tools-home'
        legacy = self.repo / 'build' / 'agent-mailbox' / 'pc-claude.json'
        legacy.parent.mkdir(parents=True)
        legacy.write_text('{}', encoding='utf-8')
        cp = lambda: agent_identity.config_path('pc-claude', self.state, cwd=self.root, worktree=self.repo,
                                                tools=tools)
        self.assertEqual(cp(), legacy.absolute())  # fallback: an existing build/agent-mailbox config
        (self.state / 'pc-claude.json').write_text('{}', encoding='utf-8')
        self.assertEqual(cp(), self.state / 'pc-claude.json')  # the state dir wins
        self.assertEqual(agent_identity.home_path(cp()), self.state / 'pc-claude.home.json')
        self.assertEqual(agent_identity.config_path('pc-new', self.state, cwd=self.root, tools=tools),
                         self.state / 'pc-new.json')  # nothing yet: the state dir is where it goes

    def test_whoami_sends_nothing_and_the_cli_picks_the_resolved_config(self):
        # Both in the state dir: a real build/agent-mailbox config in this checkout must not win
        (self.state / 'pc-claude.json').write_text('{}', encoding='utf-8')
        (self.state / 'pc-codex.json').write_text(json.dumps(dict(url='http://127.0.0.1:9', token='t',
                                                                  peer='pc-codex')), encoding='utf-8')
        out, cwd = io.StringIO(), os.getcwd()
        os.chdir(self.repo / 'tools')
        try:
            with patch.dict(os.environ, {'AGENT_BUS_STATE': str(self.state)}), \
                    patch.object(agent_mailbox, 'request', side_effect=AssertionError('whoami sent')), \
                    contextlib.redirect_stdout(out):
                self.assertEqual(agent_mailbox.main(['whoami']), 0)
                args = agent_mailbox.argparse.Namespace(config=None, identity=None, command='pending')
                self.assertEqual(agent_mailbox.config_paths(args)[0], [self.state / 'pc-codex.json'])
                args.identity = 'pc-claude'
                self.assertEqual(agent_mailbox.config_paths(args)[0], [self.state / 'pc-claude.json'])
            with patch.dict(os.environ, {'AGENT_BUS_STATE': str(self.state), 'AGENT_IDENTITY': 'pc-a,pc-b'}), \
                    contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                agent_mailbox.main(['pending'])  # several identities: one command needs one
        finally:
            os.chdir(cwd)
        shown = json.loads(out.getvalue())
        self.assertEqual(shown['identities'][0]['identity'], 'pc-codex')
        self.assertTrue(shown['identities'][0]['config_exists'])


if __name__ == '__main__':
    unittest.main()
