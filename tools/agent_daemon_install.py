#!/usr/bin/env python3
"""Install or uninstall the mailbox listener (tools/agent_daemon.py) as a native per-user service.

One service per agent identity. Two places are kept apart:

* the **tools home** (``--tools-dir``, default the KSPKontroller checkout containing this script): Python (the
  venv on Windows), tools/agent_daemon.py, tools/agent_mailbox.py and usually build/agent-mailbox/<identity>.json;
* the **work repo**: since identity resolution the daemon takes it before each run from
  ``<identity>.home.json`` (written by ``agent_mailbox.py claim``), so a service needs no fixed ``--repo`` any
  more. ``--repo``/``--workdir`` stays accepted as the fallback for an identity without a home pointer (default
  the tools home): the service's working directory, the headless ``claude -p`` cwd and the root of its Edit and
  ``git -C`` rules (``foreign`` profile when it differs).

``--config`` is resolved in this order: the option, the per-machine state dir (``AGENT_BUS_STATE``,
``%APPDATA%\\agent-bus``, ``~/.config/agent-bus``; this OS only), ``<tools home>/build/agent-mailbox/<identity>.json``,
then ``<work repo>/build/agent-mailbox/<identity>.json``; the dry run shows which one was used. A real install
refuses when the python, the daemon, the mailbox client, the config or the work repo is missing.

* Linux / Pi: systemd user unit ``agent-daemon@<identity>.service`` (tools/systemd/agent-daemon@.service; the
  daemon is copied to ~/.local/lib/agent-daemon/ so a worktree change cannot alter a running listener). A work
  repo, config or python of its own goes into the identity's drop-in ``agent-daemon@<identity>.service.d/``.
* macOS: LaunchAgent ``~/Library/LaunchAgents/com.kspkontroller.agent-daemon.<identity>.plist`` (RunAtLoad,
  KeepAlive on failure), loaded with ``launchctl bootstrap gui/<uid>``.
* Windows: Task Scheduler task ``\\KSPKontroller\\agent-daemon-<identity>`` (at logon, restart on failure, no time
  limit) running the tools home's build/venv pythonw.exe, registered with ``schtasks /Create /XML``.

Always look first::

   python3 tools/agent_daemon_install.py --identity pi-hub --workspace ~/dev install --dry-run
   build/venv/Scripts/python.exe tools/agent_daemon_install.py --identity pc-workbench \\
       --repo C:/Users/alanl/wk/decompilation/ksp-workbench install --dry-run   # legacy per-repo identity
   python3 tools/agent_daemon_install.py --os macos --identity mac-workbench --repo /Users/alan/wk/devKSP/ksp1/ksp-workbench \\
       --tools-dir /Users/alan/wk/devKSP/ksp1/KSPKontroller \\
       --config /Users/alan/wk/devKSP/run/agent-mailbox/mac-workbench.json install --dry-run
   python3 tools/agent_daemon_install.py --identity mac-claude uninstall --dry-run   # retire a legacy unit

``--os`` renders another platform's service (for review); a real install only runs for the current platform.

Machine hub (approved 2026-11-22, in force since 2026-12-05; agent-bus-handbook docs/protocol/hubs.rst): ``--workspace ROOT``
replaces ``--repo`` for the one mailbox agent of a machine, ``<host>-hub``. The service's working directory is the
workspace root, the daemon gets ``--workspace ROOT``, the config defaults to ``<root>/run/agent-mailbox/<identity>.json``
(looked up first) and the tools home to ``<root>/ksp1/KSPKontroller``. A hub identity needs ``--workspace``; a per-repo
identity refuses it::

   python3 tools/agent_daemon_install.py --identity pc-hub --workspace ~/dev install --dry-run
   python3 tools/agent_daemon_install.py --os macos --identity mac-hub --workspace /Users/alan/wk/devKSP install --dry-run
"""

import argparse
import getpass
import os
from pathlib import Path, PureWindowsPath, PurePosixPath
import plistlib
import shutil
import subprocess
import sys
from xml.sax.saxutils import escape

HERE = Path(__file__).resolve().parent
UNIT_TEMPLATE = HERE / 'systemd' / 'agent-daemon@.service'
TASK_FOLDER = 'KSPKontroller'
DEFAULT_REPO = '~/wk/KSPKontroller'
WORKSPACE_TOOLS = ('ksp1', 'KSPKontroller')  # the tools home inside a repo workspace (ksp-manifest layout)
WORKSPACE_CONFIGS = ('run', 'agent-mailbox')
HOSTS = ('mac', 'pc', 'pi', 'alienware')  # as agent_mailbox.HOSTS (the source of truth; a test keeps them equal)


