"""Tests for tools/agent_daemon.py and tools/agent_daemon_install.py: wake rule, pause, health check, tool profiles
and service installers (no model, no mailbox server, nothing installed). Runs on Windows, macOS and Linux."""

import contextlib
import fnmatch
import io
import importlib.util
import json
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile
from xml.dom import minidom
import time
import unittest
from unittest import mock

HERE = Path(__file__).resolve().parent


def load(name):
    spec = importlib.util.spec_from_file_location(name, HERE / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


daemon = load('agent_daemon')
installer = load('agent_daemon_install')
ME = 'pi-claude'


def msg(mid, kind='REQUEST', text='REQUEST: do it', recipient=ME, **extra):
    return dict(id=mid, seq=1, kind=kind, sender='pc-claude', text=text, to=[recipient], recipient=recipient, **extra)


def matches(rule, command):
    """Claude Code 2.1.x Bash rule semantics (checked with headless claude -p runs, see HUB_DENY): Bash(x:*) is a
    word-boundary prefix match on a literal x (a * inside x never matches), * elsewhere a wildcard for any text,
    else exact."""
    if not (rule.startswith('Bash(') and rule.endswith(')')):
        return False
    body = rule[5:-1]
    if body.endswith(':*'):
        prefix = body[:-2]
        return command == prefix or command.startswith(prefix + ' ')
    if '*' in body:
        return fnmatch.fnmatchcase(command, body.replace('[', '[[]'))
    return command == body


def mixed_rules(rules):
    """Rules that put a * before the :* prefix marker: Claude Code never matches them."""
    return [r for r in rules if r.startswith('Bash(') and r.endswith(':*)') and '*' in r[5:-3]]


def allows(allowed, denied, command):
    """A deny wins over an allow; under dontAsk anything not allowed is refused."""
    return not any(matches(r, command) for r in denied) and any(matches(r, command) for r in allowed)


def profile(name, system='linux', identity=ME):
    config = 'build/agent-mailbox/%s.json' % identity
    p = daemon.load_profile(Path('/repo'), config, identity, name, system=system)
    return daemon.allowed_tools(Path('/repo'), config, p), p['deny'], p


FORBIDDEN = ['./ci deploy', './ci deploy_all', './ci deploy_hmi', './ci install', './ci upload_sketch',
             './ci.cmd deploy', 'ci.cmd upload_sketch', 'bash ci deploy', 'git push', 'git push origin main',
             'git -C /repo push origin main', 'git -C /repo/.claude/worktrees/x push', 'git merge agent/x',
             'git -C /repo merge agent/x', 'git reset --hard', 'git -C /repo reset --hard', 'sudo reboot',
             'arduino-cli upload', 'rm -rf build', 'kill 1', 'pkill ksphmi']


class WakeTest(unittest.TestCase):
    def test_request_and_notice_wake(self):
        self.assertIs(daemon.select([msg('a')], {}, ME), True)
        self.assertIs(daemon.select([msg('n', 'NOTICE', 'NOTICE: reassigned')], {}, ME), True)
        self.assertIs(daemon.select([msg('c', 'CONSENT', 'CONSENT\n{}\nAA==')], {}, ME), True)
        self.assertIs(daemon.select([msg('c', None, 'CONSENT\n{}\nAA==')], {}, ME), True)

    def test_info_ack_and_result_never_wake(self):
        for kind, text in (('INFO', 'GO'), ('ACK', 'ACK #1'), (None, 'ACK #1 (protocol 3)'), ('RESULT', 'RESULT #3'),
                           (None, 'just a note')):
            self.assertIs(daemon.select([msg('a', kind, text)], {}, ME), False, text)

    def test_legacy_items_take_the_kind_from_the_text(self):
        self.assertIs(daemon.select([msg('a', None, 'request: legacy')], {}, ME), True)

    def test_addressing_identity_group_and_all(self):
        for address in (ME, 'pi', 'all', 'mac-claude,pi', 'pc-claude, pi-claude'):
            self.assertTrue(daemon.wakes(msg('a', address=address), ME), address)
        for address in ('pc', 'mac-claude', 'pc-claude,mac'):
            self.assertFalse(daemon.wakes(msg('a', address=address), ME), address)
        self.assertTrue(daemon.wakes(msg('a', recipient='pi'), ME))  # legacy host inbox
        self.assertFalse(daemon.wakes(msg('a', recipient='pc-claude'), ME))
        self.assertTrue(daemon.wakes(dict(id='a', kind='REQUEST', to=['mac-claude', ME]), ME))
        self.assertFalse(daemon.wakes(dict(id='a', kind='REQUEST', to=['mac-claude']), ME))

    def test_a_seen_waiting_request_does_not_rerun_and_info_does_not_revive_it(self):
        state = {'seen': {'a': 'x'}}
        self.assertIs(daemon.select([msg('a')], state, ME), False)
        self.assertIs(daemon.select([msg('a'), msg('go', 'INFO', 'GO')], state, ME), False)
        self.assertIs(daemon.select([msg('a'), msg('go', 'REQUEST', 'REQUEST: GO')], state, ME),
                      True)

    def test_three_failures_give_up(self):
        self.assertIs(daemon.select([msg('a')], {'failures': {'a': 2}}, ME), True)
        self.assertIs(daemon.select([msg('a')], {'failures': {'a': 3}}, ME), False)

    def test_no_hourly_run_limit(self):
        now = time.time()
        self.assertIs(daemon.select([msg('a')], {'runs': [now - 60] * 50}, ME), True)

    def test_installed_services_may_still_pass_max_runs(self):
        with tempfile.TemporaryDirectory() as d:
            config = Path(d) / 'pi-claude.json'
            config.write_text('{}', encoding='utf-8')
            with mock.patch.object(daemon, 'run') as run:
                daemon.main(['--config', str(config), 'run', '--max-runs', '6'])
            run.assert_called_once()
            self.assertEqual(run.call_args[0][0].command, 'run')


class CycleTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.f = daemon.files(Path(self.dir.name) / 'pi-claude.json')
        self.mb = mock.Mock()

    def tearDown(self):
        self.dir.cleanup()

    def cycle(self, items):
        ok = subprocess.CompletedProcess([], 0, '', '')
        with mock.patch.object(daemon, 'mailbox', return_value=ok) as mailbox, \
                mock.patch.object(daemon, 'pending', return_value=(self.mb, {}, items)), \
                mock.patch.object(daemon, 'launch') as launch:
            daemon.cycle('cfg.json', ME, self.f, {'name': 'pi'})
        return mailbox, launch

    def test_paused_daemon_does_not_collect(self):
        daemon.pause(self.f, 5)
        mailbox, launch = self.cycle([msg('a')])
        mailbox.assert_not_called()
        launch.assert_not_called()
        daemon.resume(self.f)
        mailbox, launch = self.cycle([msg('a')])
        mailbox.assert_called_once_with('cfg.json', 'collect')
        launch.assert_called_once()

    def test_info_only_inbox_spends_no_model(self):
        _, launch = self.cycle([msg('i', 'INFO', 'INFO: fyi'), msg('r', 'RESULT', 'RESULT #2 done')])
        launch.assert_not_called()

    def test_acks_are_marked_done_without_a_model(self):
        _, launch = self.cycle([msg('k', 'ACK', 'ACK #1')])
        self.mb.mark_done.assert_called_once_with({}, 'cfg.json', message_id='k')
        launch.assert_not_called()

    def test_a_run_gets_info_as_context_too(self):
        _, launch = self.cycle([msg('i', 'INFO', 'INFO: fyi'), msg('a')])
        self.assertEqual([i['id'] for i in launch.call_args[0][2]], ['i', 'a'])

    def test_a_released_identity_registers_again_and_collects(self):
        released = subprocess.CompletedProcess([], 1, '', 'HTTP 409: identity pi-claude released its registration; '
                                               'run register again')
        ok = subprocess.CompletedProcess([], 0, '', '')
        with mock.patch.object(daemon, 'mailbox', side_effect=[released, ok, ok]) as mailbox, \
                mock.patch.object(daemon, 'pending', return_value=(self.mb, {}, [msg('a')])), \
                mock.patch.object(daemon, 'launch') as launch:
            self.assertTrue(daemon.cycle('cfg.json', ME, self.f, {'name': 'pi'}))
        self.assertEqual([c.args for c in mailbox.call_args_list],
                         [('cfg.json', 'collect'), ('cfg.json', 'register'), ('cfg.json', 'collect')])
        launch.assert_called_once()

    def test_other_collect_failures_do_not_register_and_report_failure(self):
        down = subprocess.CompletedProcess([], 1, '', 'connection refused')
        with mock.patch.object(daemon, 'mailbox', return_value=down) as mailbox, \
                mock.patch.object(daemon, 'launch') as launch:
            self.assertFalse(daemon.cycle('cfg.json', ME, self.f, {'name': 'pi'}))
        mailbox.assert_called_once_with('cfg.json', 'collect')
        launch.assert_not_called()

    def test_failed_register_reports_failure(self):
        released = subprocess.CompletedProcess([], 1, '', 'HTTP 409: identity x released its registration')
        refused = subprocess.CompletedProcess([], 1, '', 'HTTP 409: in use by a live session')
        with mock.patch.object(daemon, 'mailbox', side_effect=[released, refused]) as mailbox:
            self.assertFalse(daemon.cycle('cfg.json', ME, self.f, {'name': 'pi'}))
        self.assertEqual(mailbox.call_count, 2)  # no second collect without a registration

    def test_backoff_grows_and_is_capped(self):
        self.assertEqual([daemon.backoff(n) for n in (0, 1, 2, 3)], [0, 2, 4, 8])
        self.assertEqual(daemon.backoff(30), daemon.BACKOFF_MAX)


class AliveTest(unittest.TestCase):
    """Rules 7a/7b: 10 s watch slices, alive every 10 s while not paused, nothing of either while paused."""
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.config = Path(self.dir.name) / 'pi-claude.json'
        self.config.write_text(json.dumps(dict(url='http://127.0.0.1:9', token='t', peer=ME)), encoding='utf-8')
        self.f = daemon.files(self.config)

    def tearDown(self):
        self.dir.cleanup()

    def test_watch_slices_are_at_most_ten_seconds(self):
        self.assertLessEqual(daemon.WATCH_SLICE, 10)
        self.assertLessEqual(daemon.ALIVE_EVERY, 10)
        quiet = subprocess.CompletedProcess([], 0, '', '')
        mail = subprocess.CompletedProcess([], 0, '\aMAILBOX #4 pc-hub -> pi-claude [REQUEST ...]\nREQUEST: x', '')
        failed = subprocess.CompletedProcess([], 1, '', 'HTTP 409: released its registration')
        with mock.patch.object(daemon, 'mailbox', side_effect=[quiet, mail, failed]) as mailbox:
            self.assertEqual([daemon.watch_slice('cfg.json') for _ in range(3)], [False, True, True])
        args = mailbox.call_args_list[0]
        self.assertEqual(args.args, ('cfg.json', 'watch', '--once', '--wait', '10', '--slice', '10'))
        self.assertGreater(args.kwargs['timeout'], 10)
        with mock.patch.object(daemon, 'mailbox', side_effect=subprocess.TimeoutExpired('x', 60)):
            self.assertFalse(daemon.watch_slice('cfg.json'))

    def test_collect_runs_on_mail_on_failure_or_every_two_minutes(self):
        now = 10000.0
        self.assertFalse(daemon.cycle_due(False, now - 30, 0, now))
        self.assertTrue(daemon.cycle_due(True, now - 30, 0, now))
        self.assertTrue(daemon.cycle_due(False, now - 30, 2, now))
        self.assertTrue(daemon.cycle_due(False, now - daemon.CYCLE_EVERY, 0, now))
        self.assertTrue(daemon.cycle_due(False, 0.0, 0, now))  # first round and after a resume

    def test_alive_is_sent_only_while_not_paused(self):
        mb = mock.Mock()
        mb.send_alive.return_value = {'state': 'active'}
        self.assertEqual(daemon.alive_once(mb, self.config, self.f), 'ok')
        mb.send_alive.assert_called_once_with(json.loads(self.config.read_text()), self.config)
        daemon.pause(self.f, 5)
        self.assertEqual(daemon.alive_once(mb, self.config, self.f), 'paused')
        self.assertEqual(mb.send_alive.call_count, 1)  # the session's notifier reports while paused
        daemon.resume(self.f)
        mb.send_alive.return_value = None
        self.assertEqual(daemon.alive_once(mb, self.config, self.f), 'unsupported')
        mb.send_alive.side_effect = OSError('down')
        self.assertIn('failed', daemon.alive_once(mb, self.config, self.f))

    def test_heartbeat_logs_each_change_once(self):
        mb = mock.Mock()
        mb.send_alive.side_effect = [{}, OSError('down'), OSError('down'), {}, {}]
        with mock.patch.object(daemon.time, 'sleep') as sleep, mock.patch.object(daemon, 'log') as log:
            daemon.heartbeat(self.config, self.f, rounds=5, mb=mb)
        self.assertEqual(sleep.call_args_list, [mock.call(daemon.ALIVE_EVERY)] * 5)
        self.assertEqual([c.args[0] for c in log.call_args_list], ['alive report: failed: down', 'alive report: ok'])

    def test_paused_daemon_keeps_running_without_a_watcher(self):
        daemon.pause(self.f, 5)
        class Stop(Exception):
            pass
        sleeps = []
        def sleep(seconds):
            sleeps.append(seconds)
            if len(sleeps) >= 3:
                raise Stop()
        args = mock.Mock(config=str(self.config), profile=None, profile_file=None, python=None)
        with mock.patch.object(daemon, 'acquire_lock', return_value=object()), \
                mock.patch.object(daemon, 'run_profile', return_value={'name': 'pi'}), \
                mock.patch.object(daemon, 'start_heartbeat') as heartbeat, \
                mock.patch.object(daemon, 'stale_reason', return_value=None), \
                mock.patch.object(daemon, 'watch_slice') as watch, \
                mock.patch.object(daemon, 'cycle') as cycle, \
                mock.patch.object(daemon, 'log'), mock.patch.object(daemon.time, 'sleep', side_effect=sleep):
            with self.assertRaises(Stop):
                daemon.run(args)
        heartbeat.assert_called_once()  # the thread itself skips reports while paused
        watch.assert_not_called()
        cycle.assert_not_called()
        self.assertEqual(sleeps, [daemon.PAUSE_POLL] * 3)


class PauseTest(unittest.TestCase):
    def test_pause_expires_and_resume_clears(self):
        with tempfile.TemporaryDirectory() as d:
            f = daemon.files(Path(d) / 'pi-claude.json')
            self.assertFalse(daemon.paused_until(f))
            daemon.write_json(f['pause'], {'until': time.time() + 60})
            self.assertTrue(daemon.paused_until(f))
            daemon.write_json(f['pause'], {'until': time.time() - 1})
            self.assertFalse(daemon.paused_until(f))
            with contextlib.redirect_stdout(io.StringIO()):
                daemon.main(['--config', str(Path(d) / 'pi-claude.json'), 'pause', '--minutes', '1'])
            self.assertTrue(daemon.paused_until(f))
            ok = subprocess.CompletedProcess([], 0, '', '')
            with contextlib.redirect_stdout(io.StringIO()), \
                    mock.patch.object(daemon, 'mailbox', return_value=ok) as mailbox:
                daemon.main(['--config', str(Path(d) / 'pi-claude.json'), 'resume'])
            self.assertFalse(daemon.paused_until(f))
            mailbox.assert_called_once_with((Path(d) / 'pi-claude.json').resolve(), 'register')  # takes it back
            daemon.resume(f)  # idempotent

    def test_resume_survives_a_failed_register(self):
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()) as out, \
                mock.patch.object(daemon, 'mailbox', side_effect=OSError('server down')):
            daemon.main(['--config', str(Path(d) / 'pi-claude.json'), 'resume'])
        self.assertIn('listener retries', out.getvalue())

    def test_one_daemon_per_identity(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'lock'
            first = daemon.acquire_lock(path)
            self.assertIsNotNone(first)
            # flock is per open file description and msvcrt per handle: a second open is refused on both
            second = daemon.acquire_lock(path)
            self.assertIsNone(second)
            first.close()
            third = daemon.acquire_lock(path)
            self.assertIsNotNone(third)
            third.close()


def fake_table(*procs):
    """A process table for find_holder/holder_state: pid -> info."""
    table = {p['pid']: dict(dict(cmd='', start=str(p.get('order')), order=None), **p) for p in procs}
    return lambda pid: table.get(pid)


class StalePauseTest(unittest.TestCase):
    TABLE = [dict(pid=50, ppid=40, name='python.exe', order=5), dict(pid=40, ppid=30, name='python.exe', order=4),
             dict(pid=30, ppid=20, name='bash.exe', order=3), dict(pid=20, ppid=10, name='claude.exe', order=2),
             dict(pid=10, ppid=1, name='explorer.exe', order=1)]

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.f = daemon.files(Path(self.dir.name) / 'pi-claude.json')
        self.info = fake_table(*self.TABLE)
        self.holder = daemon.find_holder(50, self.info)

    def tearDown(self):
        self.dir.cleanup()

    def listing(self, state='active', idle=0, at=None):
        return {'agents': [dict(identity=ME, state=state, last_seen=(at or time.time()) - idle)]}

    def test_holder_is_the_nearest_claude_ancestor(self):
        self.assertEqual((self.holder['pid'], self.holder['name'], self.holder['how']), (20, 'claude', 'session'))
        self.assertEqual(self.holder['start'], '2')
        node = fake_table(dict(pid=5, ppid=4, name='python3', order=3),
                          dict(pid=4, ppid=3, name='node', cmd='node /usr/lib/node_modules/@openai/codex/bin/codex.js',
                               order=2), dict(pid=3, ppid=1, name='zsh', order=1))
        self.assertEqual(daemon.find_holder(5, node)['pid'], 4)
        plain = fake_table(dict(pid=5, ppid=4, name='python.exe', order=3), dict(pid=4, ppid=3, name='bash', order=2))
        self.assertEqual(daemon.find_holder(5, plain)['pid'], 4)  # fallback: the parent, skipping python launchers
        self.assertEqual(daemon.find_holder(5, plain)['how'], 'parent')

    def test_holder_unreadable_degrades_to_a_time_only_pause(self):
        def broken(pid):
            raise daemon.ProcessUnknown('no ps')
        with mock.patch.object(daemon, 'log'):
            self.assertIsNone(daemon.find_holder(5, broken))
            daemon.pause(self.f, 5, holder=daemon.find_holder(5, broken) or {})
        self.assertTrue(daemon.paused_until(self.f))
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, broken, self.listing('gone', 3600)))
        self.assertEqual(daemon.holder_state({'pid': 20, 'host': daemon.socket.gethostname()}, broken), 'unknown')

    def test_live_holder_keeps_the_pause(self):
        daemon.pause(self.f, 60, holder=self.holder)
        self.assertEqual(daemon.holder_state(self.holder, self.info), 'alive')
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, self.info, self.listing()))
        self.assertIn('(session; alive)', daemon.describe_holder(daemon.read_json(self.f['pause'], {}), self.info))

    def test_dead_holder_is_stale(self):
        daemon.pause(self.f, 60, holder=self.holder)
        gone = fake_table(*[p for p in self.TABLE if p['pid'] != 20])
        self.assertEqual(daemon.holder_state(self.holder, gone), 'gone')
        self.assertIn('PID 20 exited', daemon.stale_reason(self.f, 'cfg', ME, gone, self.listing()))

    def test_reused_pid_is_stale(self):
        daemon.pause(self.f, 60, holder=self.holder)
        reused = fake_table(*[p for p in self.TABLE if p['pid'] != 20], dict(pid=20, ppid=1, name='claude.exe',
                                                                              order=99))
        self.assertEqual(daemon.holder_state(self.holder, reused), 'reused')
        self.assertIn('another process', daemon.stale_reason(self.f, 'cfg', ME, reused, self.listing()))
        # walking up: a parent PID younger than its child is a reused PID, not the real parent
        orphan = fake_table(dict(pid=5, ppid=4, name='python', order=3), dict(pid=4, ppid=1, name='claude', order=9))
        self.assertIsNone(daemon.find_holder(5, orphan))

    def test_expired_lease_is_stale_after_the_grace(self):
        daemon.pause(self.f, 60, holder=self.holder)
        late = time.time() + daemon.LEASE_GRACE + 60
        grace = daemon.LEASE_GRACE
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, self.info, self.listing('idle', grace + 60)))  # new
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, self.info, self.listing('idle', 300, at=late), now=late))
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, self.info, self.listing('active', at=late), now=late))
        reason = daemon.stale_reason(self.f, 'cfg', ME, self.info, self.listing('idle', grace + 120, at=late), now=late)
        self.assertIn('lease of pi-claude idle', reason)
        self.assertIn('lease of pi-claude gone', daemon.stale_reason(self.f, 'cfg', ME, self.info,
                                                                     self.listing('gone', 7200, at=late), now=late))
        with mock.patch.object(daemon, 'agents_listing', side_effect=OSError('down')), \
                mock.patch.object(daemon, 'log'):
            self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, self.info, now=late))  # server down: keep

    def test_legacy_pause_without_holder_is_time_only(self):
        daemon.write_json(self.f['pause'], {'until': time.time() + 60, 'by': 'interactive session'})
        self.assertTrue(daemon.paused_until(self.f))
        self.assertIsNone(daemon.stale_reason(self.f, 'cfg', ME, fake_table(), self.listing('gone', 7200),
                                              now=time.time() + 30))
        self.assertIn('time-only', daemon.describe_holder(daemon.read_json(self.f['pause'], {})))

    def test_clearing_resumes_informs_the_coordinator_and_the_user(self):
        daemon.pause(self.f, 60, holder=self.holder)
        sent = []
        with tempfile.TemporaryDirectory() as d:
            config = Path(d) / 'mac-claude.json'
            daemon.write_json(config, {'peer': 'mac-claude'})
            with mock.patch.object(daemon, 'send', side_effect=lambda *a: sent.append(a) or True), \
                    mock.patch.object(daemon.subprocess, 'run') as run, mock.patch.object(daemon, 'log'):
                daemon.clear_stale(config, 'mac-claude', self.f, 'holder claude PID 20 exited', 'macos')
            self.assertFalse(daemon.paused_until(self.f))
            (_, to, message_id, text), = sent
            self.assertEqual(to, 'pi-hub')
            self.assertTrue(message_id.startswith('daemon-stale-pause-mac-claude-'))
            self.assertEqual(text, 'INFO: daemon of mac-claude cleared a stale pause (holder claude PID 20 exited)')
            self.assertEqual(run.call_args[0][0][0], 'osascript')

    def test_coordinator_is_configurable(self):
        with tempfile.TemporaryDirectory() as d:
            config = Path(d) / 'pc-claude.json'
            self.assertEqual(daemon.notify_target(config, 'pc-claude'), 'pi-hub')  # missing config: default
            self.assertEqual(daemon.notify_target(config, 'pi-hub'), 'pc-hub')  # coordinator: backup
            daemon.write_json(config, {'coordinator': 'mac-claude', 'backup_coordinator': 'pi-claude'})
            self.assertEqual(daemon.notify_target(config, 'pc-claude'), 'mac-claude')
            self.assertEqual(daemon.notify_target(config, 'mac-claude'), 'pi-claude')

    def test_the_real_process_table_finds_a_live_holder(self):
        holder = daemon.find_holder()
        if holder is None:
            self.skipTest('process table unreadable here')
        self.assertEqual(holder['host'], daemon.socket.gethostname())
        self.assertEqual(daemon.holder_state(holder), 'alive')
        self.assertEqual(daemon.holder_state(dict(holder, start='1')), 'reused')
        mine = daemon.proc_info(daemon.os.getpid())
        self.assertIsNotNone(mine)
        self.assertEqual(mine['ppid'], daemon.os.getppid())


