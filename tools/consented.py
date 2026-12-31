#!/usr/bin/env python3
"""Run one guarded action under a signed user consent (approved, not yet in force: agent-bus-handbook
docs/protocol/consent.rst). Stdlib only.

    python3 tools/consented.py --consent N [--config build/agent-mailbox/<identity>.json]

The wrapper re-checks CONSENT #N (verified, addressed to this identity, unexpired, unused, signature re-verified
with the enrolled public keys), validates its target strictly, checks every precondition it can, takes the locks,
then consumes the consent and runs the FIXED command template of its action with the target's values as argv
(never a shell string). An action whose preconditions it cannot verify itself prints ``needs user: ...`` and exits
3 WITHOUT consuming the consent. Last line: ``RESULT #<re> done under consent #N: <command>, exit <code>, <result>``.

Exit codes: 0 done, 1 refused or the command failed, 3 needs user (consent left unused), 4 a lock is busy."""
import argparse
import json
import platform
import re
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent  # the checkout the templates act on
sys.path.insert(0, str(Path(__file__).resolve().parent))
import agent_mailbox  # noqa: E402

REPO = 'KSPKontroller'  # this checkout's repo name unless .agent-bus.toml names another
NEEDS_USER, LOCK_BUSY = 3, 4
SHA = re.compile(r'^[0-9a-f]{40}$')
NAME = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,99}$')  # repo, remote
BRANCH = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._/-]{0,199}$')
REF = re.compile(r'^refs/heads/[A-Za-z0-9][A-Za-z0-9._/-]{0,199}$')
LOCK_TTL = {'push': 900, 'deploy_hmi': 3600, 'install_hmi': 3600, 'display_restart': 600}
# Actions whose preconditions this wrapper cannot verify: they always stay "needs user".
UNVERIFIABLE = {
    'gamedata': 'KSP closed on the writing PC, the ksp-gamedata lock, the ksp-workbench owner\'s "OK deploy" and the '
                'arbiter ledger: the handshake and the ledger cannot be checked by this wrapper',
    'flash': 'KSP closed, the board-flash lock and the ksp-workbench owner\'s "OK deploy": the handshake cannot be '
             'checked by this wrapper',
    'ksp_deploy': 'ksp-deploy (./ci.sh deploy) is the ksp-workbench repo\'s shared-install deploy with its own '
                  'arbiter ledger, not a template of this checkout',
    'install_service': 'a service install needs the host\'s service manager and the installer revision the target '
                       'names; the wrapper cannot verify the "sha of the installer" form or what the installer '
                       'changes',
    'boot': 'boot changes on the Pi need sudo and the user at the machine',
}


class NeedsUser(Exception):
    """A precondition this wrapper cannot verify or that does not hold: the consent stays unused."""


class Refused(Exception):
    """The consent or its target is invalid: nothing runs."""


def git(*args, root=None):
    proc = subprocess.run(['git', '-C', str(root or ROOT)] + list(args), capture_output=True, text=True)
    return proc.returncode, proc.stdout.strip()


def repo_name(root=None):
    try:
        found = agent_mailbox.identity_module().resolve(str(root or ROOT)).get('repo')
    except Exception:  # an unreadable .agent-bus.toml must not widen anything: the fixed name applies
        found = None
    return found or REPO


def on_pi():
    return platform.system() == 'Linux' and platform.machine() in ('aarch64', 'arm64')


def parse_target(action, target):
    """The target's values for an action with a template; Refused when it does not match the exact form."""
    def need(ok, form):
        if not ok:
            raise Refused('target %r is not of the form %s' % (target, form))
    if action == 'push':
        parts = target.split(':')
        need(len(parts) == 4, '<repo>:<remote>:<full sha>:refs/heads/<branch>')
        repo, remote, sha, ref = parts
        need(NAME.match(repo) and NAME.match(remote) and SHA.match(sha) and REF.match(ref) and '..' not in ref
             and not ref.endswith(('/', '.lock', '.')) and '//' not in ref,
             '<repo>:<remote>:<full sha>:refs/heads/<branch>')
        return dict(repo=repo, remote=remote, sha=sha, ref=ref)
    if action == 'merge':
        parts = target.split(':')
        need(len(parts) == 3 and parts[1].count('@') == 1, '<repo>:<branch>@<full sha>:<into>')
        branch, sha = parts[1].split('@')
        repo, into = parts[0], parts[2]
        need(NAME.match(repo) and BRANCH.match(branch) and BRANCH.match(into) and SHA.match(sha)
             and '..' not in branch + into, '<repo>:<branch>@<full sha>:<into>')
        return dict(repo=repo, branch=branch, sha=sha, into=into)
    if action in ('deploy_hmi', 'install_hmi'):
        need(target.count('@') == 1, '<repo>@<full sha>')
        repo, sha = target.split('@')
        need(NAME.match(repo) and SHA.match(sha), '<repo>@<full sha>')
        return dict(repo=repo, sha=sha)
    if action == 'display_restart':
        need(target == 'pi:ksphmi.service', 'pi:ksphmi.service')
        return dict(unit='ksphmi.service')
    raise NeedsUser(UNVERIFIABLE.get(action, 'no template for action %s' % action))


