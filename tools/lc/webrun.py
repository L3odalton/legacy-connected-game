"""What the game does with entries the web pages would make: a scripted run on this PC, no match, no second PC.

A copy of a dev league gets trades, contract offers and changed lines put into it, the game advances one period
by menudrive.py, and the league before and after is compared (docs/web_write_plan.md, section 5).

    python webrun.py setup               build the server, copy the league, put the entries in, start the server
    python webrun.py play [n]            start the game, go to the hub, change records under the running game,
                                         advance n periods (default 1)
    python webrun.py report              what became of every entry
    python webrun.py season              advance on until the season has changed, then one period more
    python webrun.py archive             what the archive holds after that
    python webrun.py stop                end the game, the helper and the server this script started
    python webrun.py clean               stop, then remove the schema and the work folder

Its own server (127.0.0.1:18090), schema (webrun), device key and loopback address (127.0.0.6): the league it is
copied from is only read; other servers, helpers and games on this PC stay as they are.

WEBRUN_REPO: checkout the server is built from (default repos/server)
WEBRUN_LEAGUE: id of the league to copy (default 9)
WEBRUN_GAME: xbox (default); ps3 needs the tools of the PS3 port beside this file; the league to copy must be one of that game
WEBRUN_XBOX_EXE, WEBRUN_XBOX_DATA: the Xbox 360 build and its game folder (xboxdrive.py)
WEBRUN_SEASON: a season file (zip) to upload to the server as the operator does; without it the server uses
data\templates. A league keeps the roster it was made with.
WEBRUN_ONLY: only these entries, separated by commas: trades, offers, lines, live (default all). When an advance
fails or hangs, run them one by one to find the entry.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..', '..'))      # the folder with repos, data and builds
REPO = os.environ.get('WEBRUN_REPO') or os.path.join(ROOT, 'repos', 'server')
WORK = os.path.join(os.environ['TEMP'], 'webrun')
SCHEMA = 'webrun'
NAME = 'webrun'
SOURCE = int(os.environ.get('WEBRUN_LEAGUE') or 9)
ONLY = set((os.environ.get('WEBRUN_ONLY') or 'trades,offers,lines,live').split(','))
GAME = os.environ.get('WEBRUN_GAME') or 'xbox'
XBOX_EXE = os.environ.get('WEBRUN_XBOX_EXE') or os.path.join(ROOT, r'repos\game\out\build\win-amd64-vk-opt\nhllegacy.exe')
XBOX_DATA = os.environ.get('WEBRUN_XBOX_DATA') or os.path.join(ROOT, 'data', 'game-360')
SEASON = os.environ.get('WEBRUN_SEASON') or ''
CONTAINER = 'legacyconnected-dev-postgres-1'
DATABASE = 'postgres://legacyconnected:legacyconnected@127.0.0.1:5432/legacyconnected?search_path=' + SCHEMA
PORT, RELAY, BIND = 18090, 17690, '127.0.0.6'
SERVER_EXE, HELPER_EXE = os.path.join(WORK, 'webrun_server.exe'), os.path.join(WORK, 'webrun_helper.exe')
LOG = os.path.join(WORK, 'server.log')
PLAN, STATE = os.path.join(WORK, 'plan.json'), os.path.join(WORK, 'pids.json')
GAME_DIR = os.path.join(ROOT, 'archive', 'ps3', 'game', 'dev')

os.environ.setdefault('GAMEDRIVE_WORK', WORK)
sys.path.insert(0, HERE)

ME, OTHER, SWAPPED, HOLE = 19, 5, 7, 15     # the game's own team and three more teams with a GM; one more makes the offers
UNIT = 5000                                 # of contCurrVal
GOALIE = 4


# ---- database

def sql(text):
    p = subprocess.run(['docker', 'exec', '-i', CONTAINER, 'psql', '-U', 'legacyconnected', '-d', 'legacyconnected',
                        '-At', '-q', '-v', 'ON_ERROR_STOP=1'], input=text.encode(), capture_output=True)
    if p.returncode:
        raise SystemExit(p.stderr.decode(errors='replace'))
    return p.stdout.decode().rstrip('\n')


def quoted(v):
    return "'" + (v if isinstance(v, str) else json.dumps(v)).replace("'", "''") + "'"


class League:
    """the league as it is stored; put() writes parts back (only while the server is stopped)"""

    def __init__(self):
        self.head = self.of_head()
        self.parts = {}
        for line in sql("SELECT json_build_array(kind, key, data) FROM %s.league_parts WHERE league_id=%d"
                        % (SCHEMA, SOURCE)).split('\n'):
            if line:
                kind, key, data = json.loads(line)
                self.parts[kind, key] = data

    @staticmethod
    def of_head():
        return json.loads(sql('SELECT head FROM %s.leagues WHERE id=%d' % (SCHEMA, SOURCE)))

    def player(self, i):
        return (self.parts.get(('player', str(i))) or {}).get('bio')

    def roster(self, team):
        return self.parts['roster', str(team)]

    def table(self, name):
        return self.parts.get(('table', name)) or []

    def state(self, typ):
        return next(s['value'] for s in self.head['states'] if s['type'] == typ and s['tier'] == 0)

    def put(self, *keys):
        for kind, key in keys:
            sql("INSERT INTO {0}.league_parts (league_id, kind, key, data) VALUES ({1},'{2}','{3}',{4}) "
                "ON CONFLICT (league_id, kind, key) DO UPDATE SET data = EXCLUDED.data"
                .format(SCHEMA, SOURCE, kind, key, quoted(self.parts[kind, key])))
        sql('UPDATE %s.leagues SET head=%s WHERE id=%d' % (SCHEMA, quoted(self.head), SOURCE))


# ---- processes

def pids():
    try:
        with open(STATE) as f:
            return json.load(f)
    except OSError:
        return {}


def keep(name, pid):
    p = pids()
    if pid:
        p[name] = pid
    else:
        p.pop(name, None)
    with open(STATE, 'w') as f:
        json.dump(p, f)


def image(pid):
    out = subprocess.run(['tasklist', '/FI', 'PID eq %d' % pid, '/FO', 'CSV', '/NH'], capture_output=True, text=True).stdout
    return out.split('","')[0].strip('"\r\n ') if out.startswith('"') else ''


def end(name, exe):
    """ends a program this script started; the name guards against a pid given out again"""
    pid = pids().get(name)
    if pid and image(pid).lower() == exe.lower():
        subprocess.run(['taskkill', '/F', '/PID', str(pid)], capture_output=True)
        time.sleep(1)
    if pid:
        keep(name, None)


def launch(name, args, cwd, env=None, out=None):
    f = open(os.path.join(WORK, (out or name) + '.txt'), 'ab')
    p = subprocess.Popen(args, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=f, stderr=f,
                         creationflags=0x08000000 | 0x00000200)  # no window, own process group
    keep(name, p.pid)
    return p.pid


def server_start():
    import urllib.error
    import urllib.request
    launch('server', [SERVER_EXE, '-listen', '127.0.0.1', '-tunnel-port', str(PORT), '-relay-port', str(RELAY),
                      '-data', os.path.join(WORK, 'data'), '-log', LOG, '-log-level', 'debug',
                      '-public-url', 'http://localhost:%d' % PORT, '-database', DATABASE,
                      '-game-db', os.path.join(ROOT, 'game', 'disc_copy', 'PS3_GAME', 'USRDIR', 'cacheboot.big'),
                      *([] if SEASON else ['-templates', os.path.join(ROOT, 'data', 'templates')])], WORK)
    for _ in range(60):
        time.sleep(0.5)
        try:
            urllib.request.urlopen('http://127.0.0.1:%d/login' % PORT, timeout=1)
            return
        except urllib.error.HTTPError:
            return
        except OSError:
            pass
    raise SystemExit('server did not start, see %s' % LOG)


def operator():
    """an operator's account with a session; the server knows it after its next start"""
    import hashlib
    import secrets
    session = secrets.token_urlsafe(32)
    sql("WITH a AS (INSERT INTO {0}.accounts (name, role, approved) VALUES ('Weboperator', 'operator', now()) RETURNING id) "
        "INSERT INTO {0}.web_sessions (hash, account_id, expires) SELECT decode('{1}','hex'), id, now()+interval '1 hour' FROM a"
        .format(SCHEMA, hashlib.sha256(session.encode()).hexdigest()))
    return session


