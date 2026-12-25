#!/usr/bin/env python3
"""PTY-driven smoke test for the btui chrome (tab bar, toolbar, address bar, settings).

Usage: python3 tests/tui_smoke.py [path-to-btui]
Spawns btui on a pseudo-terminal, feeds keys/mouse sequences and interprets the
ANSI output into a cell grid so assertions can look at the rendered screen.
"""
import fcntl, os, pty, select, signal, struct, sys, termios, time, unicodedata

W, H = 80, 24
BTUI = (sys.argv[1] if len(sys.argv) > 1 else None) or os.environ.get('BTUI_BIN') or './build/btui'

class Grid:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.clear()
        self.cx = self.cy = 0
    def clear(self):
        self.cells = [[' '] * self.w for _ in range(self.h)]
    def put(self, ch):
        if self.cy < 0 or self.cy >= self.h or self.cx < 0 or self.cx >= self.w:
            self.cx += 1
            return
        self.cells[self.cy][self.cx] = ch
        self.cx += 1
    def text(self, row):
        return ''.join(self.cells[row]).rstrip()
    def dump(self, rows=None):
        return '\n'.join(f'{i:2d}|' + self.text(i) for i in (rows if rows is not None else range(self.h)))

class Ansi:
    def __init__(self, g):
        self.g = g
        self.buf = b''
        self.state = 0
        self.csi = b''
    def feed(self, data):
        b = self.buf + data
        i = 0
        n = len(b)
        while i < n:
            c = b[i]
            if self.state == 0:
                if c == 0x1b:
                    self.state = 1; i += 1
                elif c == 0x0d:
                    self.g.cx = 0; i += 1
                elif c == 0x0a:
                    self.g.cy += 1; i += 1
                elif c < 0x20:
                    i += 1
                else:
                    ln = 1
                    if c >= 0xf0: ln = 4
                    elif c >= 0xe0: ln = 3
                    elif c >= 0xc0: ln = 2
                    if i + ln > n:
                        break
                    try:
                        ch = b[i:i+ln].decode('utf-8')
                    except Exception:
                        ch = '?'; ln = 1
                    wide = unicodedata.east_asian_width(ch[0]) in ('W', 'F')
                    self.g.put(ch)
                    if wide:
                        self.g.put('')
                    i += ln
            elif self.state == 1:
                if c == ord('['):
                    self.state = 2; self.csi = b''; i += 1
                elif c == ord(']'):
                    self.state = 3; i += 1
                else:
                    self.state = 0; i += 1
            elif self.state == 2:
                if 0x40 <= c <= 0x7e:
                    self.handle_csi(self.csi.decode('latin1'), chr(c))
                    self.state = 0; i += 1
                else:
                    self.csi += bytes([c]); i += 1
            else:
                if c == 0x07:
                    self.state = 0; i += 1
                elif c == 0x1b:
                    self.state = 1; i += 1
                else:
                    i += 1
        self.buf = b[i:]
    def handle_csi(self, params, fin):
        g = self.g
        if fin in 'Hf':
            parts = params.split(';') if params else ['1', '1']
            try:
                r = int(parts[0]) if parts[0] else 1
                c = int(parts[1]) if len(parts) > 1 and parts[1] else 1
            except ValueError:
                r, c = 1, 1
            g.cy, g.cx = r - 1, c - 1
        elif fin == 'J':
            g.clear()