def is_hub(identity):
    return identity.endswith('-hub') and identity.split('-', 1)[0] in HOSTS


def workspace_config(system, workspace, identity):
    return pure(system)(workspace).joinpath(*WORKSPACE_CONFIGS) / (identity + '.json')


def state_dir():
    """The per-machine agent-bus state dir (as tools/agent_identity.state_dir)."""
    if os.environ.get('AGENT_BUS_STATE'):
        return os.path.expanduser(os.environ['AGENT_BUS_STATE'])
    if platform_name() == 'windows':
        return str(Path(os.environ.get('APPDATA') or Path.home() / 'AppData' / 'Roaming') / 'agent-bus')
    return str(Path.home() / '.config' / 'agent-bus')


def platform_name(value=None):
    value = value or sys.platform
    if value in ('windows', 'macos', 'linux'):
        return value
    return 'windows' if value.startswith('win') else 'macos' if value == 'darwin' else 'linux'


def label(identity):
    return 'com.kspkontroller.agent-daemon.' + identity


def task_name(identity):
    return '\\%s\\agent-daemon-%s' % (TASK_FOLDER, identity)


def pure(system):
    return PureWindowsPath if system == 'windows' else PurePosixPath


def config_candidates(system, identity, tools, work, state=None, workspace=None):
    p = pure(system)
    seen, out = set(), []
    if workspace:
        out.append(('workspace', workspace_config(system, workspace, identity)))
        seen.add(out[0][1])
    if state:
        out.append(('state dir', p(state) / (identity + '.json')))
        seen.add(out[-1][1])
    for where, base in (('tools home', tools), ('work repo', work)):
        path = p(base) / 'build' / 'agent-mailbox' / (identity + '.json')
        if path not in seen:
            seen.add(path)
            out.append((where, path))
    return out


def resolve_config(system, identity, tools, work, config=None, exists=os.path.exists, state=None, workspace=None):
    """(path, source): the option, then a hub's <workspace>/run/agent-mailbox, the state dir (when given), the tools
    home, the work repo; the tools home's (a hub: the workspace's) path when none exists (the install then refuses,
    a dry run says so)."""
    if config:
        return pure(system)(config), '--config'
    candidates = config_candidates(system, identity, tools, work, state, workspace)
    for where, path in candidates:
        if exists(str(path)):
            return path, where
    default = 'workspace' if workspace else 'tools home'
    return next(path for where, path in candidates if where == default), 'none found (default: %s)' % default


def daemon_args(config, work, tools, system, workspace=None):
    """agent_daemon.py arguments after the script: the work repo is explicit whenever it is not the tools home;
    a hub gets --workspace (and its tools home) instead."""
    args = ['--config', str(config)]
    if workspace:
        return args + ['--workspace', str(workspace), '--tools-dir', str(tools), 'run']
    if pure(system)(work) != pure(system)(tools):
        args += ['--repo', str(work)]
    return args + ['run']


def requirements(python, tools, config, work, system):
    p = pure(system)
    return [('python', str(python)), ('daemon', str(p(tools) / 'tools' / 'agent_daemon.py')),
            ('mailbox client', str(p(tools) / 'tools' / 'agent_mailbox.py')), ('config', str(config)),
            ('work repo', str(work))]


