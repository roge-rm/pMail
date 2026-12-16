#!/usr/bin/env python3
"""Runs the full set of Frond checks one after another and times each.

Usage: frond-all.py [--quick | --only NAME[,NAME...]] [--list] [--no-rerun] [--new-sessions]

Each mode runs as `heavy build python3 tools/frond-run.py ARGS`, one at a time. A mode
that fails is run once more before it counts as failed. Builds the .prc files, the CE
exes and pMail.cab first if they're missing, then the saved Frond sessions the modes load if they
aren't current (frond-run.py --make-sessions; --new-sessions makes them again).
The log goes to build/frond-all/: NAME.log for each mode (every run),
sessions.log and summary.txt.

--quick runs the everyday set: launch, an IMAP sync and open, setup, reply, archive, exit and
crypto on the Dana, tx and tx-imap on the T|X, and ce-actions (setup, a sync and the
actions) on the 360LX. With neither, the full set runs.
--only runs the named modes (see --list), --list prints the table and exits.
"""
import pathlib, re, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / 'build'
OUT = BUILD / 'frond-all'
if '--out' in sys.argv:
    OUT = BUILD / sys.argv[sys.argv.index('--out') + 1]

# name, frond-run.py arguments, sets it belongs to. The Dana modes go over the IR phone
# (as the releases have been checked); "imap-wifi" is the one on the USB Wi-Fi.
# 'full' is every release check; 'quick' is the everyday set (about 17 minutes).
# The ce- modes are the Windows CE build on the HP 360LX.
MODES = [
    ('launch',        [],                            {'full', 'quick'}),
    ('imap-wifi',     ['--imap'],                    {'full'}),
    ('imap',          ['--imap', '--ir'],            {'full', 'quick'}),
    ('setup',         ['--setup', '--ir'],           {'full', 'quick'}),
    ('setup-other',   ['--setup', '--other=archive', '--ir'], {'full'}),
    ('compose',       ['--compose', '--ir'],         {'full'}),
    ('reply',         ['--reply', '--ir'],           {'full', 'quick'}),
    ('archive',       ['--archive', '--ir'],         {'full', 'quick'}),
    ('archive-other', ['--archive', '--other=archive', '--ir'], {'full'}),
    ('archive-none',  ['--archive', '--other=none', '--ir'],    {'full'}),
    ('archive-trash', ['--archive', '--other=trash', '--ir'],   {'full'}),
    ('labels',        ['--labels', '--ir'],          {'full'}),
    ('session',       ['--session', '--ir'],         {'full'}),
    ('errors',        ['--errors', '--ir'],          {'full'}),
    ('cut',           ['--cut', '--ir'],             {'full'}),
    ('lowmem',        ['--lowmem', '--ir'],          {'full'}),
    ('exit',          ['--exit', '--ir'],            {'full', 'quick'}),
    ('progress',      ['--progress', '--ir'],        {'full'}),
    ('wake',          ['--wake', '--ir'],            {'full'}),
    ('form',          ['--form', '--ir'],            {'full'}),
    ('draw',          ['--draw', '--ir'],            {'full'}),
    ('idle',          ['--idle', '--ir'],            {'full'}),
    ('keys',          ['--keys', '--ir'],            {'full'}),
    ('8d',            ['--8d', '--ir'],              {'full'}),
    ('lock',          ['--lock', '--ir'],            {'full'}),
    ('cache',         ['--cache', '--ir'],           {'full'}),
    ('resets',        ['--resets', '--ir'],          {'full'}),
    ('prefs',         ['--prefs', '--ir'],           {'full'}),
    ('label',         ['--label', '--ir'],           {'full'}),
    ('crypto',        ['--crypto', 'build/check/pMail.prc'], {'full', 'quick'}),
    ('tx',            ['--tx'],                      {'full', 'quick'}),
    ('tx-imap',       ['--tx', '--imap'],            {'full', 'quick'}),
    ('tx-prefs',      ['--tx', '--prefs'],           {'full'}),
    ('tx-label',      ['--tx', '--label'],           {'full'}),
    ('tx-gmail',      ['--tx', '--gmail'],           {'full'}),
    ('ce-tests',      ['--ce', '--tests'],           {'full'}),
    ('ce-net',        ['--ce', '--net'],             {'full'}),
    ('ce-setup',      ['--ce', '--setup'],           {'full'}),
    ('ce-imap',       ['--ce', '--imap'],            {'full'}),
    ('ce-offline',    ['--ce', '--offline'],         {'full'}),
    ('ce-actions',    ['--ce', '--actions'],         {'full', 'quick'}),
    ('ce-compose',    ['--ce', '--compose'],         {'full'}),
    ('ce-accounts',   ['--ce', '--accounts'],        {'full'}),
    ('ce-lock',       ['--ce', '--lock'],            {'full'}),
    ('ce-cab',        ['--ce', '--cab'],             {'full'}),
]

# Gmail's refusal of the fake password, as the app's log says it.
GMAIL_REFUSED = re.compile(r'rejected|refused|AUTHENTICATIONFAILED|Invalid credentials', re.I)

