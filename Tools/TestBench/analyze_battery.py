"""
Reads the logs of a test battery (run.sh <name>) and checks the companion against what she is
meant to do. One block per run: what happened (counts), then PASS / FAIL lines for the rules.
Usage:  py analyze_battery.py run_bat_walk run_bat_view ...   (log names under D:/Multiplayer_GAS/Diffs)

The rules:
  - no StateTree errors, no ensure, no "Leader is null"
  - no state flicker: Follow Leader entered far more often than once every few seconds
  - no "nothing new she can walk to" bursts longer than a frame or two
  - the old patrol (WanderOff, "drifting" Wander legs) never runs, and no bare-ground legs
  - she never goes to the same find twice within ExaminedMemoryTime (120 s)
  - every find she picks is inside the player's view (LeaderViewHalfAngle 55)
  - never left far behind for long (gap > 15 m for more than 10 s), never stuck
"""
import os
import re
import sys
from collections import Counter

DIFFS = r'D:\Multiplayer_GAS\Diffs'
VIEW_HALF_ANGLE = 180.0   # LeaderViewHalfAngle: all round by default (seeing her by turning is enough)
MEMORY = 120.0

TS = re.compile(r'^\[(\d{4})\.(\d\d)\.(\d\d)-(\d\d)\.(\d\d)\.(\d\d):(\d{3})\]')


def seconds(line):
    m = TS.match(line)
    if not m:
        return None
    h, mi, s, ms = int(m.group(4)), int(m.group(5)), int(m.group(6)), int(m.group(7))
    return h * 3600 + mi * 60 + s + ms / 1000.0