def plan_linux(identity, tools, work, config, home, python=None, workspace=None, **_):
    """systemd --user: the unit template stays the source and the Pi keeps it unchanged (tools home = work repo =
    ~/dev/ksp1/KSPKontroller); another tools home rewrites the template, another work repo, config or python goes into
    the identity's own drop-in."""
    home, tools, work = PurePosixPath(home), PurePosixPath(tools), PurePosixPath(work)
    unit = UNIT_TEMPLATE.read_text(encoding='utf-8').replace('\r\n', '\n')
    if tools != home / 'dev' / 'ksp1' / 'KSPKontroller':
        unit = unit.replace('%h/dev/ksp1/KSPKontroller', str(tools))
    service = 'agent-daemon@%s.service' % identity
    dropin = str(home / '.config/systemd/user' / (service + '.d') / 'work-repo.conf')
    files = [(str(home / '.local/lib/agent-daemon/agent_daemon.py'), ('copy', str(tools / 'tools/agent_daemon.py'))),
             (str(home / '.config/systemd/user/agent-daemon@.service'), unit)]
    default_config = tools / 'build/agent-mailbox' / (identity + '.json')
    if work != tools or PurePosixPath(config) != default_config or python:
        lines = ['# %s: %s %s, tools home %s (tools/agent_daemon_install.py)' % (
                     identity, 'workspace root' if workspace else 'work repo', work, tools),
                 '[Service]', 'WorkingDirectory=%s' % work, 'Environment=AGENT_DAEMON_REPO=%s' % tools,
                 'Environment=AGENT_DAEMON_WORK_REPO=%s' % work] + (
                    ['Environment=AGENT_DAEMON_WORKSPACE=%s' % work] if workspace else []) + [
                 'ExecStart=', 'ExecStart=%s %%h/.local/lib/agent-daemon/agent_daemon.py %s' % (
                     python or '/usr/bin/python3', ' '.join(daemon_args(config, work, tools, 'linux', workspace)))]
        files.append((dropin, '\n'.join(lines) + '\n'))
    return dict(
        files=files,
        install=[['systemctl', '--user', 'daemon-reload'], ['systemctl', '--user', 'enable', '--now', service]],
        uninstall=[['systemctl', '--user', 'disable', '--now', service]],
        remove=[dropin],  # the template unit and the copied daemon may serve other identities on this host
        requires=requirements(python or '/usr/bin/python3', tools, config, work, 'linux'),
        notes=['needs lingering for a start at boot without login: loginctl enable-linger (the user runs it)'])


def plan_macos(identity, tools, work, config, home, uid, python=None, workspace=None, **_):
    home, tools, work = PurePosixPath(home), PurePosixPath(tools), PurePosixPath(work)
    python = python or '/usr/bin/python3'
    base = PurePosixPath(config).parent / (PurePosixPath(config).stem + '.daemon')
    plist = plistlib.dumps({
        'Label': label(identity),
        'ProgramArguments': [python, str(tools / 'tools/agent_daemon.py')]
                            + daemon_args(config, work, tools, 'macos', workspace),
        'WorkingDirectory': str(work),
        'EnvironmentVariables': {'AGENT_DAEMON_REPO': str(tools), 'AGENT_DAEMON_WORK_REPO': str(work),
                                 'PATH': '%s/.local/bin:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin' % home},
        'RunAtLoad': True,
        'KeepAlive': {'SuccessfulExit': False},
        'ThrottleInterval': 30,
        'ProcessType': 'Background',
        'StandardOutPath': str(base / 'daemon.log'),
        'StandardErrorPath': str(base / 'daemon.log'),
    }).decode('utf-8')
    path = str(home / 'Library/LaunchAgents' / (label(identity) + '.plist'))
    return dict(files=[(path, plist)],
                install=[['launchctl', 'bootstrap', 'gui/%s' % uid, path]],
                uninstall=[['launchctl', 'bootout', 'gui/%s/%s' % (uid, label(identity))]],
                remove=[path], requires=requirements(python, tools, config, work, 'macos'),
                notes=['logs: ' + str(base / 'daemon.log')])


def task_xml(identity, tools, work, config, user, python=None, workspace=None):
    tools, work, config = PureWindowsPath(tools), PureWindowsPath(work), PureWindowsPath(config)
    pythonw = PureWindowsPath(python) if python else tools / 'build' / 'venv' / 'Scripts' / 'pythonw.exe'
    base = config.parent / (config.stem + '.daemon')
    arguments = ' '.join('"%s"' % a if (' ' in a or '\\' in a or '/' in a) else a for a in (
        [str(tools / 'tools' / 'agent_daemon.py')] + daemon_args(config, work, tools, 'windows', workspace)
        + ['--log', str(base / 'daemon.log')]))
    return """<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.4" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>Mailbox listener for {identity} (tools/agent_daemon.py; wakes Claude Code only for new work)</Description>
    <URI>{uri}</URI>
  </RegistrationInfo>
  <Triggers>
    <LogonTrigger>
      <Enabled>true</Enabled>
      <UserId>{user}</UserId>
      <Delay>PT30S</Delay>
    </LogonTrigger>
  </Triggers>
  <Principals>
    <Principal id="Author">
      <UserId>{user}</UserId>
      <LogonType>InteractiveToken</LogonType>
      <RunLevel>LeastPrivilege</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <AllowHardTerminate>true</AllowHardTerminate>
    <StartWhenAvailable>true</StartWhenAvailable>
    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>
    <IdleSettings>
      <StopOnIdleEnd>false</StopOnIdleEnd>
      <RestartOnIdle>false</RestartOnIdle>
    </IdleSettings>
    <AllowStartOnDemand>true</AllowStartOnDemand>
    <Enabled>true</Enabled>
    <Hidden>false</Hidden>
    <RunOnlyIfIdle>false</RunOnlyIfIdle>
    <WakeToRun>false</WakeToRun>
    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>
    <Priority>7</Priority>
    <RestartOnFailure>
      <Interval>PT1M</Interval>
      <Count>999</Count>
    </RestartOnFailure>
  </Settings>
  <Actions Context="Author">
    <Exec>
      <Command>{command}</Command>
      <Arguments>{arguments}</Arguments>
      <WorkingDirectory>{work}</WorkingDirectory>
    </Exec>
  </Actions>
</Task>
""".format(identity=escape(identity), uri=escape(task_name(identity)), user=escape(user),
           command=escape(str(pythonw)), arguments=escape(arguments), work=escape(str(work)))