class Session:
    def __init__(self, extra_env=None):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            env = dict(os.environ)
            env['TERM'] = 'xterm-256color'
            env['COLORTERM'] = 'truecolor'
            env.pop('NO_COLOR', None)
            if extra_env:
                env.update(extra_env)
            os.execve(BTUI, [BTUI], env)
        self.set_size(W, H)
        self.g = Grid(W, H)
        self.ansi = Ansi(self.g)
        self.raw = b''
    def set_size(self, w, h):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack('HHHH', h, w, 0, 0))
    def read(self, timeout=0.25):
        end = time.time() + timeout
        got = False
        while True:
            rem = end - time.time()
            if rem <= 0:
                break
            r, _, _ = select.select([self.fd], [], [], rem)
            if not r:
                break
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            self.raw += data
            self.ansi.feed(data)
            got = True
        return got
    def send(self, s, wait=0.25):
        os.write(self.fd, s.encode() if isinstance(s, str) else s)
        time.sleep(0.05)
        self.read(wait)
    def wait_exit(self, timeout=2.0):
        end = time.time() + timeout
        while time.time() < end:
            self.read(0.1)
            try:
                pid, st = os.waitpid(self.pid, os.WNOHANG)
            except ChildProcessError:
                return 0, 0
            if pid != 0:
                return pid, st
        return 0, None
    def resize(self, w, h):
        self.set_size(w, h)
        os.kill(self.pid, signal.SIGWINCH)
        time.sleep(0.05)
        self.g = Grid(w, h)
        self.ansi = Ansi(self.g)
        self.read(0.35)
    def close(self):
        try:
            os.close(self.fd)
        except OSError:
            pass

fails = []
def check(cond, msg):
    print(('PASS ' if cond else 'FAIL ') + msg)
    if not cond:
        fails.append(msg)

def menu_dump(s):
    return s.g.dump(rows=range(2, 14))

# ---------------------------------------------------------------- main flow
s = Session()
s.read(0.6)
check('New Tab' in s.g.text(0) and '+' in s.g.text(0), 'row 0: tab bar with active tab and + button')
row1 = s.g.text(1)
check('←' in row1 and '→' in row1 and '⟳' in row1 and '⚙' in row1, 'row 1: back/forward/reload buttons and gear')
check('btui://newtab' in row1, 'row 1: address field shows start URL')
check('New Tab' in s.g.dump(rows=range(2, 10)), 'page area shows the New Tab page')

# address bar editing
s.send('\x0c', 0.2)                         # Ctrl-L: focus + select all
s.send('abc', 0.15)                         # replaces selection
check('abc' in s.g.text(1) and 'btui' not in s.g.text(1), 'typing replaces the selected URL')
s.send('\x1b[D', 0.1)                       # Left
s.send('Z', 0.1)                            # insert in the middle
check('abZc' in s.g.text(1), 'Left + typing inserts at the cursor')
s.send('\x7f', 0.1)                         # Backspace
s.send('\x1b[H', 0.1)                       # Home
s.send('1', 0.1)                            # insert at start
check('1abc' in s.g.text(1), 'Home + typing inserts at the start')
s.send('\x1b[3~', 0.1)                      # Delete
check('1bc' in s.g.text(1), 'Delete removes the character under the cursor')
s.send('\x15', 0.1)                         # Ctrl-U clears before cursor (cursor at 1)
s.send('\x1b[F', 0.1)                       # End
s.send('\x1b', 0.25)                        # Esc cancels editing
check('btui://newtab' in s.g.text(1), 'Esc cancels editing and restores the URL')

# navigate to a URL, history back/forward, reload
s.send('\x0c', 0.2)
s.send('example.com', 0.15)
s.send('\r', 0.3)
check('example.com' in s.g.text(0), 'navigating sets the tab title')
check('https://example.com' in s.g.text(1), 'bare host is normalized to https')
check('https://example.com' in s.g.dump(rows=range(2, 6)), 'page area shows the new URL')
s.send('\x1b[1;3D', 0.25)                   # Alt-Left
check('New Tab' in s.g.text(0) and 'btui://newtab' in s.g.text(1), 'Alt-Left goes back')
s.send('\x1b[1;3C', 0.25)                   # Alt-Right
check('example.com' in s.g.text(0), 'Alt-Right goes forward')
s.send('H', 0.2); check('New Tab' in s.g.text(0), 'H goes back')
s.send('L', 0.2); check('example.com' in s.g.text(0), 'L goes forward')
s.send('r', 0.2); check('example.com' in s.g.text(0), 'r reloads')