def upload_season(session):
    """uploads the season file through the operator's page"""
    import secrets
    import urllib.parse
    import urllib.request

    def post(path, data, kind):
        urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:%d%s' % (PORT, path), data=data, headers={
            'Host': 'localhost:%d' % PORT, 'Origin': 'http://localhost:%d' % PORT, 'Cookie': 'lc_session=' + session,
            'Content-Type': kind})).read()

    name, at = secrets.token_hex(8), 0
    with open(SEASON, 'rb') as f:
        while piece := f.read(16 << 20):
            post('/admin/rosters/piece?upload=%s&at=%d' % (name, at), piece, 'application/octet-stream')
            at += len(piece)
    post('/admin/rosters/add', urllib.parse.urlencode({'upload': name, 'roster': 1, 'graphics': 1}).encode(),
         'application/x-www-form-urlencoded')


def server_stop():
    end('server', os.path.basename(SERVER_EXE))


def helper_env():
    return dict(os.environ, APPDATA=os.path.join(WORK, 'appdata'))


def helper(*args):
    p = subprocess.run([HELPER_EXE, *args], cwd=WORK, env=helper_env(), capture_output=True, text=True)
    return p.stdout.strip() or p.stderr.strip()


# ---- entries

def team_name(t):
    names = {ME: 'own', OTHER: 'other GM', SWAPPED: 'lines swapped', HOLE: 'empty spot'}
    return 'team %d (%s)' % (t, names.get(t, 'CPU'))