def plan_windows(identity, tools, work, config, user, python=None, workspace=None, **_):
    tools_w, config_w = PureWindowsPath(tools), PureWindowsPath(config)
    base = config_w.parent / (config_w.stem + '.daemon')
    xml_path = str(base / 'task.xml')
    pythonw = PureWindowsPath(python) if python else tools_w / 'build' / 'venv' / 'Scripts' / 'pythonw.exe'
    name = task_name(identity)
    return dict(files=[(xml_path, ('utf-16', task_xml(identity, tools, work, config, user, python, workspace)))],
                install=[['schtasks', '/Create', '/TN', name, '/XML', xml_path, '/F'], ['schtasks', '/Run', '/TN', name]],
                uninstall=[['schtasks', '/End', '/TN', name], ['schtasks', '/Delete', '/TN', name, '/F']],
                remove=[xml_path], requires=requirements(pythonw, tools, config, work, 'windows'),
                notes=['runs %s in %s; logs in %s' % (pythonw, PureWindowsPath(work), base / 'daemon.log')])


PLANS = {'linux': plan_linux, 'macos': plan_macos, 'windows': plan_windows}


def make_plan(system, identity, tools, home, uid=None, user=None, work=None, config=None, python=None,
              workspace=None):
    """``tools`` is the tools home; ``work`` (default: the tools home) the work repo; ``config`` defaults to the
    tools home's build/agent-mailbox/<identity>.json. A hub's ``workspace`` root is its work dir and config home."""
    if workspace:
        work = workspace
        config = config or str(workspace_config(system, workspace, identity))
    work = work or tools
    config = config or str(pure(system)(tools) / 'build' / 'agent-mailbox' / (identity + '.json'))
    return PLANS[system](identity=identity, tools=tools, work=work, config=config, home=home, uid=uid, user=user,
                         python=python, workspace=workspace)


def missing(plan, exists=os.path.exists):
    return [(what, path) for what, path in plan['requires'] if not exists(path)]


def describe(plan, action):
    lines = []
    if action == 'install':
        for path, content in plan['files']:
            if isinstance(content, tuple) and content[0] == 'copy':
                lines.append('copy %s -> %s' % (content[1], path))
            else:
                text = content[1] if isinstance(content, tuple) else content
                lines.append('write %s:' % path)
                lines.extend('    ' + l for l in text.splitlines())
    commands = plan['install'] if action == 'install' else plan['uninstall']
    lines.extend('run ' + ' '.join(('"%s"' % a) if ' ' in a else a for a in c) for c in commands)
    if action == 'uninstall':
        lines.extend('remove ' + p for p in plan['remove'])
    lines.extend('note: ' + n for n in plan['notes'])
    return '\n'.join(lines)


