"""Post-deploy smoke test of the Pi HMI (./ci smoke_hmi, the end of ./ci deploy_hmi and install_hmi).

The ci script collects facts on the Pi (ksphmi's journal since its start, systemd state, HDMI connectors, the USR1
screenshots) into one text file of "@@key value" lines and journal sections; this module judges them on the PC.
Standard library only: the "pngs" command also runs on the Pi (python3 -I - pngs MARK DIR, script on stdin).

Facts file:
  @@since EPOCH                 journal window start (the unit's main process start)
  @@waited S                    seconds the Pi watched
  @@active STATE                systemctl --user is-active ksphmi.service
  @@nrestarts_before N / @@nrestarts N
  @@connector card0-HDMI-A-1 connected 1920x1080   (first sysfs mode = the native one)
  @@journal                     then key journal lines (journalctl -o short-unix), until the next @@ line
  @@tail                        then the last journal lines (printed on FAIL)
  @@signal sent|failed          USR1 to ksphmi
  @@shot main|touch new|stale|missing|invalid W H PATH
  @@ksptui ok|absent|fail REASON  the installed terminal HMI drew a --demo --dump 80x24 frame (no service; WARN only)
"""
import argparse
import os
import re
import struct
import sys
import time

PASS, WARN, FAIL = 'PASS', 'WARN', 'FAIL'
SHOT_FILES = (('main', 'ksphmi-shot.png'), ('touch', 'ksphmi-shot-touch.png'))
PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'

# systemd's own lines about the unit (a crash, a core dump, an exit of a service that must never exit)
CRASH = re.compile(r'ksphmi\.service: .*(Main process exited|code=killed|code=dumped|status=11/SEGV)')
SCREEN = re.compile(r'\bscreen (\d+)x(\d+) \(([^)]*)\)')
DISPLAY = re.compile(r'\bdisplay (touch|main): (\d+)x(\d+) rot (\d+)')
CONNECTOR = re.compile(r'\bdisplay (touch|main): connector (\S+) ->')
FIRST_FRAME = 'first frame presented'


def parse_facts(text):
    """The facts file -> dict: scalar facts, connectors, journal and tail lines, shots."""
    facts = {'connectors': [], 'journal': [], 'tail': [], 'shots': {}}
    section = None
    for line in text.splitlines():
        line = line.rstrip('\r')
        if not line.startswith('@@'):
            if section in ('journal', 'tail') and line.strip():
                facts[section].append(line)
            continue
        key, _, value = line[2:].partition(' ')
        value = value.strip()
        if key in ('journal', 'tail'):
            section = key
            continue
        section = None
        if key == 'connector':
            parts = value.split()
            if len(parts) >= 2:
                name = re.sub(r'^card\d+-', '', parts[0])
                facts['connectors'].append({'name': name, 'status': parts[1],
                                            'mode': parse_size(parts[2]) if len(parts) > 2 else None})
        elif key == 'shot':
            parts = value.split(None, 4)
            if len(parts) >= 2:
                size = None
                if len(parts) >= 4 and parts[2].isdigit() and parts[3].isdigit():
                    size = (int(parts[2]), int(parts[3]))
                facts['shots'][parts[0]] = {'status': parts[1], 'size': size,
                                            'path': parts[4] if len(parts) > 4 else ''}
        else:
            facts[key] = value
    return facts


def parse_size(text):
    m = re.match(r'(\d+)x(\d+)', text or '')
    return (int(m.group(1)), int(m.group(2))) if m else None


def line_time(line):
    """Leading epoch of a journalctl -o short-unix line, else None."""
    m = re.match(r'\s*(\d+(?:\.\d+)?)\s', line)
    return float(m.group(1)) if m else None


def fmt(size):
    return '%dx%d' % size if size else '?'


def parse_journal(lines):
    """What the HMI logged at its (last) start: the single screen, the dual displays, the first frame, crashes."""
    out = {'screen': None, 'displays': {}, 'connectors': {}, 'first_frame': None, 'crashes': []}
    last_screen = None
    for line in lines:
        if CRASH.search(line):
            out['crashes'].append(line)
            continue
        m = SCREEN.search(line)
        if m:
            last_screen = ((int(m.group(1)), int(m.group(2))), m.group(3))
            out['screen'] = last_screen
            continue
        m = CONNECTOR.search(line)
        if m:
            out['connectors'][m.group(1)] = m.group(2)
            continue
        m = DISPLAY.search(line)
        if m:
            # In dual mode every screen logs "screen WxH (kind)" (its panel) right before "display ROLE: WxH rot R"
            # (the portrait canvas it draws on).
            out['displays'][m.group(1)] = {'canvas': (int(m.group(2)), int(m.group(3))), 'rot': int(m.group(4)),
                                           'panel': last_screen[0] if last_screen else None,
                                           'kind': last_screen[1] if last_screen else ''}
            continue
        if FIRST_FRAME in line:
            out['first_frame'] = line_time(line) or 0.0
    return out