# tabs
s.send('t', 0.25)
check(s.g.text(0).count('×') == 2 and 'New Tab' in s.g.text(0), 't opens a new active tab')
s.send('1', 0.2)
check('example.com' in s.g.text(0).split('×')[0], '1 switches to tab 1')
s.send('2', 0.2)
check('New Tab' in s.g.text(0), '2 switches to tab 2')
s.send('T', 0.2)                            # reopen with nothing closed: no-op
check(s.g.text(0).count('×') == 2, 'T with no closed tab is a no-op')

# search from the address bar
s.send('g', 0.2)
s.send('terminal browser', 0.15)
s.send('\r', 0.3)
check('duckduckgo.com/?q=terminal+browser' in s.g.text(1), 'plain query searches with DuckDuckGo')
s.send('x', 0.3)                            # close tab 2 -> tab 1 active
check(s.g.text(0).count('×') == 1 and 'example.com' in s.g.text(0), 'x closes the active tab')
s.send('T', 0.25)                           # reopen closed tab (search tab) after current
check(s.g.text(0).count('×') == 2, 'T reopens the closed tab')

# settings menu via keyboard
s.send('?', 0.25)
d = menu_dump(s)
check('Settings' in d and 'Search engine' in d and 'DuckDuckGo' in d, '? opens settings menu (search engine row)')
check('Theme' in d and 'Default' in d, 'menu shows theme row')
check('Set home to current page' in d and 'About btui' in d and 'Close' in d, 'menu shows action rows')
s.send('\r', 0.2)                           # cycle search engine forward
check('Google' in menu_dump(s), 'Enter cycles the search engine to Google')
s.send('\x1b[B', 0.12)                      # Down -> Theme
s.send('\r', 0.25)                          # High contrast
check('High contrast' in menu_dump(s), 'Enter on Theme switches to High contrast')
check(b'48;5;226' in s.raw[-4096:], 'theme change emits the high-contrast palette')
s.send('\x1b[D', 0.2)                       # Left -> back to Default
check('Default' in menu_dump(s), 'Left cycles the theme back to Default')
s.send('\x1b[B', 0.12)                      # Set home row
s.send('\r', 0.25)
check('Settings' not in menu_dump(s), 'Enter on Set home closes the menu')
check('Home page set to' in s.g.dump(rows=range(18, 24)), 'setting home shows a notice')
s.send('\x1b', 0.2)                         # any key clears the notice

# search with the new engine (Google)
s.send('g', 0.2)
s.send('btui test', 0.15)
s.send('\r', 0.3)
check('google.com/search?q=btui+test' in s.g.text(1), 'search uses the selected engine and encodes spaces')

# mouse: gear click, menu item click, tab click and × click
s.send('\x1b[<0;78;2M\x1b[<0;78;2m', 0.3)
check('Settings' in menu_dump(s), 'clicking the gear opens settings')
s.send('\x1b[<0;77;8M\x1b[<0;77;8m', 0.3)   # "About btui" item
check('About' in s.g.dump(rows=range(4, 20)), 'clicking About btui opens the about dialog')
s.send('\r', 0.25)
check('About' not in s.g.dump(rows=range(4, 20)), 'Enter closes the about dialog')
s.send('\x1b[<0;78;2M\x1b[<0;78;2m', 0.3)   # gear again
close_y = None
for y in range(2, 14):
    if 'Close' in s.g.text(y):
        close_y = y
        break
check(close_y is not None, 'Close item is visible in the menu')
if close_y is not None:
    col = s.g.text(close_y).find('Close')
    s.send(f'\x1b[<0;{col+2};{close_y+1}M\x1b[<0;{col+2};{close_y+1}m', 0.25)
    check('Settings' not in menu_dump(s), 'clicking Close closes the menu')