BUILDS = [  # file that must exist, make command that makes it
    ('build/pMail.prc', ['make']),
    ('build/os5/pMail-os5.prc', ['make', 'OS5=1']),
    ('build/host/pskserver', ['make', 'build/host/pskserver']),
    ('build/check/pMail.prc', ['make', 'B=build/check', 'PALM_DEFS=-DPM_CRYPTO_CHECK']),
    ('build/ce/pMail.exe', ['make', 'CE=1']),
    ('build/ce/pmtests.exe', ['make', 'CE=1']),
    ('build/ce/pMail.cab', ['make', 'CE=1', 'cab']),
]


def run(cmd, logf):
    """Runs cmd with its output appended to logf; returns (status, output)."""
    p = subprocess.run(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True, errors='replace')
    logf.write(p.stdout)
    logf.flush()
    return p.returncode, p.stdout


def attempt(name, args):
    cmd = ['heavy', 'build', 'python3', 'tools/frond-run.py'] + args
    t = time.time()
    with open(OUT / f'{name}.log', 'a') as f:
        f.write(f'$ {" ".join(cmd)}\n')
        code, out = run(cmd, f)
    ok = code == 0
    note = ''
    if name == 'tx-gmail':
        # The run only ends at Gmail's refusal, so that line is the pass.
        ok = code == 0 and bool(GMAIL_REFUSED.search(out))
        if code == 0 and not ok:
            note = 'no refusal line'
    tail = '\n'.join(out.strip().splitlines()[-8:])
    return ok, time.time() - t, f'exit {code}' + (f', {note}' if note else ''), tail


def fmt(s):
    s = int(round(s))
    return f'{s // 3600}:{s % 3600 // 60:02d}:{s % 60:02d}'


def main():
    argv = sys.argv[1:]
    names = [m[0] for m in MODES]
    only = None
    if '--only' in argv:
        only = argv[argv.index('--only') + 1].split(',')
        bad = [n for n in only if n not in names]
        if bad:
            sys.exit(f'no such mode: {", ".join(bad)} (see --list)')
    if '--list' in argv:
        for name, args, sets in MODES:
            print(f'{name:14} {" ".join(args):45} {",".join(sorted(sets))}')
        print(f'{len(MODES)} modes')
        return
    rerun = '--no-rerun' not in argv
    want = 'quick' if '--quick' in argv else 'full'
    modes = [m for m in MODES if (only is None and want in m[2]) or (only and m[0] in only)]
    OUT.mkdir(parents=True, exist_ok=True)
    for f in OUT.glob('*.log'):
        f.unlink()

    start = time.time()
    with open(OUT / 'build.log', 'w') as bf:
        for prc, cmd in BUILDS:
            if (ROOT / prc).exists():
                continue
            print(f'building {prc}', flush=True)
            code, _ = run(['heavy', 'build'] + cmd, bf)
            if code != 0 or not (ROOT / prc).exists():
                sys.exit(f'{" ".join(cmd)} failed, see {OUT / "build.log"}')
    build_time = time.time() - start

    t = time.time()
    cmd = ['heavy', 'build', 'python3', 'tools/frond-run.py', '--make-sessions']
    if '--new-sessions' in argv:
        cmd.append('--new-sessions')
    with open(OUT / 'sessions.log', 'w') as sf:
        sf.write(f'$ {" ".join(cmd)}\n')
        code, out = run(cmd, sf)
    if code != 0:
        sys.exit(f'making the sessions failed, see {OUT / "sessions.log"}')
    session_time = time.time() - t
    made = [l for l in out.splitlines() if l.startswith('made ')]
    print(f'sessions {fmt(session_time)}' + (f' ({"; ".join(made)})' if made else ', all current'),
          flush=True)

    rows = []
    for name, args, sets in modes:
        ok, secs, note, tail = attempt(name, args)
        tries = 1
        if not ok and rerun:
            print(f'{name}: failed ({note}), running again', flush=True)
            ok, s2, note, tail = attempt(name, args)
            secs += s2
            tries = 2
        rows.append((name, ok, secs, tries, note, tail))
        print(f'{name:14} {"pass" if ok else "FAIL"} {fmt(secs)}'
              + (' (second run)' if tries == 2 else ''), flush=True)
        if not ok:
            print('\n'.join('    ' + l for l in tail.splitlines()), flush=True)

    total = time.time() - start
    lines = [f'{"mode":14} {"result":6} {"time":>8} runs']
    for name, ok, secs, tries, note, tail in rows:
        lines.append(f'{name:14} {"pass" if ok else "FAIL":6} {fmt(secs):>8} {tries}')
    failed = [r for r in rows if not r[1]]
    lines.append(f'{len(rows)} modes, {len(rows) - len(failed)} passed, {len(failed)} failed')
    lines.append(f'builds {fmt(build_time)}, sessions {fmt(session_time)}, '
                 f'modes {fmt(sum(r[2] for r in rows))}, total {fmt(total)}')
    for name, ok, secs, tries, note, tail in failed:
        lines.append(f'\n{name} ({note}), last lines:\n{tail}')
    text = '\n'.join(lines)
    (OUT / 'summary.txt').write_text(text + '\n')
    print('\n' + text)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