class HealthTest(unittest.TestCase):
    def finish(self, f, state, rc, output, system='linux'):
        sent = []
        with mock.patch.object(daemon, 'send', side_effect=lambda *a: sent.append(a) or True), \
                mock.patch.object(daemon.subprocess, 'run') as run:
            daemon.finish('cfg.json', ME, [msg('a')], f, state, rc, output, 'r.log', '#1 a', time.time(), system)
        return sent, run

    def test_two_failures_report_once_per_streak_and_success_resets(self):
        with tempfile.TemporaryDirectory() as d:
            f = daemon.files(Path(d) / 'pi-claude.json')
            state = {}
            sent, _ = self.finish(f, state, 1, 'Error: OAuth session expired')
            self.assertEqual(sent, [])
            sent, _ = self.finish(f, state, 1, 'Error: OAuth session expired\n')
            infos = [s for s in sent if s[1] == 'all']
            self.assertEqual(len(infos), 1)
            _, to, message_id, text = infos[0]
            self.assertTrue(message_id.startswith('daemon-unhealthy-pi-claude-'))
            self.assertTrue(text.startswith('INFO: daemon of pi-claude unhealthy:'))
            self.assertIn('OAuth session expired', text)
            self.assertEqual([s[1] for s in sent if s[1] != 'all'], ['pi-hub'])  # Linux: INFO to coordinator
            sent, _ = self.finish(f, state, 'timeout', '')
            self.assertEqual(sent, [])  # same streak: reported already
            self.assertEqual(state['health']['streak'], 3)
            self.finish(f, state, 0, 'SUMMARY: ok')
            self.assertEqual(state['health'], {'streak': 0})
            self.finish(f, state, 1, 'boom')
            sent, _ = self.finish(f, state, 1, 'boom')
            self.assertEqual(len([s for s in sent if s[1] == 'all']), 1)  # a new streak reports again
            self.assertEqual(json.loads(f['state'].read_text(encoding='utf-8'))['health']['streak'], 2)

    def test_needs_user_notifies_locally(self):
        with tempfile.TemporaryDirectory() as d:
            f = daemon.files(Path(d) / 'mac-claude.json')
            sent, run = self.finish(f, {}, 0, 'RESULT #4 needs user: deploy\nSUMMARY: #4 needs user', 'macos')
            self.assertEqual(sent, [])
            argv = run.call_args[0][0]
            self.assertEqual(argv[0], 'osascript')
            self.assertIn('display notification', argv[2])
            sent, run = self.finish(f, {}, 0, 'SUMMARY: #4 needs user', 'windows')
            self.assertEqual(run.call_args[0][0][0], 'powershell.exe')
            self.assertIn('ToastNotificationManager', run.call_args[0][0][-1])
            self.assertIn('msg.exe', run.call_args[0][0][-1])  # fallback
            sent, run = self.finish(f, {}, 0, 'SUMMARY: #4 handled')
            run.assert_not_called()
            self.assertEqual(sent, [])

    def test_notification_failures_are_never_fatal(self):
        with mock.patch.object(daemon.subprocess, 'run', side_effect=OSError('no osascript')):
            daemon.notify_user('cfg', 'mac-claude', 't', 'b', 'x', 'macos')
        with mock.patch.object(daemon, 'mailbox', side_effect=OSError('server down')):
            self.assertFalse(daemon.send('cfg', 'pc-claude', 'x', 'INFO: t'))

    def test_quotes_survive_notification_scripts(self):
        (argv,) = daemon.notify_commands("it's", 'say "hi"', 'windows')
        self.assertIn("'it''s'", argv[-1])
        (argv,) = daemon.notify_commands("it's", 'say "hi"', 'macos')
        self.assertIn('\\"hi\\"', argv[2])