def skaters(l, team):
    """healthy signed skaters of the NHL roster, the dearest first"""
    r = l.roster(team)
    out = []
    for i, st in zip(r['playerID'], r['rosterStatus']):
        b = l.player(i)
        if st == 1 and b and b['position'] != GOALIE and b['teamID'] == team and b['contStatus'] == 0 \
                and not b['injurySeverity'] and b['contCurrLen'] > 0 and not b['numRetndSlryTrds']:
            out.append(b)
    return sorted(out, key=lambda b: -b['contCurrVal'])


def item(team, b, kept=0):
    return {'teamid': team, 'playerid': b['playerId'], 'draftRound': 0, 'draftYear': -1, 'draftTeam': -1,
            'cpuTrade': 0, 'retainedSal': kept, 'itemType': 1}


def add_mail(l, typ, sender, recipient_type, recipient, items, approved):
    t = time.gmtime()
    i = l.head.get('nextMailId') or 1
    l.head['nextMailId'] = i + 1
    l.head['mailbox'] = (l.head.get('mailbox') or []) + [{
        'mailBoxItemId': i, 'mailBoxItemType': typ, 'locString': 'TXT_UNICORN_TRADE', 'senderType': 'gm',
        'senderId': sender, 'recipientType': recipient_type, 'recipientId': recipient, 'creationYear': t.tm_year,
        'creationMonth': t.tm_mon - 1, 'creationDay': t.tm_mday - 1, 'creationHour': t.tm_hour,
        'creationMinute': t.tm_min, 'creationSecond': t.tm_sec, 'competitionId': SOURCE, 'status': 'unread',
        'metaData': json.dumps(items, separators=(',', ':')), 'serverTick': l.head.get('ticks') or 0,
        'serverLifeSpan': 4, 'serverApproved': approved}]
    return i


def cap_hit(l, team):
    """signed contracts of the NHL roster in dollars; rough (no buyouts), only to pick a trade that breaks the cap"""
    r = l.roster(team)
    return sum(l.player(i)['contCurrVal'] for i, st in zip(r['playerID'], r['rosterStatus']) if l.player(i) and st >= 0) * UNIT