def turned(size, rot):
    return (size[1], size[0]) if size and rot % 180 == 90 else size


def mode(facts):
    return 'dual' if parse_journal(facts['journal'])['displays'] else 'single'


def expected_shots(facts):
    """{shot name: canvas size the screenshot must have} for the mode the HMI runs in."""
    j = parse_journal(facts['journal'])
    if j['displays']:
        return {role: d['canvas'] for role, d in j['displays'].items()}
    return {'main': j['screen'][0] if j['screen'] else None}


def analyze(facts):
    """[(level, message)] for every check; level PASS lines are informative."""
    results = []
    add = lambda level, message: results.append((level, message))
    j = parse_journal(facts['journal'])

    active = facts.get('active', '?')
    if active != 'active':
        add(FAIL, 'ksphmi.service is %s, not active' % active)
    for line in j['crashes']:
        add(FAIL, 'crash: ' + line.split(': ', 1)[-1] if ': ' in line else line)
    try:
        before, after = int(facts.get('nrestarts_before', '0')), int(facts.get('nrestarts', '0'))
    except ValueError:
        before, after = 0, 0
        add(WARN, 'could not read NRestarts')
    if after > before:
        add(FAIL, 'systemd restarted ksphmi %d time(s) during the smoke test (NRestarts %d -> %d)'
            % (after - before, before, after))
    elif before > 0:
        add(WARN, 'systemd had restarted ksphmi %d time(s) since its last manual start' % before)

    since = float(facts['since']) if re.match(r'^\d+(\.\d+)?$', facts.get('since', '')) else None
    if j['first_frame'] is None:
        add(FAIL, "no 'first frame presented' within %s s" % facts.get('waited', '60'))
    elif since and j['first_frame']:
        add(PASS, 'first frame %.1f s after the start' % (j['first_frame'] - since))
    else:
        add(PASS, 'first frame presented')

    connected = [c for c in facts['connectors'] if c['status'] == 'connected']
    if not connected:
        add(WARN, 'no connected HDMI connector in /sys/class/drm')
    if j['displays']:
        by_name = {c['name']: c for c in connected}
        for i, role in enumerate(('touch', 'main')):
            name = j['connectors'].get(role) or (connected[i]['name'] if i < len(connected) else None)
            conn = by_name.get(name)
            d = j['displays'].get(role)
            if not d:
                add(FAIL, "dual mode without a 'display %s: WxH rot R' line" % role)
                continue
            if not conn:
                add(WARN, 'display %s: connector %s not connected' % (role, name or '?'))
                continue
            want = turned(conn['mode'], d['rot'])
            if conn['mode'] and d['panel'] and d['panel'] != conn['mode']:
                add(WARN, 'display %s (%s): panel expected %s (sysfs mode), got %s'
                    % (role, name, fmt(conn['mode']), fmt(d['panel'])))
            if want and d['canvas'] != want:
                add(WARN, 'display %s (%s): canvas expected %s (%s rot %d), got %s'
                    % (role, name, fmt(want), fmt(conn['mode']), d['rot'], fmt(d['canvas'])))
            else:
                add(PASS, 'display %s on %s: %s rot %d' % (role, name, fmt(d['canvas']), d['rot']))
            if d['kind'] and not d['kind'].startswith('SDL KMSDRM'):
                add(WARN, 'display %s draws through %s, not SDL KMSDRM' % (role, d['kind']))
        for c in connected[2:]:
            add(WARN, '%s connected but unused' % c['name'])
    elif j['screen']:
        size, kind = j['screen']
        conn = connected[0] if connected else None
        if conn and conn['mode'] and size != conn['mode']:
            add(WARN, 'screen on %s: expected %s (sysfs mode), got %s' % (conn['name'], fmt(conn['mode']), fmt(size)))
        else:
            add(PASS, 'screen %s%s' % (fmt(size), ' on ' + conn['name'] if conn else ''))
        if not kind.startswith('SDL KMSDRM'):
            add(WARN, 'screen draws through %s, not SDL KMSDRM' % kind)
        for c in connected[1:]:
            add(PASS, '%s connected, single display (dual off)' % c['name'])
    else:
        add(FAIL, "no 'screen WxH (...)' line in the journal")

    if 'signal' not in facts:
        add(FAIL, 'no screenshot taken (the service was not running)')
    elif facts['signal'] != 'sent':
        add(FAIL, 'pkill -USR1 -x ksphmi found no process')
    else:
        for name, want in expected_shots(facts).items():
            shot = facts['shots'].get(name)
            file = dict(SHOT_FILES)[name]
            if not shot or shot['status'] == 'missing':
                add(FAIL, '%s not written after USR1' % file)
            elif shot['status'] == 'invalid':
                add(FAIL, '%s is not a valid PNG' % file)
            elif shot['status'] != 'new':
                add(FAIL, '%s not rewritten after USR1 (an old one)' % file)
            elif want and shot['size'] != want:
                add(WARN, '%s: expected %s, got %s' % (file, fmt(want), fmt(shot['size'])))
            else:
                add(PASS, '%s %s' % (file, fmt(shot['size'])))

    tui = facts.get('ksptui')  # absent from facts written before ksptui was deployed: no line at all
    if tui == 'ok':
        add(PASS, 'ksptui --dump frame')
    elif tui == 'absent':
        add(WARN, 'ksptui not installed in ~/.local/bin (./ci deploy_hmi ships it)')
    elif tui is not None:
        add(WARN, 'ksptui: %s' % (tui[len('fail '):] if tui.startswith('fail ') else tui))
    return results