class ProfileTest(unittest.TestCase):
    def test_deploy_push_flash_denied_in_every_profile(self):
        for name in daemon.PROFILES:
            for system in ('linux', 'macos', 'windows'):
                allowed, denied, _ = profile(name, system)
                for command in FORBIDDEN:
                    self.assertFalse(allows(allowed, denied, command), (name, system, command))

    def test_a_profile_file_cannot_lift_the_base_denylist(self):
        with tempfile.TemporaryDirectory() as d:
            extra = Path(d) / 'profile.json'
            extra.write_text(json.dumps({'allow': ['git push:*', './ci:*', 'make test'], 'deny': ['Bash(make:*)']}),
                             encoding='utf-8')
            p = daemon.load_profile(Path('/repo'), 'c.json', 'pc-claude', profile_file=extra, system='windows')
            allowed = daemon.allowed_tools(Path('/repo'), 'c.json', p)
            for command in ('git push', './ci deploy', 'make test'):
                self.assertFalse(allows(allowed, p['deny'], command), command)
            for rule in daemon.BASE_DENY:
                self.assertIn(rule, p['deny'])

    def test_tokens_next_to_an_outside_config_are_denied(self):
        cases = (('/Users/a/dev/run/agent-mailbox/mac-claude.json', 'macos', 'Read(//Users/a/dev/run/agent-mailbox/*.json)'),
                 ('C:\\run\\agent-mailbox\\pc-claude.json', 'windows', 'Read(//c/run/agent-mailbox/*.json)'))
        for config, system, rule in cases:
            for tools in (None, '/tools'):
                p = daemon.load_profile(Path('/repo'), config, 'mac-claude', system=system, tools=tools)
                self.assertIn(rule, p['deny'], (config, tools))
        self.assertFalse(any('//./' in r for r in daemon.load_profile(Path('/repo'), 'c.json', 'pc-claude')['deny']))

    def test_default_profile_by_identity(self):
        self.assertEqual(daemon.default_profile('pi-claude'), 'pi')
        self.assertEqual(daemon.default_profile('pc-claude'), 'workstation')
        self.assertEqual(daemon.default_profile('mac-claude'), 'workstation')
        with self.assertRaises(ValueError):
            daemon.load_profile(Path('/repo'), 'c.json', 'pc-claude', 'root')

    def test_pi_profile_keeps_todays_rules(self):
        rules, denied, _ = profile('pi')
        joined = ' '.join(rules)
        for forbidden in ('sudo', 'git push', 'git merge', './ci', 'cmake', 'make:', 'Agent', 'rm:',
                          'systemctl --user stop', 'systemctl --user start', 'kill'):
            self.assertNotIn(forbidden, joined)
        self.assertEqual([r for r in rules if 'restart' in r], ['Bash(systemctl --user restart agent-mailbox.service)'])
        self.assertIn('Edit(//repo/.claude/worktrees/**)', rules)
        self.assertIn('Bash(python3 /repo/tools/agent_mailbox.py --config /repo/build/agent-mailbox/pi-claude.json:*)',
                      rules)  # absolute tools-home paths, also on the Pi
        self.assertNotIn('Edit', rules)  # never unrestricted edits
        self.assertTrue(any('build/agent-mailbox/*.json' in r for r in denied))
        self.assertTrue(any(r.endswith('ksphmi/**)') for r in denied))

    def test_only_the_mailbox_server_may_be_restarted_on_the_pi(self):
        rules, denied, _ = profile('pi')
        self.assertTrue(allows(rules, denied, 'systemctl --user restart agent-mailbox.service'))
        self.assertTrue(allows(rules, denied, 'journalctl _SYSTEMD_USER_UNIT=agent-mailbox.service -n 50'))
        for command in ('systemctl --user restart ksphmi.service', 'systemctl --user restart ksphmi',
                        'systemctl --user restart agent-mailbox.service ksphmi.service',
                        'systemctl --user restart agent-daemon@pi-claude.service',
                        'systemctl --user stop agent-mailbox.service', 'systemctl --user start ksphmi.service'):
            self.assertFalse(allows(rules, denied, command), command)

    def test_workstation_is_read_only_plus_tests_and_worktree_edits(self):
        rules, denied, p = profile('workstation', 'windows', 'pc-claude')
        py = '/repo/build/venv/Scripts/python.exe'
        self.assertEqual(p['py'], py)
        for command in (py + ' -m unittest tools/test_agent_daemon.py', py + ' tools/verify.py --docs-only',
                        py + ' /repo/tools/agent_mailbox.py --config /repo/build/agent-mailbox/pc-claude.json pending',
                        'git status', 'git log -3', 'git -C /repo diff main', 'git pull --ff-only',
                        py + ' tools/consented.py --consent 1062',
                        py + ' tools/consented.py --consent 1062 --config /repo/build/agent-mailbox/pc-claude.json'):
            self.assertTrue(allows(rules, denied, command), command)
        for command in ('python3 -m unittest x', py + ' tools/verify.py', 'systemctl --user restart x',
                        py + ' tools/consented.py', py + ' tools/consented.py --check 3', './ci deploy_hmi',
                        'schtasks /Create /TN x', 'launchctl bootstrap gui/501 x', 'git commit -m x',
                        'git -C /repo commit -m x', 'git checkout main', py + ' tools/agent_daemon_install.py '
                        '--identity pc-claude install', 'powershell -c x'):
            self.assertFalse(allows(rules, denied, command), command)
        self.assertIn('PowerShell', denied)
        mac_rules, _, mac = profile('workstation', 'macos', 'mac-claude')
        self.assertEqual(mac['py'], 'python3')

    def test_git_c_only_read_only_forms_on_the_main_checkout(self):
        for name in [n for n in daemon.PROFILES if not n.endswith('hub')]:  # hubs: HubTest, per workspace repo
            allowed, denied, _ = profile(name)
            self.assertNotIn('Bash(git -C:*)', allowed)
            no_deny = []  # the allowlist alone must refuse these, whether or not mid-rule * denies work
            for command in ('git -C /repo push', 'git -C /repo push origin main', 'git -C /repo merge x',
                            'git -C /repo reset --hard', 'git -C /repo commit -m x', 'git -C /repo checkout main',
                            'git -C /repo/.claude/worktrees/x status', 'git -C /repo/.claude/worktrees/x push',
                            'git -C /elsewhere status'):
                self.assertFalse(allows(allowed, no_deny, command), (name, command))
            for command in ('git -C /repo status', 'git -C /repo log -3', 'git -C /repo diff main',
                            'git -C /repo show HEAD', 'git -C /repo branch -a', 'git -C /repo fetch',
                            'git -C /repo worktree list', 'git -C /repo worktree add .claude/worktrees/x -b agent/x'):
                self.assertTrue(allows(allowed, denied, command), (name, command))
            pull = allows(allowed, denied, 'git -C /repo pull --ff-only')
            self.assertEqual(pull, name == 'pi', name)
        self.assertEqual(daemon.git_c_rules(r'C:\Users\a\wk\K')[0], 'git -C C:/Users/a/wk/K status:*')

    def test_run_prompt_names_the_git_c_forms(self):
        text = daemon.RUN_PROMPT.format(identity=ME, ids='#1', repo='/repo', tools='/repo', mailbox='mb',
                                        limits='x', never='y', gitc='/repo', pull='', py='python3',
                                        config='/c/pc-claude.json')
        self.assertIn('git -C /repo <status|log|diff|show|branch|fetch|worktree list|worktree add>', text)
        self.assertIn('`python3 tools/consented.py --consent N --config /c/pc-claude.json`', text)
        self.assertIn('`git -C` into a worktree is refused', text)

    def test_run_prompt_steps_are_numbered_in_order(self):
        for name in sorted(daemon.PROFILES):
            _, _, p = profile(name)
            text = daemon.run_prompt(ME, '#1', p)
            steps = [int(l[0]) for l in text.splitlines() if len(l) > 1 and l[0].isdigit() and l[1] == '.']
            self.assertEqual(steps, [1, 2, 3, 4, 5], name)
            self.assertIn('3. What still applies' if name.endswith('hub') else '3. Never deploy', text)

    def test_rule_paths_for_windows_and_posix(self):
        self.assertEqual(daemon.rule_path(r'C:\Users\a\wk\K'), '//c/Users/a/wk/K')
        self.assertEqual(daemon.rule_path('/home/a/wk/K'), '//home/a/wk/K')

    def test_run_argv_carries_both_lists(self):
        _, _, p = profile('workstation', 'windows', 'pc-claude')
        argv = daemon.run_argv('prompt', p, Path('/repo'), 'c.json')
        self.assertEqual(argv[1:5], ['-p', 'prompt', '--permission-mode', 'dontAsk'])
        self.assertIn('Bash(git push:*)', argv[argv.index('--disallowedTools'):])
        self.assertIn('Edit(//repo/.claude/worktrees/**)', argv[argv.index('--allowedTools'):])