def put_trades(l, plan, gm):
    used = set()

    def pick(team, best):
        free = [b for b in skaters(l, team) if b['playerId'] not in used]
        b = max(free, key=lambda b: b['tradeValue']) if best else min(free, key=lambda b: b['tradeValue'])
        used.add(b['playerId'])
        return b

    cpu = [t for t in range(32) if t not in gm and len(skaters(l, t)) >= 18
           and len(l.roster(t)['playerID']) <= 23]
    if len(cpu) < 4:
        raise SystemExit('fewer than four CPU teams with a full healthy roster')

    def swap(what, typ, other, give, get, kept, recipient, approved):
        items = [item(ME, give, kept), item(other, get)]
        plan['trades'].append({
            'what': what, 'type': typ, 'teams': [ME, other], 'kept': kept,
            'give': give['playerId'], 'get': get['playerId'],
            'names': ['%s %s' % (b['firstname'], b['lastname']) for b in (give, get)],
            'pay': [give['contCurrVal'], get['contCurrVal']], 'value': [give['tradeValue'], get['tradeValue']],
            'mail': add_mail(l, typ, gm[ME], *recipient, items, approved)})

    # First the trade that breaks the cap: it needs the dearest and the cheapest player. As accepted by the
    # other GM and approved.
    dear = skaters(l, OTHER)[0]
    cheap = skaters(l, ME)[-1]
    used |= {dear['playerId'], cheap['playerId']}
    swap('over the cap, two GMs', 'trade_accept', OTHER, cheap, dear, 0, ('commish', gm['commish']), True)
    plan['cap'] = {'ceiling': l.state(19), 'roster_before': cap_hit(l, ME),
                   'roster_after': cap_hit(l, ME) + (dear['contCurrVal'] - cheap['contCurrVal']) * UNIT}
    swap('good for the CPU', 'trade_request_mobile', cpu[0], pick(ME, True), pick(cpu[0], False), 0, ('team', cpu[0]), False)
    swap('bad for the CPU', 'trade_request_mobile', cpu[1], pick(ME, False), pick(cpu[1], True), 0, ('team', cpu[1]), False)
    give = pick(ME, True)
    kept = give['contCurrVal'] * UNIT // 4 // UNIT * UNIT
    swap('good for the CPU, 25 % retained', 'trade_request_mobile', cpu[2], give, pick(cpu[2], False), kept, ('team', cpu[2]), False)
    # Own team first and CPU team second is what the code says; the other way round shows who is judged.
    give, get = pick(ME, True), pick(cpu[3], False)
    swap('good for the CPU, CPU team first', 'trade_request_mobile', cpu[3], give, get, 0, ('team', cpu[3]), False)
    m = l.head['mailbox'][-1]
    m['metaData'] = json.dumps(list(reversed(json.loads(m['metaData']))), separators=(',', ':'))


def contracts(l, team):
    """contracts of the organisation, and the dollars left under the cap (rough, see cap_hit)"""
    n = sum(1 for (kind, _), p in l.parts.items() if kind == 'player' and p['bio']['proTeamID'] == team
            and p['bio']['contStatus'] == 0 and p['bio']['contCurrLen'] > 0)
    return n, l.state(19) - cap_hit(l, team)


def buyer_of(l):
    """the team with the most room under the cap among those with the fewest contracts"""
    teams = [t for t in range(32) if t not in (ME, OTHER, SWAPPED, HOLE)]
    few = [t for t in teams if contracts(l, t)[0] <= 42]
    return max(few, key=lambda t: contracts(l, t)[1]) if few else min(teams, key=lambda t: contracts(l, t)[0])


def put_offers(l, plan, buyer):
    offered = {o['playerId'] for o in l.table('contractoffers')}
    # Not for entry-level contracts (their length is fixed), and alike, so that the length is the only difference.
    free = [f for f in l.table('freeagent') if f['availableStatus'] == 1 and f['signedTeamId'] == -1
            and f['restrictedStatus'] == -1 and not f['entryLevelOnly'] and f['posType'] != GOALIE and 26 <= f['age'] <= 31
            and f['playerId'] not in offered and l.player(f['playerId']) and f['expectedCash'] * UNIT < 1500000]
    low, high = l.state(15), l.state(16)
    offers = [('usual', None, 1), ('below the lowest salary', low - 100000, 1)]
    offers += [('%d years' % n, None, n) for n in (2, 7, 8, 9, 15)] + [('above the highest salary', high + 1000000, 1)]
    # From a team with room for all of them: a full one would hide why an offer fails. The last one comes from
    # another team, because it takes the whole room under the cap.
    room = [buyer, OTHER]
    plan['room'] = {t: contracts(l, t) for t in room}
    free.sort(key=lambda f: (-f['playerInterestInTeam%d' % room[0]], abs(f['age'] - 28), -f['overallRtg']))
    rows = l.parts.setdefault(('table', 'contractoffers'), [])
    for (what, dollars, years), f in zip(offers, free):
        team = room[1] if what.startswith('above') else room[0]
        dollars = dollars or int(f['expectedCash'] * UNIT * 1.5) // UNIT * UNIT
        rows.append({'contractdollars': dollars, 'contractis2way': 0, 'contractlength': years, 'factorreasonindex': -1,
                     'isQualifying': 0, 'offerdate': 0, 'playerId': f['playerId'], 'rejectacceptstatus': -1,
                     'statusdate': 0, 'teamId': team, 'teamnotification': -1})
        b = l.player(f['playerId'])
        plan['offers'].append({'what': what, 'team': team, 'player': f['playerId'], 'name': '%s %s' % (b['firstname'], b['lastname']),
                               'age': f['age'], 'dollars': dollars, 'years': years, 'expected': f['expectedCash'] * UNIT,
                               'expectedYears': f['expectedYears'], 'interest': f['playerInterestInTeam%d' % team]})