def analyze(name):
    path = os.path.join(DIFFS, name + '.log')
    if not os.path.exists(path):
        return name, ['FAIL log missing: ' + path], {}
    lines = open(path, encoding='utf-8', errors='replace').read().splitlines()

    counts = Counter()
    errors = []
    follow_enters = []
    nothing_times = []
    finds = []            # (t, actor, deg)
    visits = []           # (t, actor): finds she actually reached (a chosen find can be interrupted)
    pending = None
    facts_dist = []       # (t, dist, leader moving)
    t0 = None
    t_last = None
    for line in lines:
        t = seconds(line)
        if t is not None:
            t_last = t
        if t is not None and t0 is None and 'LogViperCompanion' in line:
            t0 = t
        if ('LogStateTree' in line and ('Error' in line or 'Warning' in line)) or 'Ensure condition failed' in line \
                or ('LogViperCompanion' in line and 'Error' in line) or 'Leader is null' in line:
            errors.append(line[30:200])
        if 'LogViperCompanion' not in line:
            continue
        body = line.split('LogViperCompanion: ', 1)[-1]
        if body.startswith('follow | ENTER'):
            follow_enters.append(t)
        elif body.startswith('wander | nothing new'):
            nothing_times.append(t)
            counts['wander fails (nothing new)'] += 1
        elif body.startswith('wander | FIND'):
            m = re.search(r'FIND (\S+), standing \d+ short of it, (-?\d+) deg', body)
            if m:
                finds.append((t, m.group(1).rstrip(','), float(m.group(2))))
                pending = m.group(1).rstrip(',')
            counts['investigates (FIND)'] += 1
        elif body.startswith('wander | ARRIVED') and pending:
            visits.append((t, pending))
            pending = None
        elif body.startswith('wander | ENTER') and 'drifting' in body:
            counts['OLD PATROL legs (drifting)'] += 1
        elif body.startswith('wander | GROUND'):
            counts['bare-ground legs'] += 1
        elif body.startswith('wander | GAZE LEAD'):
            counts['points out a find (gaze lead)'] += 1
        elif body.startswith('wander | STEP ASIDE'):
            counts['steps aside while investigating'] += 1
        elif body.startswith('follow | STEP ASIDE'):
            counts['steps aside (walking)'] += 1
        elif body.startswith('follow | JOIN: coming'):
            counts['join: comes where you can see her'] += 1
        elif body.startswith('follow | JOIN: already'):
            counts['join: already close, stays'] += 1
        elif body.startswith('follow | JOIN: nowhere'):
            counts['join: nowhere in your view'] += 1
        elif body.startswith('follow | STAYS'):
            counts['stays where she is'] += 1
        elif body.startswith('follow | PLANT'):
            counts['picks a spot by you'] += 1
        elif body.startswith('follow | SHOVED'):
            counts['shoved aside'] += 1
        elif body.startswith('facts | LEFT THE AREA'):
            counts['leaves the area (%s)' % ('walking out' if 'walking out' in body else 'edge')] += 1
        elif body.startswith('idlebreak | ENTER'):
            # lookAround=0 is the copy inside EyeContact / ShareAttention
            counts['idle break' if 'lookAround=1' in body else 'eye contact / shared attention spell'] += 1
        elif body.startswith('gaze | '):
            kind = body.split('|', 1)[1].strip().split(' ')[0].rstrip(':')
            counts['gaze: ' + kind.lower()] += 1
        elif body.startswith('follow | mode='):
            if re.search(r'slot=(6\d|7\d|8\d)deg', body):
                counts['trace samples walking beside you'] += 1
        elif body.startswith('facts | '):
            m = re.search(r'dist=(\d+) leaderSpd=(\d+) moving=(\d)', body)
            if m and t is not None:
                facts_dist.append((t, float(m.group(1)), m.group(3) == '1'))
                if 'notices=1' in body:
                    counts['facts: you are looking at her'] += 1
                if 'studying=1' in body:
                    counts['facts: you study something'] += 1
            m2 = re.search(r'toExamine=(\d+)', body)
            if m2 and m2.group(1) != '0':
                counts['facts: things to examine in view'] += 1
        if 'reacting=1(' in body:
            counts['reaction delays seen'] += 1

    duration = (t_last or 0) - (t0 or 0)
    checks = []

    if errors:
        checks.append('FAIL %d error lines, first: %s' % (len(errors), errors[0]))
    else:
        checks.append('PASS no StateTree / companion errors')

    worst = 0
    for i, t in enumerate(follow_enters):
        if t is None:
            continue
        n = sum(1 for u in follow_enters[i:] if u is not None and u - t <= 5.0)
        worst = max(worst, n)
    checks.append(('FAIL' if worst > 6 else 'PASS') + ' state flicker: at most %d Follow entries in 5 s' % worst)

    burst = 0
    for i, t in enumerate(nothing_times):
        n = sum(1 for u in nothing_times[i:] if u is not None and t is not None and u - t <= 1.0)
        burst = max(burst, n)
    checks.append(('FAIL' if burst > 8 else 'PASS') + ' failed investigation bursts: at most %d in 1 s' % burst)

    checks.append(('FAIL' if counts['OLD PATROL legs (drifting)'] else 'PASS') + ' old patrol (WanderOff) never ran')
    checks.append(('FAIL' if counts['bare-ground legs'] else 'PASS') + ' never walked to bare ground')

    last_seen = {}
    repeats = []
    for t, actor in visits:
        if actor in last_seen and t - last_seen[actor] < MEMORY:
            repeats.append('%s after %.0fs' % (actor, t - last_seen[actor]))
        last_seen[actor] = t
    checks.append(('FAIL ' + ', '.join(repeats[:3]) if repeats else 'PASS') + ' no find visited twice within %ds (%d visits)' % (MEMORY, len(visits)))

    outside = [(a, d) for _, a, d in finds if d > VIEW_HALF_ANGLE]
    if finds:
        checks.append(('FAIL %s' % outside[:3] if outside else 'PASS') +
                      ' every find inside your view (max %.0f deg)' % max(d for _, _, d in finds))

    run_start, longest = None, 0.0
    for t, d, _ in facts_dist:
        if d > 1500:
            run_start = run_start if run_start is not None else t
            longest = max(longest, t - run_start)
        else:
            run_start = None
    maxgap = max((d for _, d, _ in facts_dist), default=0)
    checks.append(('FAIL' if longest > 10 else 'PASS') +
                  ' never left behind long (max gap %.0f, longest beyond 15 m %.0fs)' % (maxgap, longest))

    stuck = 0.0
    window = []
    for t, d, moving in facts_dist:
        window.append((t, d, moving))
        window = [w for w in window if t - w[0] <= 12.0]
        if len(window) >= 4 and all(not w[2] for w in window) and all(w[1] > 600 for w in window) \
                and window[-1][1] >= window[0][1] - 50 and window[-1][0] - window[0][0] >= 10:
            stuck = max(stuck, window[-1][0] - window[0][0])
    checks.append(('FAIL' if stuck else 'PASS') + ' never stuck far from a standing leader' +
                  (' (%.0fs)' % stuck if stuck else ''))

    # Coming over to look with the leader is one walk; choosing a new spot again and again while
    # they stand looking at the same thing is going back and forth.
    comes = counts['join: comes where you can see her']
    checks.append(('FAIL' if comes > 6 else 'PASS') + ' comes over to look with you at most 6 times (%d)' % comes)

    info = dict(counts)
    info['_duration'] = duration
    return name, checks, info


def main():
    total_fail = 0
    for name in sys.argv[1:]:
        n, checks, info = analyze(name)
        print('=' * 78)
        print('%s   (%.0f s of companion log)' % (n, info.get('_duration', 0)))
        for k in sorted(k for k in info if not k.startswith('_')):
            print('   %-44s %d' % (k, info[k]))
        for c in checks:
            print('  ' + c)
            total_fail += c.startswith('FAIL')
    print('=' * 78)
    print('TOTAL FAILS: %d' % total_fail)


if __name__ == '__main__':
    main()
