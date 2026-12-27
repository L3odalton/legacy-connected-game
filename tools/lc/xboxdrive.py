"""Drive the Xbox 360 build's menus: presses through its dev pad (NHL_DEV_PAD), each step confirmed by the
ActionScript trace in its log (NHL_APT_TRACE) or by the server's own state. No pictures, no window (NHL_HEADLESS).

The way to a league: PLAY, ONLINE, GM CONNECTED, the league. It cannot read which entry has the focus, only which
screen, menu or dialog came up. Used by webrun.py.
"""
import os
import re
import subprocess
import time

# The hub's menu wraps around. Schedule is not in it before the season has games.
MENU = ['Mailbox', 'Members', 'GmOptions', 'Trade', 'Coaching', 'Stats', 'Schedule', 'Advance']
MENU_OPEN = 'Flow menu change: true'


class Game:
    def __init__(self, work, exe, data, address, name):
        """work: folder for the profile, pad file and log; address: where the helper listens; name: the account"""
        self.log, self.pad = os.path.join(work, 'xbox.log'), os.path.join(work, 'xpad.txt')
        self.work, self.exe, self.data, self.address, self.name = work, exe, data, address, name
        self.place = 'Mailbox'
        self.process = None

    def start(self):
        for f in (self.log, self.pad):
            open(f, 'w').close()
        user = os.path.join(self.work, 'xuser')
        os.makedirs(user, exist_ok=True)
        with open(os.path.join(user, 'language.txt'), 'w') as f:
            f.write('0')
        env = {k: v for k, v in os.environ.items() if not re.match(r'(NHL|REX)_', k)}
        env.update(NHL_ONLINE='1', NHL_SCHEDULE_OFFLINE='1', NHL_ONLINE_SERVER=self.address, NHL_ONLINE_IP=self.address,
                   NHL_ONLINE_TUNNEL=self.address + ':47801', NHL_PROFILE_NAME=self.name, NHL_DEV_PAD=self.pad,
                   NHL_INPUT_FOCUS='0', NHL_HEADLESS='1', NHL_APT_TRACE='1', NHL_MUTE='1', NHL_FPS_CAP='60', NHL_VK_BACKEND='1',
                   NHL_VK_WINDOW='1280x720', NHL_VK_FULLSCREEN='0')
        self.process = subprocess.Popen([self.exe, '--game_data_root', self.data, '--user_data_root', user,
                                         '--log_file', self.log], cwd=self.work, env=env)
        return self.process.pid

    def keys(self, text):
        """"DOWN*7;A;wait 2500": presses 350 ms apart, a press during a transition is dropped"""
        lines = []
        for k in text.split(';'):
            name, _, times = k.strip().partition('*')
            if name:
                for _ in range(int(times or 1)):
                    lines += [name] if name.startswith('wait') else [name, 'wait 350']
        for _ in range(20):
            try:
                with open(self.pad, 'a', newline='') as f:
                    f.write('\r\n'.join(lines) + '\r\n')
                return
            except OSError:
                time.sleep(0.1)
        raise SystemExit('pad file stays locked')

    def size(self):
        return os.path.getsize(self.log) if os.path.exists(self.log) else 0

    def since(self, at):
        if self.process and self.process.poll() is not None:
            raise SystemExit('the game has ended, see %s' % self.log)
        with open(self.log, 'rb') as f:
            f.seek(at if at <= self.size() else 0)
            return f.read().decode('utf-8', 'replace')

    def go(self, what, keys, until, limit=20, tries=1, optional=False):
        for _ in range(tries):
            at = self.size()
            self.keys(keys)
            end = time.time() + limit
            while time.time() < end:
                if re.search(until, self.since(at)):
                    return True
                time.sleep(0.3)
        if optional:
            return False
        raise SystemExit('not reached: %s' % what)

    def quiet(self, still=2.0, limit=90):
        """until the game has had no run of requests to the server for a while: the game drops presses meanwhile"""
        at, asked, began = self.size(), [], time.time()
        while time.time() - began < limit:
            time.sleep(0.25)
            now = time.time()
            asked = [t for t in asked if t > now - still] + [now] * len(re.findall(r'onNetworkEvent \[EVENT_NETWORK_START', self.since(at)))
            at = self.size()
            if now - began >= still and len(asked) <= still * 1.3 + 1:
                return
        raise SystemExit('the game still loads after %d s' % limit)

    def boot(self):
        """to the hub of the account's first league"""
        end, last = time.time() + 180, 0
        while MENU_OPEN not in self.since(0):
            if time.time() > end:
                raise SystemExit('main menu not reached')
            if time.time() - last > 3:
                last, log = time.time(), self.since(0)
                # A at the language and on the first-run screens, START at the title
                self.keys('A' if 'hospitalitySettings/' in log or 'nhlng.db' not in log else 'START')
            time.sleep(0.5)
        time.sleep(4)
        if 'newLabelText = PLAY,' not in self.since(0):     # a late press of the loop above opens it as well
            self.go('PLAY', 'A', 'newLabelText = PLAY,', 15)
        time.sleep(1.5)
        self.go('ONLINE', 'DOWN*3;A', 'newLabelText = ONLINE,', 15)
        time.sleep(1.5)
        self.go('GM CONNECTED', 'A', 'newLabelText = GM CONNECTED,', 15)
        time.sleep(1.5)
        self.go('the leagues', 'A', r'changeMainScreen\(\).*MudMyDynasties', 40)
        self.quiet(3)
        self.go('the hub', 'A', r'changeMainScreen\(\).*MudHubScreen', 60)
        self.quiet(4)

    def ask(self):
        """opens the hub's menu and presses Advance, up to the question whether to"""
        steps = MENU.index('Advance') - MENU.index(self.place)
        for down in ([steps, steps - 1] if steps else [0]):     # one entry less without Schedule
            self.go("the hub's menu", 'START', MENU_OPEN, 10, 3)
            time.sleep(2)
            if self.go('', ('DOWN*%d;wait 300;' % down if down else '') + 'A', 'advancing the tick', 8 + down / 2, optional=True):
                self.place = 'Advance'
                return
            self.keys('B;wait 1500;B')      # one too far is the mailbox, where the mark is again then
            time.sleep(4)
            self.quiet()
        raise SystemExit('Advance not found in the hub menu')

    def advance(self, running, limit=1800):
        """one advance from the hub; running() tells whether the server has one under way"""
        for _ in range(3):
            self.ask()
            self.keys('wait 800;UP;wait 400;A')     # the mark is on Cancel
            end = time.time() + 15
            while time.time() < end:
                if running():
                    break
                time.sleep(0.4)
            else:
                self.keys('B;wait 1500;B')
                time.sleep(4)
                self.quiet()
                continue
            end = time.time() + limit
            while running():
                self.since(self.size())             # raises when the game is gone
                if time.time() > end:
                    raise SystemExit('advance did not finish in %d s' % limit)
                time.sleep(1)
            self.quiet(5)
            return
        raise SystemExit('advance did not start')