SPOT = re.compile(r'^(l\d|pk|pp|ot_|s\d|x\d)')


def spots(r):
    return {k: v for k, v in r.items() if SPOT.match(k)}


def swap_players(r, a, b):
    """both players change places everywhere; the changed members with old and new value"""
    out = {}
    for k, v in spots(r).items():
        if v in (a, b):
            r[k] = b if v == a else a
            out[k] = {'old': v, 'new': r[k]}
    return out


def ice(l, player):
    """seconds and games this season, of the year with the most games started last"""
    rows = [x for x in l.table('playerstats/season') if x['playerId'] == player and x['league'] == 0]
    if not rows:
        return [0, 0]
    x = max(rows, key=lambda x: x['year'])
    return [x['playedseconds'], x['games']]


def put_lines(l, plan):
    r = l.roster(SWAPPED)
    a, b = r['l1lw'], r['l4lw']
    changed = swap_players(r, a, b)
    plan['lines'].append({'what': 'first and fourth left wing swapped before the league is loaded', 'team': SWAPPED,
                          'players': [a, b], 'spots': changed, 'ice': [ice(l, a), ice(l, b)]})
    r = l.roster(HOLE)
    was, r['l2c'] = r['l2c'], 0
    plan['lines'].append({'what': 'second centre empty', 'team': HOLE, 'players': [was],
                          'spots': {'l2c': {'old': was, 'new': 0}}, 'ice': [ice(l, was)]})


def put_live(l, plan):
    """changes under a running game: does its advance load the records anew?"""
    traded = {t[k] for t in plan['trades'] for k in ('give', 'get')}
    r = l.roster(ME)
    pairs = [(r[x], r[y]) for x, y in (('l1lw', 'l4lw'), ('l1rw', 'l4rw'), ('l2lw', 'l3lw'), ('l2rw', 'l3rw'))]
    a, b = next(((a, b) for a, b in pairs if a and b and a not in traded and b not in traded), pairs[0])
    changed = swap_players(r, a, b)
    team = l.parts['team', str(ME)]
    old, team['spotlight'] = team['spotlight'], team['spotlight'] % 30 + 1
    mark = {'spotlight': {'old': old, 'new': team['spotlight']}}
    l.head['serverWebEdits'] = {'roster/%d' % ME: {'members': changed}, 'team/%d' % ME: {'members': mark}}
    plan['live'] = {'team': ME, 'players': [a, b], 'spots': changed, 'ice': [ice(l, a), ice(l, b)], 'mark': mark}


# ---- commands