def verdict(results):
    levels = {level for level, _ in results}
    return FAIL if FAIL in levels else WARN if WARN in levels else PASS


def report(facts, host='ksphmi', shots_dir=None, tail=30):
    """The summary block (and on FAIL the journal tail and how to roll back); returns (verdict, text)."""
    results = analyze(facts)
    v = verdict(results)
    m = mode(facts)
    passed = [msg for level, msg in results if level == PASS]
    lines = ['==> Smoke: %s (%s; %s)' % (v, m, '; '.join(passed) if passed else 'nothing passed')]
    lines += ['    %s %s' % (level, msg) for level, msg in results if level != PASS]
    if shots_dir:
        for _, file in SHOT_FILES:
            path = os.path.join(shots_dir, file)
            if os.path.isfile(path):
                lines.append('    screenshot: ' + path)
    if v == FAIL:
        lines.append('==> Last %d journal lines of ksphmi on %s:' % (tail, host))
        lines += ['    ' + line for line in facts['tail'][-tail:]]
        ssh = '' if host == 'local' else 'ssh %s ' % host
        lines.append('==> Nothing was rolled back. To go back to the previous HMI:')
        lines.append("    %s'ln -f ~/.local/bin/ksphmi.prev ~/.local/bin/ksphmi && systemctl --user restart ksphmi'" % ssh)
        if m == 'dual':
            lines.append('    or one screen only: dual = "off" in ~/dev/run/ksphmi/config.local.toml, then restart ksphmi')
    return v, '\n'.join(lines)


def png_size(path):
    """(w, h) of a complete PNG file, None if it is not one."""
    with open(path, 'rb') as f:
        data = f.read()
    if data[:8] != PNG_SIGNATURE or data[12:16] != b'IHDR' or b'IEND' not in data[-12:]:
        return None
    return struct.unpack('>II', data[16:24])


def shot_lines(mark, directory):
    """The @@shot lines for the USR1 screenshots in directory, "new" when written after the mark file."""
    since = os.stat(mark).st_mtime_ns
    out = []
    for name, file in SHOT_FILES:
        path = os.path.join(directory, file)
        try:
            st = os.stat(path)
            size = png_size(path)
        except OSError:
            out.append('@@shot %s missing - - %s' % (name, path))
            continue
        if size is None:
            out.append('@@shot %s invalid - - %s' % (name, path))
        else:
            out.append('@@shot %s %s %d %d %s' % (name, 'new' if st.st_mtime_ns > since else 'stale',
                                                  size[0], size[1], path))
    return out


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    m = sub.add_parser('mode', help='print dual or single')
    m.add_argument('facts')
    r = sub.add_parser('report', help='print the summary; exit 1 on FAIL')
    r.add_argument('facts')
    r.add_argument('--host', default='ksphmi')
    r.add_argument('--shots-dir')
    s = sub.add_parser('pngs', help='(on the Pi) @@shot lines for the screenshots newer than MARK')
    s.add_argument('mark')
    s.add_argument('dir')
    args = p.parse_args(argv)
    if args.cmd == 'pngs':
        lines = shot_lines(args.mark, args.dir)
        if any(' invalid ' in line for line in lines):  # still being written: one more look
            time.sleep(2)
            lines = shot_lines(args.mark, args.dir)
        print('\n'.join(lines))
        return 0
    with open(args.facts, encoding='utf-8', errors='replace') as f:
        facts = parse_facts(f.read())
    if args.cmd == 'mode':
        print(mode(facts))
        return 0
    v, text = report(facts, args.host, args.shots_dir)
    print(text)
    return 1 if v == FAIL else 0


if __name__ == '__main__':
    sys.exit(main())