row0 = s.g.text(0)
xs = [i for i, ch in enumerate(row0) if ch == '×']
if len(xs) == 2:
    s.send(f'\x1b[<0;{xs[0]+1};1M\x1b[<0;{xs[0]+1};1m', 0.3)   # click first tab's ×
    check(s.g.text(0).count('×') == 1, 'clicking × closes that tab')
    check('google.com' in s.g.text(1), 'the other tab becomes visible')
else:
    check(False, 'expected two tabs before tab-click test, saw ' + row0)
# click the + button (just right of the last tab's ×)
row0 = s.g.text(0)
plus_col = row0.find('+')
if plus_col >= 0:
    n_before = row0.count('×')
    s.send(f'\x1b[<0;{plus_col+1};1M\x1b[<0;{plus_col+1};1m', 0.3)
    check(s.g.text(0).count('×') == n_before + 1, 'clicking + opens a new tab')
# click the address field to focus, then page to blur
s.send('\x1b[<0;30;2M\x1b[<0;30;2m', 0.2)
s.send('abc', 0.15)                          # replaces selected URL
check('abc' in s.g.text(1), 'clicking the address field focuses it')
s.send('\x1b[<0;10;12M\x1b[<0;10;12m', 0.2)
check('abc' not in s.g.text(1), 'clicking the page leaves editing')

# resize
s.resize(100, 30)
row1 = s.g.text(1)
check('⚙' in row1 and row1.index('⚙') >= 95, 'layout reflows on resize to 100x30')

# quit with q; terminal must be restored
os.write(s.fd, b'q')
pid, st = s.wait_exit(2.0)
check(pid == s.pid and os.WIFEXITED(st) and os.WEXITSTATUS(st) == 0, 'q exits cleanly with status 0')
check(b'\x1b[?1049l' in s.raw[-200:] and b'\x1b[?25h' in s.raw[-200:], 'alt screen and cursor restored on exit')
s.close()

# ---------------------------------------------------------------- closing the last tab quits
s = Session(); s.read(0.5)
os.write(s.fd, b'x')
pid, st = s.wait_exit(2.0)
check(pid == s.pid and os.WIFEXITED(st), 'x on the last tab quits')
s.close()

# ---------------------------------------------------------------- Ctrl-C quits from page focus
s = Session(); s.read(0.5)
os.write(s.fd, b'\x03')
pid, st = s.wait_exit(2.0)
check(pid == s.pid and os.WIFEXITED(st), 'Ctrl-C quits from page focus')
s.close()

# ---------------------------------------------------------------- SIGTERM restores the terminal
s = Session(); s.read(0.5)
os.kill(s.pid, signal.SIGTERM)
pid, st = s.wait_exit(2.0)
check(pid == s.pid and os.WIFSIGNALED(st) and os.WTERMSIG(st) == signal.SIGTERM, 'SIGTERM terminates via default handler')
check(b'\x1b[?1049l' in s.raw, 'terminal restore sequence emitted on SIGTERM')
s.close()

# ---------------------------------------------------------------- NO_COLOR forces the mono theme
s = Session({'NO_COLOR': '1'}); s.read(0.6)
check(b'38;5;' not in s.raw, 'NO_COLOR=1 emits no indexed colours')
s.send('?', 0.25)
check('Mono' in menu_dump(s), 'NO_COLOR starts in the Mono theme')
os.write(s.fd, b'\x1b')
s.send('q', 0.2)
s.wait_exit(1.0)
s.close()

# ---------------------------------------------------------------- search with empty address -> home
s = Session(); s.read(0.5)
s.send('\x0c', 0.2)
s.send('example.com', 0.15)
s.send('\r', 0.3)
s.send('\x0c', 0.2)          # select all
s.send('\x15', 0.15)         # clear (selected -> empty)
s.send('\r', 0.3)            # empty input -> home page
check('New Tab' in s.g.text(0), 'empty address + Enter goes to the home page')
os.write(s.fd, b'q'); s.wait_exit(1.0); s.close()

print()
print('RESULT:', 'ALL PASS' if not fails else f'{len(fails)} FAILED: {fails}')
sys.exit(1 if fails else 0)