def setup():
    if pids():
        raise SystemExit('a run is set up already: webrun.py clean')
    if sql("SELECT 1 FROM information_schema.schemata WHERE schema_name='%s'" % SCHEMA):
        raise SystemExit('schema %s exists: webrun.py clean' % SCHEMA)
    os.makedirs(os.path.join(WORK, 'data'), exist_ok=True)
    os.makedirs(os.path.join(WORK, 'appdata'), exist_ok=True)
    for exe, cmd in ((SERVER_EXE, 'legacy-connected'), (HELPER_EXE, 'lcconnect')):
        subprocess.run(['go', 'build', '-o', exe, './cmd/' + cmd], cwd=REPO, check=True)
    sql('CREATE SCHEMA ' + SCHEMA)
    server_start()          # makes the tables
    if SEASON:
        server_stop()
        session = operator()
        server_start()
        upload_season(session)
    ids = [int(x) for x in sql(''.join("INSERT INTO %s.accounts (name, approved) VALUES ('%s', now()) RETURNING id;" % (SCHEMA, n)
                                       for n in ('Webrun', 'Webrun2', 'Webrun3', 'Webrun4', 'Webrun5'))).split('\n')]
    server_stop()
    sql('INSERT INTO {0}.leagues (id, head) SELECT id, head FROM public.leagues WHERE id={1};'
        'INSERT INTO {0}.league_parts (league_id, kind, key, data) '
        'SELECT league_id, kind, key, data FROM public.league_parts WHERE league_id={1}'.format(SCHEMA, SOURCE))
    l = League()
    l.head['name'], l.head['mailbox'], l.head['members'] = NAME, [], []
    for k in ('tickBy', 'serverTickBy', 'serverWebEdits'):
        l.head.pop(k, None)
    buyer = buyer_of(l)
    gm, n = {}, 1
    for user, team in zip(ids, (ME, OTHER, SWAPPED, HOLE, buyer)):
        for role in (['commish'] if team == ME else []) + ['player', 'gm']:
            l.head['members'].append({'id': n, 'userId': user, 'teamId': team, 'role': role, 'started': [0, 0], 'ended': [0, 0]})
            gm['commish' if role == 'commish' else team if role == 'gm' else (team, role)] = n
            n += 1
    plan = {'trades': [], 'offers': [], 'lines': [], 'live': None, 'day': l.state(0), 'year': l.state(13)}
    if 'trades' in ONLY:
        put_trades(l, plan, gm)
    if 'offers' in ONLY:
        put_offers(l, plan, buyer)
    if 'lines' in ONLY:
        put_lines(l, plan)
    l.put(('table', 'contractoffers'), *[('roster', str(t)) for t in (SWAPPED, HOLE)])
    save_plan(plan)
    server_start()
    code = subprocess.run([SERVER_EXE, 'device-code', '-database', DATABASE, '-public-url', 'http://localhost:%d' % PORT, 'Webrun'],
                          cwd=WORK, capture_output=True, text=True)
    m = re.search(r"^\w+(?:-\w+)+$", code.stdout, re.M)
    if not m:
        raise SystemExit('no device code: %s' % (code.stderr or 'format not known').strip())
    if not json.loads(helper('claim', '-server', '127.0.0.1:%d' % PORT, '-code', m.group(0))).get('linked'):
        raise SystemExit('the helper could not be linked')
    show_plan(plan)


def save_plan(plan):
    with open(PLAN, 'w', encoding='utf-8') as f:
        json.dump(plan, f, indent=1)


def load_plan():
    with open(PLAN, encoding='utf-8') as f:
        return json.load(f)


def money(d):
    return '$%.3fM' % (d / 1e6)


def show_plan(plan):
    print('day %d, season year %d' % (plan['day'], plan['year']))
    for t in plan['trades']:
        print('trade  mail %d %-34s %s (value %d, %s) for %s (value %d, %s), retained %s' % (
            t['mail'], t['what'], t['names'][0], t['value'][0], money(t['pay'][0] * UNIT), t['names'][1], t['value'][1],
            money(t['pay'][1] * UNIT), money(t['kept'])))
    if 'cap' in plan:
        print('cap    ceiling %s, own roster %s -> %s' % tuple(money(plan['cap'][k]) for k in ('ceiling', 'roster_before', 'roster_after')))
    for t, (n, left) in plan.get('room', {}).items():
        print('room   %s: %d contracts, %s left' % (team_name(int(t)), n, money(left)))
    for o in plan['offers']:
        print('offer  %-26s team %d, %s, %d: %s for %d years (expects %s, %d; interest %d)' % (
            o['what'], o['team'], o['name'], o['age'], money(o['dollars']), o['years'], money(o['expected']), o['expectedYears'], o['interest']))
    for x in plan['lines']:
        print('lines  %s: %s, players %s, %d places' % (team_name(x['team']), x['what'], x['players'], len(x['spots'])))


def helper_start():
    launch('helper', [HELPER_EXE, '-server', '127.0.0.1:%d' % PORT, '-bind', BIND, '-profile', 't32-2026',
                      '-game', os.path.dirname(XBOX_EXE) if GAME == 'xbox' else GAME_DIR],
           WORK, helper_env())
    time.sleep(3)
    if not image(pids()['helper']):
        raise SystemExit('helper ended, see helper.txt in %s' % WORK)