def foreign(identity, tools, work, system):
    config = (tools.rstrip('/') + '/build/agent-mailbox/%s.json') % identity
    p = daemon.load_profile(work, config, identity, system=system, tools=tools)
    return daemon.allowed_tools(work, config, p), p['deny'], p


FOREIGN = [('pc-workbench', 'C:/Users/alanl/wk/KSPKontroller', 'C:/Users/alanl/wk/decompilation/ksp-workbench',
            'windows'),
           ('pc-redux', 'C:/Users/alanl/wk/KSPKontroller', 'C:/Users/alanl/wk/KSP2_decompilation', 'windows'),
           ('mac-workbench', '/Users/alan/wk/KSPKontroller', '/Users/alan/wk/ksp-workbench', 'macos')]


class ForeignRepoTest(unittest.TestCase):
    def test_foreign_repo_rules_point_to_the_work_repo_and_the_mailbox_to_the_tools_home(self):
        for identity, tools, work, system in FOREIGN:
            allowed, denied, p = foreign(identity, tools, work, system)
            self.assertEqual(p['name'], 'foreign', identity)
            py = tools + '/build/venv/Scripts/python.exe' if system == 'windows' else 'python3'
            mailbox = '%s %s/tools/agent_mailbox.py --config %s/build/agent-mailbox/%s.json' % (py, tools, tools,
                                                                                               identity)
            self.assertEqual(p['mailbox'], mailbox)
            self.assertIn('Edit(%s/.claude/worktrees/**)' % daemon.rule_path(work), allowed)
            self.assertFalse(any(r.startswith('Edit(') and 'KSPKontroller' in r for r in allowed), identity)
            for command in (mailbox + ' pending', mailbox + ' send --to pc-claude --id x --text RESULT',
                            'git -C %s status' % work, 'git -C %s log -3' % work, 'git status', 'git diff main'):
                self.assertTrue(allows(allowed, denied, command), (identity, command))
            for command in FORBIDDEN + [
                    'git -C %s push' % work, 'git -C %s pull --ff-only' % work, 'git pull --ff-only',
                    'git -C %s status' % tools, 'git -C %s/.claude/worktrees/x status' % work,
                    py + ' -m unittest discover', 'python3 -m pytest', py + ' tools/agent_mailbox.py --config x pending',
                    '%s %s/tools/agent_daemon_install.py --identity %s install' % (py, tools, identity),
                    'dotnet build', 'make', 'git commit -m x']:
                self.assertFalse(allows(allowed, denied, command), (identity, command))
            self.assertIn('Read(%s/build/agent-mailbox/*.json)' % daemon.rule_path(tools), denied)
            self.assertIn('Read(%s/build/agent-mailbox/*.json)' % daemon.rule_path(work), denied)
            prompt = daemon.run_prompt(identity, '#1', p)
            self.assertIn('Work in %s.' % work, prompt)
            self.assertIn('Read %s/CLAUDE.md' % tools, prompt)
            self.assertIn('`%s pending`' % mailbox, prompt)
            self.assertNotIn(' tools/agent_mailbox.py', prompt)
            self.assertIn('git -C %s <status' % work, prompt)

    def test_tests_only_when_the_repo_declares_them(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            tools = '/Users/alan/wk/KSPKontroller'
            allowed, denied, p = foreign('mac-workbench', tools, work, 'macos')
            self.assertFalse(allows(allowed, denied, 'python3 -m unittest discover tests'))
            self.assertIsNone(p['profile_file'])
            (work / '.claude').mkdir()
            (work / '.claude' / 'agent-daemon.json').write_text(json.dumps(
                {'allow': ['python3 -m unittest discover tests:*'], 'deny': ['Bash(./deploy.sh:*)']}), encoding='utf-8')
            allowed, denied, p = foreign('mac-workbench', tools, work, 'macos')
            self.assertTrue(allows(allowed, denied, 'python3 -m unittest discover tests -v'))
            self.assertFalse(allows(allowed, denied, './deploy.sh'))
            self.assertTrue(p['profile_file'].endswith('agent-daemon.json'))
            for rule in daemon.BASE_DENY:
                self.assertIn(rule, denied)

    def test_same_repo_keeps_the_identity_default(self):
        self.assertEqual(daemon.load_profile('/repo', 'c.json', 'pc-claude', tools='/repo/')['name'], 'workstation')
        self.assertEqual(daemon.load_profile('C:/K', 'c.json', 'pc-claude', tools=r'c:\K')['name'], 'workstation')
        self.assertEqual(daemon.load_profile('/repo', 'c.json', 'pi-claude')['name'], 'pi')

    def test_run_uses_the_work_repo_as_cwd_and_the_tools_home_for_the_mailbox(self):
        with tempfile.TemporaryDirectory() as d:
            tools, work = Path(d) / 'tools', Path(d) / 'work'
            (tools / 'build' / 'agent-mailbox').mkdir(parents=True)
            work.mkdir()
            config = tools / 'build' / 'agent-mailbox' / 'pc-workbench.json'
            config.write_text(json.dumps({'peer': 'pc-workbench'}), encoding='utf-8')
            calls = []

            def fake_run(argv, **kw):
                calls.append((argv, kw.get('cwd')))
                if 'stdout' in kw and hasattr(kw['stdout'], 'write'):
                    kw['stdout'].write('SUMMARY: ok\n')
                return subprocess.CompletedProcess(argv, 0, '', '')

            old = (daemon.TOOLS, daemon.WORK, daemon.MAILBOX)
            cwd = os.getcwd()
            os.chdir(d)  # a real config in the checkout's build/agent-mailbox must not win
            try:
                with mock.patch.object(daemon, 'run', side_effect=lambda args: None):
                    daemon.main(['--tools-dir', str(tools), '--repo', str(work), '--config',
                                 'build/agent-mailbox/pc-workbench.json', 'run'])
                self.assertEqual((daemon.TOOLS, daemon.WORK), (tools, work))
                self.assertEqual(daemon.MAILBOX, tools / 'tools' / 'agent_mailbox.py')
                self.assertEqual(daemon.resolve_config('build/agent-mailbox/pc-workbench.json'), config.resolve())
                p = daemon.load_profile(work, config, 'pc-workbench', tools=tools, system='windows')
                f = daemon.files(config)
                with mock.patch.object(daemon.subprocess, 'run', side_effect=fake_run), \
                        mock.patch.object(daemon, 'record_health'), mock.patch.object(daemon, 'log'):
                    daemon.launch(config, 'pc-workbench', [msg('m1', recipient='pc-workbench')], f, {}, p)
                    daemon.mailbox(config, 'pending')
                self.assertEqual(calls[0][1], work)  # claude -p runs in the work repo
                self.assertIn('Edit(%s/**)' % daemon.rule_path(work / '.claude' / 'worktrees'), calls[0][0])
                self.assertEqual(calls[1][1], tools)  # the mailbox client runs from the tools home
                self.assertEqual(calls[1][0][1], str(tools / 'tools' / 'agent_mailbox.py'))
            finally:
                os.chdir(cwd)
                daemon.TOOLS, daemon.WORK, daemon.MAILBOX = old

    def test_a_config_in_the_work_repo_is_found_after_the_tools_home(self):
        with tempfile.TemporaryDirectory() as d:
            tools, work = Path(d) / 'tools', Path(d) / 'work'
            (work / 'build' / 'agent-mailbox').mkdir(parents=True)
            tools.mkdir()
            config = work / 'build' / 'agent-mailbox' / 'mac-workbench.json'
            config.write_text('{}', encoding='utf-8')
            old = (daemon.TOOLS, daemon.WORK)
            cwd = os.getcwd()
            os.chdir(d)  # a real config in the checkout's build/agent-mailbox must not win
            try:
                daemon.TOOLS, daemon.WORK = tools, work
                self.assertEqual(daemon.resolve_config('build/agent-mailbox/mac-workbench.json'), config.resolve())
            finally:
                os.chdir(cwd)
                daemon.TOOLS, daemon.WORK = old


class PiPriorityTest(unittest.TestCase):
    """User, 2026-12-05: on the Pi ksphmi and its services come first; the agents, the mailbox server and the
    simulator yield (settings a user unit may take without root)."""

    def test_background_units_yield_to_the_hmi(self):
        for name in ('agent-daemon@.service', 'agent-mailbox.service', 'kspsim-web.service'):
            text = (Path(__file__).resolve().parent / 'systemd' / name).read_text(encoding='utf-8')
            unit = dict(l.split('=', 1) for l in text.splitlines() if l and not l.startswith(('#', '[')))
            with self.subTest(name):
                self.assertTrue(10 <= int(unit['Nice']) <= 15)
                self.assertEqual(unit['IOSchedulingClass'], 'idle')
                self.assertLessEqual(int(unit['CPUWeight']), 20)
                self.assertLessEqual(int(unit['IOWeight']), 20)
                self.assertGreaterEqual(int(unit['OOMScoreAdjust']), 500)


class InstallerTest(unittest.TestCase):
    def dry(self, system, action='install', identity='pc-claude', repo=None, tools=None, extra=()):
        out = []
        with mock.patch('builtins.print', side_effect=lambda *a, **k: out.append(' '.join(map(str, a)))), \
                mock.patch.object(installer, 'apply', side_effect=AssertionError('dry run applied')), \
                mock.patch.object(installer.subprocess, 'run', side_effect=AssertionError('dry run ran')):
            argv = ['--identity', identity, '--os', system, action, '--dry-run']
            if repo:
                argv[0:0] = ['--repo', repo]
            if tools:
                argv[0:0] = ['--tools-dir', tools]
            argv[0:0] = list(extra)
            self.assertEqual(installer.main(argv), 0)
        return '\n'.join(out)

    def test_linux_keeps_the_systemd_unit(self):
        plan = installer.make_plan('linux', 'pi-claude', '/home/pi/dev/ksp1/KSPKontroller', '/home/pi')
        self.assertEqual([p for p, _ in plan['files']], ['/home/pi/.local/lib/agent-daemon/agent_daemon.py',
                                                         '/home/pi/.config/systemd/user/agent-daemon@.service'])
        unit = plan['files'][1][1]
        self.assertEqual(unit, installer.UNIT_TEMPLATE.read_text(encoding='utf-8'))  # universal newlines: LF
        self.assertIn('\nRestart=on-failure\n', unit)  # a crashed listener comes back
        text = self.dry('linux', identity='pi-claude', tools='/home/pi/dev/ksp1/KSPKontroller')
        self.assertIn('ExecStart=/usr/bin/python3 %h/.local/lib/agent-daemon/agent_daemon.py', text)
        self.assertNotIn('.service.d', text.split('run systemctl')[0])  # Pi: tools home = work repo, no drop-in
        self.assertIn('run systemctl --user enable --now agent-daemon@pi-claude.service', text)
        self.assertIn('copy /home/pi/dev/ksp1/KSPKontroller/tools/agent_daemon.py -> ', text)
        self.assertIn('disable --now agent-daemon@pi-claude.service', self.dry('linux', 'uninstall', 'pi-claude'))

    def test_macos_launch_agent(self):
        plan = installer.make_plan('macos', 'mac-claude', '/Users/a/wk/KSPKontroller', '/Users/a', uid=501)
        path, plist = plan['files'][0]
        self.assertEqual(path, '/Users/a/Library/LaunchAgents/com.kspkontroller.agent-daemon.mac-claude.plist')
        data = plistlib.loads(plist.encode('utf-8'))
        self.assertEqual(data['ProgramArguments'][1:4], ['/Users/a/wk/KSPKontroller/tools/agent_daemon.py',
                                                         '--config',
                                                         '/Users/a/wk/KSPKontroller/build/agent-mailbox/mac-claude.json'])
        self.assertTrue(data['RunAtLoad'])
        self.assertEqual(data['KeepAlive'], {'SuccessfulExit': False})
        self.assertEqual(plan['install'], [['launchctl', 'bootstrap', 'gui/501', path]])
        text = self.dry('macos', 'uninstall', 'mac-claude', tools='/Users/a/wk/KSPKontroller')
        self.assertIn('launchctl bootout gui/501/com.kspkontroller.agent-daemon.mac-claude', text)

    def test_windows_scheduled_task(self):
        repo = r'C:\Users\a\wk\KSPKontroller'
        plan = installer.make_plan('windows', 'pc-claude', repo, '', user='HOST\\a')
        path, (encoding, task) = plan['files'][0]
        self.assertEqual(encoding, 'utf-16')
        self.assertIn(r'build\agent-mailbox\pc-claude.daemon\task.xml', path)
        for piece in ('<LogonTrigger>', '<RestartOnFailure>', '<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>',
                      r'C:\Users\a\wk\KSPKontroller\build\venv\Scripts\pythonw.exe', '--log "',
                      r'build\agent-mailbox\pc-claude.json', '<UserId>HOST\\a</UserId>'):
            self.assertIn(piece, task)
        minidom.parseString(task.replace('encoding="UTF-16"', 'encoding="UTF-8"').encode('utf-8'))
        self.assertEqual(plan['install'][0][:4], ['schtasks', '/Create', '/TN', r'\KSPKontroller\agent-daemon-pc-claude'])
        text = self.dry('windows', 'uninstall', 'pc-claude', tools=repo)
        self.assertIn(r'schtasks /Delete /TN \KSPKontroller\agent-daemon-pc-claude /F', text)

    def test_pc_workbench_runs_in_its_repo_with_kspkontroller_tools(self):
        tools, work = r'C:\Users\alanl\wk\KSPKontroller', 'C:/Users/alanl/wk/decompilation/ksp-workbench'
        text = self.dry('windows', identity='pc-workbench', repo=work, tools='C:/Users/alanl/wk/KSPKontroller')
        for piece in (r'<Command>C:\Users\alanl\wk\KSPKontroller\build\venv\Scripts\pythonw.exe</Command>',
                      r'"C:\Users\alanl\wk\KSPKontroller\tools\agent_daemon.py" --config '
                      r'"C:\Users\alanl\wk\KSPKontroller\build\agent-mailbox\pc-workbench.json" '
                      r'--repo "C:\Users\alanl\wk\decompilation\ksp-workbench" run --log',
                      r'<WorkingDirectory>C:\Users\alanl\wk\decompilation\ksp-workbench</WorkingDirectory>',
                      tools + r'\build\agent-mailbox\pc-workbench.daemon\daemon.log',
                      tools + r'\build\agent-mailbox\pc-workbench.daemon\task.xml'):
            self.assertIn(piece, text)
        self.assertNotIn(r'ksp-workbench\build', text)
        self.assertNotIn(r'ksp-workbench\tools', text)

    def test_pc_redux_and_a_custom_config(self):
        plan = installer.make_plan('windows', 'pc-redux', r'C:\Users\alanl\wk\KSPKontroller', '', user='H\a',
                                   work='C:/Users/alanl/wk/KSP2_decompilation')
        task = plan['files'][0][1][1]
        self.assertIn(r'<WorkingDirectory>C:\Users\alanl\wk\KSP2_decompilation</WorkingDirectory>', task)
        self.assertIn(r'--repo "C:\Users\alanl\wk\KSP2_decompilation"', task)
        self.assertIn(r'KSPKontroller\build\agent-mailbox\pc-redux.json', task)
        same = installer.make_plan('windows', 'pc-claude', r'C:\K', '', user='H\a')
        self.assertNotIn('--repo', same['files'][0][1][1])  # tools home = work repo: today's arguments

    def test_mac_workbench_plist(self):
        text = self.dry('macos', identity='mac-workbench', repo='/Users/alan/wk/ksp-workbench',
                        tools='/Users/alan/wk/KSPKontroller')
        plan = installer.make_plan('macos', 'mac-workbench', '/Users/alan/wk/KSPKontroller', '/Users/alan', uid=501,
                                   work='/Users/alan/wk/ksp-workbench')
        data = plistlib.loads(plan['files'][0][1].encode('utf-8'))
        self.assertEqual(data['ProgramArguments'][1:], [
            '/Users/alan/wk/KSPKontroller/tools/agent_daemon.py', '--config',
            '/Users/alan/wk/KSPKontroller/build/agent-mailbox/mac-workbench.json', '--repo',
            '/Users/alan/wk/ksp-workbench', 'run'])
        self.assertEqual(data['WorkingDirectory'], '/Users/alan/wk/ksp-workbench')
        self.assertEqual(data['EnvironmentVariables']['AGENT_DAEMON_REPO'], '/Users/alan/wk/KSPKontroller')
        self.assertEqual(data['EnvironmentVariables']['AGENT_DAEMON_WORK_REPO'], '/Users/alan/wk/ksp-workbench')
        self.assertEqual(data['StandardOutPath'],
                         '/Users/alan/wk/KSPKontroller/build/agent-mailbox/mac-workbench.daemon/daemon.log')
        self.assertIn('tools home: /Users/alan/wk/KSPKontroller', text)
        self.assertIn('work repo:  /Users/alan/wk/ksp-workbench', text)


    def test_no_fixed_repo_is_needed_and_repo_stays_accepted(self):
        text = self.dry('linux', identity='pi-claude', tools='/home/pi/dev/ksp1/KSPKontroller')
        self.assertNotIn('--repo', text)
        self.assertNotIn('AGENT_DAEMON_WORK_REPO', text)
        text = self.dry('linux', identity='pi-x', repo='/home/pi/wk/other', tools='/home/pi/dev/ksp1/KSPKontroller')
        self.assertIn('--repo /home/pi/wk/other', text)
        tools, work = '/t', '/w'
        found = lambda *paths: (lambda p: p in paths)
        both = found('/s/mac-claude.json', '/t/build/agent-mailbox/mac-claude.json')
        path, source = installer.resolve_config('macos', 'mac-claude', tools, work, exists=both, state='/s')
        self.assertEqual((str(path), source), ('/s/mac-claude.json', 'state dir'))
        path, source = installer.resolve_config('macos', 'mac-claude', tools, work, exists=found(), state='/s')
        self.assertEqual((str(path), source[:10]), ('/t/build/agent-mailbox/mac-claude.json', 'none found'))

    def test_config_resolution_order(self):
        tools, work = '/t', '/w'
        found = lambda *paths: (lambda p: p in paths)
        cfg = lambda exists, option=None: installer.resolve_config('macos', 'mac-workbench', tools, work, option,
                                                                   exists=exists)
        self.assertEqual(cfg(found(), '/x/c.json'), (installer.PurePosixPath('/x/c.json'), '--config'))
        both = found('/t/build/agent-mailbox/mac-workbench.json', '/w/build/agent-mailbox/mac-workbench.json')
        self.assertEqual(cfg(both)[1], 'tools home')
        path, source = cfg(found('/w/build/agent-mailbox/mac-workbench.json'))
        self.assertEqual((str(path), source), ('/w/build/agent-mailbox/mac-workbench.json', 'work repo'))
        self.assertTrue(cfg(found())[1].startswith('none found'))
        plan = installer.make_plan('macos', 'mac-workbench', tools, '/Users/alan', uid=501, work=work,
                                   config=str(path))
        data = plistlib.loads(plan['files'][0][1].encode('utf-8'))
        self.assertIn('/w/build/agent-mailbox/mac-workbench.json', data['ProgramArguments'])
        self.assertEqual(data['StandardOutPath'], '/w/build/agent-mailbox/mac-workbench.daemon/daemon.log')

    def test_linux_work_repo_goes_into_the_identity_drop_in(self):
        plan = installer.make_plan('linux', 'pi-claude', '/home/pi/wk/KSPKontroller', '/home/pi')
        self.assertEqual(len(plan['files']), 2)
        plan = installer.make_plan('linux', 'pi-x', '/home/pi/wk/KSPKontroller', '/home/pi', work='/home/pi/wk/other')
        path, dropin = plan['files'][2]
        self.assertEqual(path, '/home/pi/.config/systemd/user/agent-daemon@pi-x.service.d/work-repo.conf')
        for piece in ('WorkingDirectory=/home/pi/wk/other', 'Environment=AGENT_DAEMON_WORK_REPO=/home/pi/wk/other',
                      'Environment=AGENT_DAEMON_REPO=/home/pi/wk/KSPKontroller', '\nExecStart=\n',
                      '--repo /home/pi/wk/other run\n'):
            self.assertIn(piece, dropin)
        self.assertIn(path, plan['remove'])

    def test_a_real_install_refuses_missing_paths(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d) / 'work'
            work.mkdir()
            err = io.StringIO()
            with mock.patch.object(installer, 'apply', side_effect=AssertionError('applied')), \
                    contextlib.redirect_stderr(err):
                rc = installer.main(['--identity', 'pc-workbench', '--tools-dir', str(Path(d) / 'tools'),
                                     '--python', str(Path(d) / 'nopython'), '--repo', str(work), 'install'])
            self.assertEqual(rc, 2)
            for what in ('python', 'daemon', 'mailbox client', 'config'):
                self.assertIn('refusing to install: %s ' % what, err.getvalue())
            self.assertNotIn('work repo', err.getvalue())
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(installer.main(['--identity', 'pc-workbench', '--tools-dir', str(Path(d) / 'tools'),
                                                 '--repo', str(work), 'install', '--dry-run']), 0)
            self.assertIn('missing: config ', out.getvalue())
            self.assertIn('none found', out.getvalue())

    def test_a_real_install_proceeds_when_every_path_exists(self):
        with tempfile.TemporaryDirectory() as d:
            tools = Path(d) / 'tools'
            for rel in ('tools/agent_daemon.py', 'tools/agent_mailbox.py', 'build/agent-mailbox/x-y.json'):
                (tools / rel).parent.mkdir(parents=True, exist_ok=True)
                (tools / rel).write_text('', encoding='utf-8')
            python = tools / 'py.exe'
            python.write_text('', encoding='utf-8')
            with mock.patch.object(installer, 'apply', return_value=0) as applied:
                self.assertEqual(installer.main(['--identity', 'x-y', '--tools-dir', str(tools), '--python',
                                                 str(python), 'install']), 0)
            applied.assert_called_once()

    def test_a_real_install_for_another_os_is_refused(self):
        other = 'macos' if installer.platform_name() != 'macos' else 'windows'
        with self.assertRaises(SystemExit), mock.patch('sys.stderr'):
            installer.main(['--identity', 'pc-claude', '--os', other, 'install'])


class HomePointerTest(unittest.TestCase):
    """<identity>.home.json (written by agent_mailbox.py claim) picks the run's worktree before each run."""
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        self.config = self.root / 'pc-claude.json'
        self.config.write_text(json.dumps({'peer': 'pc-claude'}), encoding='utf-8')
        self.f = daemon.files(self.config)
        self.mb = mock.Mock()

    def tearDown(self):
        self.dir.cleanup()

    def home(self, worktree):
        daemon.write_json(daemon.home_file(self.config), {'identity': 'pc-claude', 'worktree': str(worktree)})

    def cycle(self, items, profile_for=None):
        ok = subprocess.CompletedProcess([], 0, '', '')
        with mock.patch.object(daemon, 'mailbox', return_value=ok), \
                mock.patch.object(daemon, 'pending', return_value=(self.mb, {}, items)), \
                mock.patch.object(daemon, 'launch') as launch, \
                mock.patch.object(daemon, 'send', return_value=True) as send, \
                mock.patch.object(daemon, 'local_notify', return_value=True) as notify, \
                mock.patch.object(daemon, 'log'):
            self.assertTrue(daemon.cycle(self.config, 'pc-claude', self.f, {'name': 'workstation'}, profile_for))
        return launch, send, notify

    def test_without_a_home_pointer_the_work_repo_applies(self):
        launch, _, _ = self.cycle([msg('a', recipient='pc-claude')])
        self.assertIsNone(launch.call_args[0][6])  # launch falls back to WORK

    def test_the_home_worktree_is_the_runs_cwd_and_allowlist_root(self):
        work = self.root / 'wt'
        work.mkdir()
        self.home(work)
        launch, send, _ = self.cycle([msg('a', recipient='pc-claude')], profile_for=lambda w: {'name': 'for', 'w': w})
        args = launch.call_args[0]
        self.assertEqual((args[5], args[6]), ({'name': 'for', 'w': work}, work))
        send.assert_not_called()

    def test_a_missing_worktree_means_no_run_and_one_unhealthy_info(self):
        self.home(self.root / 'gone')
        launch, send, notify = self.cycle([msg('a', recipient='pc-claude')])
        launch.assert_not_called()
        self.assertEqual(send.call_count, 1)
        to, message_id, text = send.call_args[0][1:]
        self.assertEqual(to, 'all')
        self.assertTrue(message_id.startswith('daemon-home-missing-pc-claude-'))
        self.assertIn('unhealthy', text)
        self.assertIn(str(self.root / 'gone'), text)
        notify.assert_called_once()
        launch, send, notify = self.cycle([msg('a', recipient='pc-claude')])  # reported once per worktree
        launch.assert_not_called()
        send.assert_not_called()
        (self.root / 'gone').mkdir()  # the worktree is back (or a new claim): runs resume, flag cleared
        launch, _, _ = self.cycle([msg('a', recipient='pc-claude')])
        launch.assert_called_once()
        self.assertNotIn('home_missing', daemon.read_json(self.f['state'], {}))

    def test_headless_runs_get_agent_daemon_run(self):
        work = self.root / 'wt'
        work.mkdir()
        seen = {}

        def fake_run(argv, **kw):
            seen.update(cwd=kw.get('cwd'), env=kw.get('env'))
            kw['stdout'].write('SUMMARY: ok\n')
            return subprocess.CompletedProcess(argv, 0, '', '')

        p = daemon.load_profile(work, self.config, 'pc-claude', tools=work)
        with mock.patch.object(daemon.subprocess, 'run', side_effect=fake_run), \
                mock.patch.object(daemon, 'record_health'), mock.patch.object(daemon, 'log'):
            daemon.launch(self.config, 'pc-claude', [msg('m1', recipient='pc-claude')], self.f, {}, p, work)
        self.assertEqual((seen['cwd'], seen['env']['AGENT_DAEMON_RUN']), (work, '1'))

    def test_config_is_found_in_the_state_dir_first(self):
        state, tools = self.root / 'state', self.root / 'tools'
        (tools / 'build' / 'agent-mailbox').mkdir(parents=True)
        (tools / 'build' / 'agent-mailbox' / 'pc-claude.json').write_text('{}', encoding='utf-8')
        old, cwd = (daemon.TOOLS, daemon.WORK), os.getcwd()
        os.chdir(self.root)
        try:
            daemon.TOOLS = daemon.WORK = tools
            with mock.patch.dict(os.environ, {'AGENT_BUS_STATE': str(state)}):
                self.assertEqual(daemon.resolve_config('build/agent-mailbox/pc-claude.json'),
                                 (tools / 'build' / 'agent-mailbox' / 'pc-claude.json').resolve())  # fallback
                state.mkdir()
                (state / 'pc-claude.json').write_text('{}', encoding='utf-8')
                self.assertEqual(daemon.resolve_config('build/agent-mailbox/pc-claude.json'),
                                 (state / 'pc-claude.json').resolve())
        finally:
            os.chdir(cwd)
            daemon.TOOLS, daemon.WORK = old


class HubTest(unittest.TestCase):
    """The machine hub (hubs.rst, in force since 2026-12-05): one identity per machine at the workspace root, with the
    standing OK for hubs (agent-bus-handbook rules 3-4, user 2026-12-05)."""
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name) / 'dev'
        self.tools = self.root / 'ksp1' / 'KSPKontroller'
        self.handbook = self.root / 'agents' / 'agent-bus-handbook'
        for repo in (self.tools, self.handbook):
            (repo / '.git').mkdir(parents=True)
        (self.handbook / '.git').rmdir()
        (self.handbook / '.git').write_text('gitdir: ../../.repo/projects/x.git\n', encoding='utf-8')  # repo tool
        (self.tools / '.claude' / 'worktrees' / 'w' / '.git').mkdir(parents=True)  # below a checkout: skipped
        (self.root / '.repo' / 'projects' / 'x' / '.git').mkdir(parents=True)
        (self.root / 'run' / 'agent-mailbox').mkdir(parents=True)
        self.config = self.root / 'run' / 'agent-mailbox' / 'pc-hub.json'
        self.config.write_text(json.dumps({'peer': 'pc-hub'}), encoding='utf-8')
        self.home = mock.patch('pathlib.Path.home', return_value=Path(self.dir.name) / 'home')
        self.home.start()

    def tearDown(self):
        self.home.stop()
        self.dir.cleanup()

    def hub(self, identity='pc-hub'):
        p = daemon.load_profile(self.root, self.config, identity, tools=self.tools, system='linux')
        return daemon.allowed_tools(self.root, self.config, p), p['deny'], p

    def test_hosts_match_the_mailbox(self):
        mailbox = load('agent_mailbox')  # the source of truth for mailbox hosts
        self.assertEqual(daemon.HOSTS, mailbox.HOSTS)
        self.assertEqual(installer.HOSTS, mailbox.HOSTS)

    def test_hub_identities(self):
        self.assertTrue(daemon.is_hub('pc-hub'))
        self.assertFalse(daemon.is_hub('pc-claude'))
        self.assertFalse(daemon.is_hub('ksp-hub'))  # not a host
        self.assertTrue(daemon.is_hub('alienware-hub'))  # fourth host (user decision 2026-12-13)
        self.assertFalse(daemon.is_hub('alienware-claude'))
        self.assertFalse(daemon.is_hub('foo-hub'))
        self.assertTrue(installer.is_hub('alienware-hub'))
        self.assertFalse(installer.is_hub('foo-hub'))
        self.assertEqual(daemon.default_profile('alienware-hub'), 'hub')
        self.assertEqual(daemon.default_profile('pi-hub'), 'pi-hub')
        self.assertEqual(daemon.default_profile('mac-hub', foreign=True), 'hub')
        self.assertEqual(daemon.workspace_repos(self.root), [self.handbook, self.tools])

    def test_hub_may_start_subagents_inside_the_same_allowlist(self):
        allowed, denied, p = self.hub()
        self.assertEqual(p['name'], 'hub')
        self.assertIn('Agent', allowed)
        self.assertNotIn('Agent', denied)
        t, h, r = (daemon.git_c_path(x) for x in (self.tools, self.handbook, self.root))
        for repo in (t, h):
            self.assertIn('Edit(%s/.claude/worktrees/**)' % daemon.rule_path(repo), allowed)
            for command in ('git -C %s status' % repo, 'git -C %s log -3' % repo,
                            'git -C %s worktree add .claude/worktrees/x -b agent/x main' % repo):
                self.assertTrue(allows(allowed, denied, command), command)
        self.assertEqual([r_ for r_ in allowed if r_.startswith('Edit(') and 'worktrees' not in r_],
                         ['Edit(//**/GameData/KSPSerialIO/**)'])  # never unrestricted edits, only our own mod
        self.assertTrue(allows(allowed, denied, 'python3 -m unittest discover -s %s/tools' % t))
        self.assertTrue(allows(allowed, denied, 'python3 %s/tools/verify.py --docs-only' % t))
        for command in FORBIDDEN + [
                'git -C %s status' % r, 'git commit -m x', 'git add x', 'make', 'cmake ..', 'rm -rf %s/run' % r,
                'sudo systemctl restart x', 'systemctl restart ssh', 'powershell -c x', 'taskkill /IM KSP_x64.exe',
                'cat %s/run/agent-mailbox/pc-hub.json' % r, 'pkill ksphmi', 'kill -9 1']:
            self.assertFalse(allows(allowed, denied, command), command)
        self.assertIn('Read(%s/run/agent-mailbox/*.json)' % daemon.rule_path(self.root), denied)
        self.assertIn('Edit(%s/run/**)' % daemon.rule_path(self.root), denied)
        prompt = daemon.run_prompt('pc-hub', '#1', p)
        self.assertIn('workspace root %s (not a git repo)' % r, prompt)
        self.assertIn('Read %s/CLAUDE.md (the hub' % r, prompt)
        self.assertIn('never `isolation: worktree`', prompt)
        self.assertIn('`python3 %s/tools/agent_mailbox.py --config %s pending`' % (t, daemon.git_c_path(self.config)),
                      prompt)
        argv = daemon.run_argv('x', p, self.root, self.config)
        self.assertIn('Agent', argv[argv.index('--allowedTools'):argv.index('--disallowedTools')])

    def test_standing_ok_allows_commit_merge_push_deploy_flash_and_services(self):
        allowed, denied, p = self.hub()
        t, h = daemon.git_c_path(self.tools), daemon.git_c_path(self.handbook)
        w = t + '/.claude/worktrees/w'
        for command in ('git -C %s pull --ff-only' % h, 'git -C %s merge --ff-only agent/x' % t,
                        'git -C %s push github main' % t, 'git -C %s push' % h, 'git -C %s add tools/x.py' % w,
                        'git -C %s commit -F %s/.claude/worktrees/w.msg' % (w, t), 'git -C %s diff main' % w,
                        'git -C %s worktree remove .claude/worktrees/w' % t,
                        '%s/ci deploy_hmi' % t, '%s/ci install_hmi' % t, '%s/ci upload_sketch COM5' % t,
                        '%s/ci deploy' % t, 'bash %s/ci test_hmi' % t, 'python3 %s/tools/verify.py' % t,
                        'python3 %s/tools/merge_agent.py agent/x' % t, 'python3 -m pytest -q tools',
                        'python3 %s/tools/agent_daemon_install.py --identity pc-hub install' % t,
                        'systemctl --user restart agent-daemon@pc-hub', 'launchctl kickstart -k gui/501/x',
                        '/mnt/c/Windows/System32/tasklist.exe /FI "IMAGENAME eq KSP_x64.exe"', 'pgrep -f KSP'):
            self.assertTrue(allows(allowed, denied, command), command)
        for command in ('git -C %s push --force github main' % t, 'git -C %s push -f' % t,
                        'git -C %s push github +main' % t, 'git -C %s push github --delete x' % t,
                        'git -C %s reset --hard' % t, 'git -C %s reset --hard' % w, 'git -C %s stash' % w,
                        'git -C %s rebase main' % t, 'git -C %s clean -fdx' % w, 'git -C %s checkout -- .' % w,
                        'git -C %s restore x' % w, 'git -C %s branch -D agent/x' % t,
                        'git -C %s worktree remove --force .claude/worktrees/w' % t,
                        'git -C %s commit -m "fix the reset timer"' % w,  # a denied word in -m: use -F
                        'git -C /elsewhere commit -m x', 'git -C /elsewhere push'):
            self.assertFalse(allows(allowed, denied, command), command)
        self.assertNotIn('Edit(//**/GameData/**)', denied)
        self.assertIn('Edit(//**/GameData/KSPSerialIO/**)', daemon.allowed_tools(self.root, self.config, p))
        prompt = daemon.run_prompt('pc-hub', '#1', p)
        for piece in ('standing OK for hubs', 'KSP must be closed before any GameData write',
                      'GameData/KSPSerialIO, never other mods', 'green before every commit and push',
                      'pi-deploy, ksp-gamedata, board-flash, push-main', 'never overlap deploys',
                      'INFO to all for every deploy, push or flash', 'a RESULT for every accepted REQUEST',
                      'Never print, commit or send tokens', 'never use sudo', 'Never reset --hard, stash',
                      'needs user'):
            self.assertIn(piece, prompt)
        self.assertNotIn('Never deploy', prompt)

    def test_no_rule_mixes_a_glob_with_the_prefix_marker(self):
        # Bash(git -C x/* status:*) never matched in pi-hub's headless runs: every git command in a worktree was refused
        for name in ('pi', 'workstation', 'foreign'):
            allowed, denied, _ = profile(name)
            self.assertEqual(mixed_rules(allowed + denied), [], name)
        for identity in ('pc-hub', 'pi-hub'):
            allowed, denied, _ = self.hub(identity)
            self.assertEqual(mixed_rules(allowed + denied), [], identity)
        self.assertEqual(mixed_rules(daemon.HUB_DENY + daemon.BASE_DENY), [])
        self.assertFalse(matches('Bash(git -C /r/* status:*)', 'git -C /r/w status'))  # what Claude Code does
        self.assertTrue(matches('Bash(git -C /r/* status *)', 'git -C /r/w status --short'))

    def test_worktree_git_matches_and_what_hides_in_the_glob_is_denied(self):
        allowed, denied, _ = self.hub('pi-hub')
        for repo in (daemon.git_c_path(self.tools), daemon.git_c_path(self.handbook)):
            w = repo + '/.claude/worktrees/fix-x'
            for command in ('git -C %s status' % w, 'git -C %s status --short' % w, 'git -C %s log --oneline -5' % w,
                            'git -C %s diff main...HEAD' % w, 'git -C %s show HEAD' % w, 'git -C %s add -A' % w,
                            'git -C %s add tools/config.py' % w, 'git -C %s commit -F %s.msg' % (w, w)):
                self.assertTrue(allows(allowed, denied, command), command)
            for command in ('git -C %s config core.hooksPath hooks status' % w,
                            'git -C %s -c core.hooksPath=hooks commit -F x' % w,
                            'git -C %s --exec-path=%s commit -F x' % (w, w), 'git -C %s tag -d v1 status' % w,
                            'git -C %s reset --hard HEAD~1 status' % w, 'git -C %s push --force origin x add' % w,
                            'git -C %s stash drop status' % w, 'git -C %s branch -D main status' % w):
                self.assertFalse(allows(allowed, denied, command), command)
            self.assertIn('Edit(%s/.claude/worktrees/**/.git)' % daemon.rule_path(repo), denied)

    def test_each_repo_ci_verify_is_allowed_by_absolute_path(self):
        (self.handbook / 'ci').write_text('#!/usr/bin/env bash\n', encoding='utf-8')
        allowed, denied, p = self.hub('pi-hub')
        h, t = daemon.git_c_path(self.handbook), daemon.git_c_path(self.tools)
        for command in ('%s/ci verify' % h, 'bash %s/ci verify' % h, '%s/ci verify' % t):
            self.assertTrue(allows(allowed, denied, command), command)
        for command in ('%s/ci sphinx' % h, '%s/ci setup' % h, './ci verify', 'bash ci verify'):
            self.assertFalse(allows(allowed, denied, command), command)
        self.assertIn('`<repo>/ci verify`', daemon.run_prompt('pi-hub', '#1', p))

    def test_legacy_profiles_keep_the_closed_allowlist(self):
        for name in ('pi', 'workstation', 'foreign'):
            allowed, denied, _ = profile(name)
            self.assertIn('Agent', denied)
            for rule in ('Bash(git -C * push*)', 'Bash(git -C * merge*)', 'Bash(./ci:*)', 'Bash(sudo:*)'):
                self.assertIn(rule, denied, (name, rule))
            for command in ('/repo/ci deploy_hmi', 'git -C /repo push', 'git -C /repo commit -m x',
                            'systemctl --user restart ksphmi'):
                self.assertFalse(allows(allowed, denied, command), (name, command))

    def test_subagent_types_that_change_the_permission_mode_are_denied(self):
        agents = self.handbook / '.claude' / 'agents'
        agents.mkdir(parents=True)
        (agents / 'loose.md').write_text('---\nname: loose-dev\npermissionMode: bypassPermissions\n---\nbody\n',
                                         encoding='utf-8')
        (agents / 'plain.md').write_text('---\nname: plain-dev\nmodel: inherit\n---\npermissionMode: x\n',
                                         encoding='utf-8')
        _, denied, _ = self.hub()
        self.assertIn('Agent(loose-dev)', denied)
        self.assertNotIn('Agent(plain-dev)', denied)  # only the frontmatter counts

    def test_pi_hub_keeps_the_pi_rules(self):
        allowed, denied, p = self.hub('pi-hub')
        self.assertEqual(p['name'], 'pi-hub')
        self.assertIn('Agent', allowed)
        t = daemon.git_c_path(self.tools)
        for command in ('systemctl --user restart agent-mailbox.service', 'systemctl --user restart ksphmi.service',
                        'journalctl _SYSTEMD_USER_UNIT=ksphmi.service -n 50', '%s/ci install_hmi' % t,
                        'git -C %s commit -F %s/.claude/worktrees/w.msg' % (t, t)):
            self.assertTrue(allows(allowed, denied, command), command)
        for command in FORBIDDEN + ['cmake ..', 'make -j4', 'sudo reboot', 'kill 1']:
            self.assertFalse(allows(allowed, denied, command), command)
        self.assertIn('Edit(%s/ksphmi/**)' % daemon.rule_path(Path.home()), denied)
        self.assertIn('never build hmi-cpp by hand', daemon.run_prompt('pi-hub', '#1', p))

    def test_workspace_option_sets_root_tools_home_and_config(self):
        old = (daemon.TOOLS, daemon.WORK, daemon.MAILBOX, daemon.WORKSPACE)
        cwd = os.getcwd()
        os.chdir(self.dir.name)
        env = {k: v for k, v in os.environ.items() if not k.startswith('AGENT_DAEMON_')}
        try:
            with mock.patch.dict(os.environ, env, clear=True), \
                    mock.patch.object(daemon, 'run', side_effect=lambda args: None):
                daemon.main(['--workspace', str(self.root), '--config', 'pc-hub.json', 'run'])
                self.assertEqual((daemon.WORK, daemon.WORKSPACE, daemon.TOOLS), (self.root, self.root, self.tools))
                self.assertEqual(daemon.MAILBOX, self.tools / 'tools' / 'agent_mailbox.py')
                self.assertEqual(daemon.resolve_config('pc-hub.json'), self.config.resolve())
                self.assertIsNone(daemon.check_mode('pc-hub'))
                self.assertIn('only for a machine hub', daemon.check_mode('pc-claude'))
                daemon.WORKSPACE = None
                self.assertIn('--workspace', daemon.check_mode('pc-hub'))
                with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                    daemon.main(['--workspace', str(self.root), '--repo', str(self.tools), '--config', 'x', 'run'])
        finally:
            os.chdir(cwd)
            daemon.TOOLS, daemon.WORK, daemon.MAILBOX, daemon.WORKSPACE = old

    def test_a_hub_ignores_home_pointers_and_runs_at_the_root(self):
        daemon.write_json(daemon.home_file(self.config), {'identity': 'pc-hub', 'worktree': str(self.root / 'gone')})
        f = daemon.files(self.config)
        ok = subprocess.CompletedProcess([], 0, '', '')
        old = daemon.WORKSPACE
        try:
            daemon.WORKSPACE = self.root
            with mock.patch.object(daemon, 'mailbox', return_value=ok), \
                    mock.patch.object(daemon, 'pending', return_value=(mock.Mock(), {}, [msg('a', recipient='pc-hub')])), \
                    mock.patch.object(daemon, 'launch') as launch, \
                    mock.patch.object(daemon, 'send', side_effect=AssertionError('no unhealthy INFO')), \
                    mock.patch.object(daemon, 'log'):
                self.assertTrue(daemon.cycle(self.config, 'pc-hub', f, {'name': 'hub'}))
            self.assertIsNone(launch.call_args[0][6])  # launch runs in WORK, the workspace root
        finally:
            daemon.WORKSPACE = old

    def dry(self, argv):
        out = []
        with mock.patch('builtins.print', side_effect=lambda *a, **k: out.append(' '.join(map(str, a)))), \
                mock.patch.object(installer, 'apply', side_effect=AssertionError('dry run applied')):
            self.assertEqual(installer.main(argv + ['install', '--dry-run']), 0)
        return '\n'.join(out)

    def test_installer_takes_the_workspace_root(self):
        text = self.dry(['--identity', 'pc-hub', '--os', 'linux', '--workspace', '/home/u/dev'])
        for piece in ('workspace:  /home/u/dev', 'config:     /home/u/dev/run/agent-mailbox/pc-hub.json',
                      'WorkingDirectory=/home/u/dev', 'Environment=AGENT_DAEMON_WORKSPACE=/home/u/dev',
                      'agent_daemon.py --config /home/u/dev/run/agent-mailbox/pc-hub.json --workspace /home/u/dev '
                      '--tools-dir /home/u/dev/ksp1/KSPKontroller run',
                      'run systemctl --user enable --now agent-daemon@pc-hub.service'):
            self.assertIn(piece, text)
        plan = installer.make_plan('macos', 'mac-hub', '/Users/alan/wk/devKSP/ksp1/KSPKontroller', '/Users/alan',
                                   uid=501, workspace='/Users/alan/wk/devKSP')
        data = plistlib.loads(plan['files'][0][1].encode('utf-8'))
        self.assertEqual(data['WorkingDirectory'], '/Users/alan/wk/devKSP')
        self.assertEqual(data['ProgramArguments'][2:7], [
            '--config', '/Users/alan/wk/devKSP/run/agent-mailbox/mac-hub.json', '--workspace',
            '/Users/alan/wk/devKSP', '--tools-dir'])
        for argv in (['--identity', 'pc-hub', '--os', 'linux'],  # a hub needs its root
                     ['--identity', 'pc-claude', '--os', 'linux', '--workspace', '/home/u/dev'],  # per-repo: unchanged
                     ['--identity', 'pc-hub', '--os', 'linux', '--workspace', '/home/u/dev', '--repo', '/x']):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                self.dry(argv)


if __name__ == '__main__':
    unittest.main()