def clean_tree(root):
    rc, out = git('status', '--porcelain', '--untracked-files=no', root=root)
    if rc or out:
        raise NeedsUser('the checkout %s has uncommitted changes' % root)


def head_is(root, sha):
    rc, head = git('rev-parse', 'HEAD', root=root)
    if rc or head != sha:
        raise NeedsUser('HEAD of %s is %s, not the consented %s' % (root, head or '?', sha))


def plan(action, values, root=None):
    """Check the preconditions and return (argv, locks, info_to_all). NeedsUser when one cannot be verified."""
    root = Path(root or ROOT)
    if 'repo' in values and values['repo'] != repo_name(root):
        raise NeedsUser('target repo %s is not this checkout (%s)' % (values['repo'], repo_name(root)))
    if action == 'push':
        rc, remotes = git('remote', root=root)
        if rc or values['remote'] not in remotes.split():
            raise NeedsUser('remote %s is not configured in %s' % (values['remote'], root))
        if git('cat-file', '-e', values['sha'] + '^{commit}', root=root)[0]:
            raise NeedsUser('commit %s does not exist locally' % values['sha'])
        if git('check-ref-format', values['ref'], root=root)[0]:
            raise Refused('invalid ref %s' % values['ref'])
        locks = ['push-main'] if values['ref'] == 'refs/heads/main' else []
        return ['git', '-C', str(root), 'push', values['remote'], '%s:%s' % (values['sha'], values['ref'])], locks, False
    if action == 'merge':
        for name in (values['branch'], values['into']):
            if git('check-ref-format', 'refs/heads/' + name, root=root)[0]:
                raise Refused('invalid branch name %s' % name)
        rc, current = git('symbolic-ref', '--short', 'HEAD', root=root)
        if rc or current != values['into']:
            raise NeedsUser('the checkout %s is on %s, not %s' % (root, current or 'a detached HEAD', values['into']))
        rc, tip = git('rev-parse', '--verify', 'refs/heads/%s^{commit}' % values['branch'], root=root)
        if rc or tip != values['sha']:
            raise NeedsUser('branch %s is at %s, not the consented %s' % (values['branch'], tip or '?', values['sha']))
        clean_tree(root)
        return [sys.executable, str(root / 'tools' / 'merge_agent.py'), values['branch'], values['sha']], [], False
    if action == 'deploy_hmi':
        if on_pi():
            raise NeedsUser('deploy_hmi runs from the PC or the Mac; on the Pi the action is install_hmi')
        head_is(root, values['sha'])
        clean_tree(root)
        return ['bash', str(root / 'ci'), 'deploy_hmi'], ['pi-deploy'], True
    if action == 'install_hmi':
        if not on_pi():
            raise NeedsUser('install_hmi runs on the Pi itself')
        head_is(root, values['sha'])
        clean_tree(root)
        return ['bash', str(root / 'ci'), 'install_hmi'], ['pi-deploy'], True
    if action == 'display_restart':
        if not on_pi():
            raise NeedsUser('display_restart restarts ksphmi.service on the Pi itself')
        return ['systemctl', '--user', 'restart', 'ksphmi.service'], ['pi-deploy'], True
    raise NeedsUser(UNVERIFIABLE.get(action, 'no template for action %s' % action))


def outcome(action, values, root=None):
    """The resulting sha/ref, read back from git (never assumed)."""
    root = Path(root or ROOT)
    if action == 'push':
        rc, out = git('ls-remote', values['remote'], values['ref'], root=root)
        remote = out.split()[0] if not rc and out else '?'
        return remote == values['sha'], '%s %s = %s' % (values['remote'], values['ref'], remote)
    if action == 'merge':
        rc, parents = git('rev-list', '--parents', '-n', '1', 'HEAD', root=root)
        shas = parents.split()
        return len(shas) == 3 and shas[2] == values['sha'], '%s at %s' % (values['into'], shas[0] if shas else '?')
    if action in ('deploy_hmi', 'install_hmi'):
        return True, 'deployed %s' % values['sha']
    return True, values.get('unit', '')