def game_start():
    import menudrive
    if image(pids().get('game') or 0).lower() == 'nhllegacy.exe':
        raise SystemExit('the game of this run is running already')
    open(menudrive.PAD_FILE, 'w').close()
    stale = ('RSX_VBLANK_HZ', 'GCM_FLIP_EVERY', 'NHL_STEP_PACE', 'NHL_SHADOW_SCALE', 'NHL_FX_SCALE', 'PS3_DEBUG')
    env = {k: v for k, v in os.environ.items() if k not in stale}
    env.update(NHL_FULLSCREEN='0', PAD_FILE=menudrive.PAD_FILE, PS3_NET_REDIRECT=BIND, PSNR_SERVER=BIND)
    stamp = time.strftime('webrun_%Y%m%d_%H%M%S')
    logs = os.path.join(GAME_DIR, 'logs')
    p = subprocess.Popen([os.path.join(GAME_DIR, 'NHLLegacy.exe')], cwd=GAME_DIR, env=env,
                         stdout=open(os.path.join(logs, stamp + '.out.log'), 'wb'),
                         stderr=open(os.path.join(logs, stamp + '.err.log'), 'wb'), creationflags=0x00000008)
    keep('game', p.pid)
    os.environ['NHL_PID'] = str(p.pid)
    print('game pid %d, log logs/%s.err.log' % (p.pid, stamp))


def xbox():
    import xboxdrive
    return xboxdrive.Game(WORK, XBOX_EXE, XBOX_DATA, BIND, 'Webrun')


def advancing():
    return bool(League.of_head().get('serverTickBy'))


def drive():
    """menudrive for the game this script started"""
    pid = pids().get('game')
    if not pid or image(pid).lower() != 'nhllegacy.exe':
        raise SystemExit('the game is not running: webrun.py play')
    os.environ['NHL_PID'] = str(pid)
    import menudrive
    return menudrive


XGAME = None


def running_xbox():
    global XGAME
    if XGAME is None:       # started by an earlier call: the hub's menu stands where that one left it
        pid = pids().get('xbox')
        if not pid or image(pid).lower() != 'nhllegacy.exe':
            raise SystemExit('the game is not running: webrun.py play')
        XGAME = xbox()
        XGAME.place = 'Advance'
    return XGAME


def advance(times):
    if GAME == 'xbox':
        g = running_xbox()
        for _ in range(times):
            t, day = time.time(), League.of_head().get('tick')
            g.advance(advancing)
            print('%s advanced from %s, %d s' % (time.strftime('%H:%M:%S'), day, time.time() - t), flush=True)
        return
    md = drive()
    for _ in range(times):
        t = time.time()
        period, games = md.advance()
        print('%s advanced to %s, %d games, %d s' % (time.strftime('%H:%M:%S'), period, games, time.time() - t), flush=True)


def live(plan):
    server_stop()
    l = League()
    put_live(l, plan)
    l.put(('roster', str(ME)), ('team', str(ME)))
    save_plan(plan)
    server_start()
    time.sleep(10)


def play(n):
    plan = load_plan()
    if not image(pids().get('helper') or 0):
        helper_start()
    if GAME == 'xbox':
        global XGAME
        XGAME = xbox()
        keep('xbox', XGAME.start())
        XGAME.boot()
    else:
        import menudrive
        menudrive.start_game = game_start
        menudrive.boot(NAME)
    if 'live' in ONLY and not plan['live']:
        # The hub has loaded the league: from here on its copy is older than the server's. The helper finds the
        # server again by itself.
        live(plan)
        print('live   own lines: %s swapped, mark %s' % (plan['live']['players'], plan['live']['mark']))
    advance(n)
    time.sleep(5)       # the server writes the league a moment later
    report()


def log_lines(*events):
    want = re.compile(r'event=(?:%s)\b' % '|'.join(re.escape(e) for e in events))
    with open(LOG, encoding='utf-8', errors='replace') as f:
        return [line.rstrip() for line in f if want.search(line)]