def apply(plan, action):
    if action == 'install':
        for path, content in plan['files']:
            target = Path(path)
            target.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(content, tuple) and content[0] == 'copy':
                shutil.copyfile(content[1], target)
            elif isinstance(content, tuple):
                target.write_text(content[1], encoding=content[0])
            else:
                target.write_text(content, encoding='utf-8', newline='\n')
    rc = 0
    for argv in plan['install'] if action == 'install' else plan['uninstall']:
        print('run ' + ' '.join(argv), flush=True)
        r = subprocess.run(argv)
        rc = rc or r.returncode
    if action == 'uninstall':
        for path in plan['remove']:
            try:
                Path(path).unlink()
            except FileNotFoundError:
                pass
    return rc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--identity', required=True, help='HOST-AGENT, e.g. pi-hub; selects <identity>.json')
    ap.add_argument('--os', choices=sorted(PLANS), help='default: this machine; another OS is dry-run only')
    ap.add_argument('--tools-dir', help='tools home: python, agent_daemon.py, agent_mailbox.py (default: this '
                    'checkout; for another --os ~/wk/KSPKontroller of this user, ~/dev/ksp1/KSPKontroller on Linux)')
    ap.add_argument('--repo', '--workdir', dest='repo', help='optional fallback work repo for runs without '
                    '<identity>.home.json (written by agent_mailbox.py claim); default: the tools home')
    ap.add_argument('--workspace', help='machine hub only (<host>-hub): the repo workspace root '
                    '(~/dev, /Users/alan/wk/devKSP) instead of --repo; config <root>/run/agent-mailbox/<identity>.json')
    ap.add_argument('--config', help='mailbox config (default: state dir <identity>.json, then tools home, then '
                    'work repo build/agent-mailbox/<identity>.json)')
    ap.add_argument('--python', help='interpreter the service runs (default: tools venv pythonw.exe on Windows, '
                    '/usr/bin/python3 elsewhere)')
    # Accepted and ignored for old command lines: the daemon has no hourly run limit any more.
    ap.add_argument('--max-runs', type=int, help=argparse.SUPPRESS)
    ap.add_argument('action', choices=('install', 'uninstall'))
    ap.add_argument('--dry-run', action='store_true', help='print what would be written and run, change nothing')
    args = ap.parse_args(argv)
    here = platform_name()
    system = args.os or here
    if system != here and not args.dry_run:
        ap.error('a real %s for %s must run on that OS; use --dry-run to review it here' % (args.action, system))
    if args.workspace and args.repo:
        ap.error('--workspace replaces --repo for a hub; give only one')
    if is_hub(args.identity) != bool(args.workspace):
        ap.error('a machine hub (<host>-hub) needs --workspace <root>' if is_hub(args.identity)
                 else '--workspace is only for a machine hub (<host>-hub), not %s' % args.identity)
    workspace = str(pure(system)(os.path.expanduser(args.workspace) if system == here else args.workspace)) \
        if args.workspace else None
    tools = args.tools_dir or (str(pure(system)(workspace).joinpath(*WORKSPACE_TOOLS)) if workspace
                               else str(HERE.parent))
    if system != here and not args.tools_dir and not workspace:
        tools = (r'C:\Users\%s\wk\KSPKontroller' % getpass.getuser() if system == 'windows'
                 else '/home/%s/dev/ksp1/KSPKontroller' % getpass.getuser() if system == 'linux'
                 else '/Users/%s/wk/KSPKontroller' % getpass.getuser())
    tools = str(pure(system)(tools))
    work = str(pure(system)(workspace or args.repo or tools))
    if system == here:
        config, source = resolve_config(system, args.identity, tools, work, args.config, state=state_dir(),
                                        workspace=workspace)
    else:  # another OS: nothing to look at here
        config, source = resolve_config(system, args.identity, tools, work, args.config, exists=lambda _: False,
                                        workspace=workspace)
        source = '--config' if args.config else 'default: %s (not checked on another OS)' % (
            'workspace' if workspace else 'tools home')
    home = (str(Path.home()) if system == here else ''
            if system == 'windows' else str(PurePosixPath(*PurePosixPath(tools).parts[:3])))  # /home/u, /Users/u
    uid = os.getuid() if hasattr(os, 'getuid') and system == here else 501
    user = os.environ.get('USERDOMAIN', '') + '\\' + getpass.getuser() if system == 'windows' else getpass.getuser()
    plan = make_plan(system, args.identity, tools, home, uid=uid, user=user, work=work,
                     config=str(config), python=args.python, workspace=workspace)
    absent = missing(plan) if system == here and args.action == 'install' else []
    if args.dry_run:
        print('%s %s for %s (dry run, nothing changed)' % (system, args.action, args.identity))
        print('tools home: %s\n%s  %s\nconfig:     %s (%s)' % (
            tools, 'workspace:' if workspace else 'work repo:', work, config, source))
        print(describe(plan, args.action))
        for what, path in absent:
            print('missing: %s %s (a real install would refuse)' % (what, path))
        return 0
    if absent:
        for what, path in absent:
            print('refusing to install: %s %s does not exist' % (what, path), file=sys.stderr)
        return 2
    return apply(plan, args.action)


if __name__ == '__main__':
    sys.exit(main())