def lock(config, config_path, action, name, ttl=None, reason=''):
    return agent_mailbox.agent_request(config, config_path, '/locks', dict(
        action=action, name=name, holder=config['peer'], ttl=ttl, reason=reason))


def load_config(path=None):
    """The identity's config: --config as given, else resolved as agent_mailbox resolves it."""
    args = argparse.Namespace(config=path, identity=None, command='consent')
    paths, _info = agent_mailbox.config_paths(args)
    if len(paths) != 1:
        raise Refused('several identities resolve: pass --config')
    config_path = Path(paths[0])
    return json.loads(config_path.read_text(encoding='utf-8')), config_path


def run(seq, config, config_path, root=None, runner=None):
    """Check, plan, lock, use, run. Returns the exit code; prints the RESULT line."""
    runner = runner or (lambda argv, cwd: subprocess.run(argv, cwd=cwd).returncode)
    root = Path(root or ROOT)
    try:
        record = agent_mailbox.consent_record(config, config_path, seq)
        payload = agent_mailbox.parse_consent(record.get('text'))[0]
        # Every check again, with the action and target the signed payload names (not anything typed here).
        payload = agent_mailbox.check_consent(config, config_path, seq, payload['action'], payload['target'])
    except (agent_mailbox.ConsentError, agent_mailbox.MailboxError) as error:
        print('CONSENT #%d refused: %s' % (seq, error))
        return 1
    action, target, re_seq = payload['action'], payload['target'], payload['re']
    try:
        values = parse_target(action, target)
        argv, locks, info = plan(action, values, root)
    except NeedsUser as error:
        print('RESULT #%d needs user: consent #%d (%s %s) left unused: %s' % (re_seq, seq, action, target, error))
        return NEEDS_USER
    except Refused as error:
        print('CONSENT #%d refused: %s' % (seq, error))
        return 1
    command = ' '.join(shlex.quote(part) for part in argv)
    reason = 'consent #%d: %s %s' % (seq, action, target)
    held = []
    try:
        for name in locks:
            try:
                lock(config, config_path, 'acquire', name, LOCK_TTL.get(action, 900), reason[:200])
            except agent_mailbox.MailboxError as error:
                print('RESULT #%d needs user: lock %s is busy (%s); consent #%d left unused' % (re_seq, name, error,
                                                                                               seq))
                return LOCK_BUSY
            held.append(name)
        try:
            agent_mailbox.use_consent(config, config_path, seq)
        except agent_mailbox.MailboxError as error:
            print('CONSENT #%d refused: %s' % (seq, error))
            return 1
        def tell(text):  # the consent is used by now: a mailbox failure must not stop the action or its RESULT
            try:
                agent_mailbox.send_message(config, config_path, 'all', text)
            except (agent_mailbox.MailboxError, OSError) as error:
                print('WARNING: INFO not sent: %s' % error, file=sys.stderr)
        if info:
            tell('INFO: %s starts %s under consent #%d (%s)' % (config['peer'], command, seq, target))
        code = runner(argv, str(root))
        ok, result = outcome(action, values, root)  # read back even after a failure: a merge may have landed
        if info:
            tell('INFO: %s finished %s under consent #%d: exit %d' % (config['peer'], command, seq, code))
        print('RESULT #%d %s under consent #%d: %s, exit %d, %s' % (
            re_seq, 'done' if code == 0 and ok else 'FAILED', seq, command, code, result))
        return 0 if code == 0 and ok else 1
    finally:
        for name in reversed(held):
            try:
                lock(config, config_path, 'release', name)
            except (agent_mailbox.MailboxError, OSError) as error:
                print('WARNING: could not release lock %s: %s' % (name, error), file=sys.stderr)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--consent', type=int, required=True, metavar='N', help='the CONSENT message number')
    parser.add_argument('--config', help='this identity\'s mailbox config (default: resolved like agent_mailbox)')
    args = parser.parse_args(argv)
    try:
        config, config_path = load_config(args.config)
        agent_mailbox.require_agent(config)
    except (Refused, OSError, ValueError) as error:
        print('CONSENT #%d refused: %s' % (args.consent, error))
        return 1
    return run(args.consent, config, config_path)


if __name__ == '__main__':
    sys.exit(main())