def report():
    plan, l = load_plan(), League()
    print('\nday %d -> %d' % (plan['day'], l.state(0)))
    left = {m['mailBoxItemId']: m for m in l.head.get('mailbox') or []}
    rejects = [m['metaData'] for m in left.values() if m['mailBoxItemType'] == 'trade_league_reject']
    for t in plan['trades']:
        give, get = l.player(t['give']), l.player(t['get'])
        done = give['proTeamID'] == t['teams'][1] and get['proTeamID'] == t['teams'][0]
        said = any('"playerid":%d' % t['give'] in r.replace(' ', '') for r in rejects)
        print('trade  %-34s %s; item %s; reject notice %s' % (
            t['what'], 'CARRIED OUT' if done else 'not carried out', 'still there' if t['mail'] in left else 'deleted', 'yes' if said else 'no'))
        if done and t['kept']:
            print('       pay %s -> %s (dollars would give %s), retained count %d' % (
                money(t['pay'][0] * UNIT), money(give['contCurrVal'] * UNIT), money(t['pay'][0] * UNIT - t['kept']), give['numRetndSlryTrds']))
            for g in l.table('gmdata'):
                if g['teamId'] == t['teams'][0]:
                    y = plan['year'] - 2015
                    print('       own team retains this year %s, count %d' % (money(g['RetndTrdSlryYr%d' % y]), g['nmRetndSlresYr%d' % y]))
    offers = {(o['playerId'], o['teamId']): o for o in l.table('contractoffers')}
    for o in plan['offers']:
        b, row = l.player(o['player']), offers.get((o['player'], o['team']))
        signed = b['contStatus'] == 0 and b['contCurrLen'] > 0
        print('offer  %-26s %s; row %s' % (
            o['what'], 'SIGNED team %d, %s, %d years' % (b['teamID'], money(b['contCurrVal'] * UNIT), b['contCurrLen']) if signed else 'not signed',
            'status %d, reason %d, notification %d' % (row['rejectacceptstatus'], row['factorreasonindex'], row['teamnotification']) if row else 'gone'))
    for x in plan['lines'] + ([dict(plan['live'], what='own lines swapped under the running game')] if plan['live'] else []):
        r = l.roster(x['team'])
        now = {k: r.get(k) for k in x['spots']}
        print('lines  %s, %s: %d of %d places as set, %d as before' % (
            team_name(x['team']), x['what'], sum(now[k] == v['new'] for k, v in x['spots'].items()), len(now),
            sum(now[k] == v['old'] for k, v in x['spots'].items())))
        for i, was in zip(x['players'], x['ice']):
            s, g = ice(l, i)
            games = g - was[1]
            print('       player %d: %d games, %.1f min a game (before %.1f)' % (
                i, games, (s - was[0]) / 60 / games if games > 0 else 0, was[0] / 60 / was[1] if was[1] else 0))
    if plan['live']:
        v = plan['live']['mark']['spotlight']
        print('mark   team record %r: old %s, web %s, now %s' % ('spotlight', v['old'], v['new'], l.parts['team', str(ME)]['spotlight']))
    print('log:')
    for line in log_lines('league.web.kept', 'league.web.lost', 'league.trade.differs', 'league.advance.finished',
                          'league.advance.failed', 'league.archive.failed', 'league.archive.uncertain'):
        print('  ' + line[:300])


def season():
    first = League().state(13)
    began = time.time()
    for _ in range(60):
        advance(1)
        time.sleep(3)
        if League().state(13) != first:
            advance(1)
            break
    else:
        raise SystemExit('no new season after 60 periods')
    print('season changed, %d min' % ((time.time() - began) / 60))
    time.sleep(5)
    archive()


def archive():
    for t in ('archive_seasons', 'archive_games', 'archive_events'):
        print('%s: %s rows' % (t, sql('SELECT count(*) FROM %s.%s' % (SCHEMA, t))))
    lines = log_lines('league.archive.season', 'league.archive.failed', 'league.archive.uncertain',
                      'league.archive.incomplete', 'league.archive.delayed')
    print('\n'.join('  ' + x[:300] for x in lines[:40]) or '  no archive line in the log')
    print('  %d lines' % len(lines))


def stop():
    end('game', 'NHLLegacy.exe')
    end('xbox', 'nhllegacy.exe')
    end('helper', os.path.basename(HELPER_EXE))
    server_stop()


def clean():
    stop()
    sql('DROP SCHEMA IF EXISTS %s CASCADE' % SCHEMA)
    shutil.rmtree(WORK, ignore_errors=True)


def main(argv):
    cmd = argv[1] if len(argv) > 1 else ''
    if cmd == 'play':
        play(int(argv[2]) if len(argv) > 2 else 1)
    elif cmd in ('setup', 'report', 'season', 'archive', 'stop', 'clean'):
        globals()[cmd]()
    else:
        print(__doc__)


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    main(sys.argv)
