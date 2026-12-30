#!/usr/bin/env python3
"""PTY-driven smoke test for btui: chrome (tabs, toolbar, address bar, settings),
page cursor, mouse selection/copy, wheel scrolling and page input capture.

Usage: python3 tests/tui_smoke.py [path-to-btui]
Spawns btui on a pseudo-terminal, feeds keys/mouse sequences and interprets the
ANSI output into a cell grid (text, reverse and background attributes) so
assertions can look at the rendered screen.
"""
import base64, fcntl, http.server, os, pty, select, signal, socket, struct, sys, termios, threading, time, unicodedata

W, H = 80, 24
BTUI = (sys.argv[1] if len(sys.argv) > 1 else None) or os.environ.get('BTUI_BIN') or './build/btui'
# Sanitizer builds render much slower; give polling predicates more time.
SLOW_FACTOR = 30 if 'asan' in BTUI.lower() else 1

class Grid:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.clear()
        self.cx = self.cy = 0
    def clear(self):
        self.cells = [[' '] * self.w for _ in range(self.h)]
        self.rev = [[False] * self.w for _ in range(self.h)]
        self.bg = [[None] * self.w for _ in range(self.h)]
        self.fg = [[None] * self.w for _ in range(self.h)]
    def put(self, ch, rev=False, bg=None, fg=None):
        if self.cy < 0 or self.cy >= self.h or self.cx < 0 or self.cx >= self.w:
            self.cx += 1
            return
        self.cells[self.cy][self.cx] = ch
        self.rev[self.cy][self.cx] = rev
        self.bg[self.cy][self.cx] = bg
        self.fg[self.cy][self.cx] = fg
        self.cx += 1
    def text(self, row):
        return ''.join(self.cells[row]).rstrip()
    def dump(self, rows=None):
        return '\n'.join(f'{i:2d}|' + self.text(i) for i in (rows if rows is not None else range(self.h)))
    def rev_cells(self, row):
        """Columns of reverse-video cells (the page cursor is drawn reversed)."""
        return [x for x in range(self.w) if self.rev[row][x]]
    def sel_cells(self, row):
        """Columns of selected cells (default theme selection background = 153)."""
        return [x for x in range(self.w) if self.bg[row][x] == 153]

class Ansi:
    def __init__(self, g):
        self.g = g
        self.buf = b''
        self.state = 0
        self.csi = b''
        self.rev = False
        self.bg = None
        self.fg = None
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
                    self.g.put(ch, self.rev, self.bg, self.fg)
                    if wide:
                        self.g.put('', self.rev, self.bg, self.fg)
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
        elif fin == 'm' and params[:1] not in ('?', '>', '<', '='):
            ps = [int(q) if q else 0 for q in params.split(';')] if params else [0]
            k = 0
            while k < len(ps):
                q = ps[k]
                if q == 0:
                    self.rev = False; self.bg = None; self.fg = None
                elif q == 39:
                    self.fg = None
                elif q == 49:
                    self.bg = None
                elif q == 7:
                    self.rev = True
                elif q == 27:
                    self.rev = False
                elif q in (38, 48) and k + 2 < len(ps) and ps[k + 1] == 5:
                    if q == 48: self.bg = ps[k + 2]
                    else: self.fg = ps[k + 2]
                    k += 2
                k += 1

class Session:
    def __init__(self, extra_env=None, args=None):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            env = dict(os.environ)
            env['TERM'] = 'xterm-256color'
            env['COLORTERM'] = 'truecolor'
            env.pop('NO_COLOR', None)
            if extra_env:
                env.update(extra_env)
            os.execve(BTUI, [BTUI] + list(args or []), env)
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
        end = time.time() + timeout * SLOW_FACTOR
        while time.time() < end:
            self.read(0.05)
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

def wait_until(s, pred, timeout=5.0):
    end = time.time() + timeout * SLOW_FACTOR
    while time.time() < end:
        s.read(0.05)
        if pred():
            return True
    return pred()

def is_example_tab(t):
    # example.com's <title> is "Example Domain"; without a title (or offline)
    # the tab falls back to the host name.
    return 'example.com' in t or 'Example Domain' in t

def address_focused(s):
    # The toolbar address field draws its text in reverse when focused.
    return bool(s.g.rev_cells(1))

# ---------------------------------------------------------------- main flow
s = Session()
check(wait_until(s, lambda: 'New Tab' in s.g.text(0) and '+' in s.g.text(0), 6.0),
      'row 0: tab bar with active tab and + button')
row1 = s.g.text(1)
check('←' in row1 and '→' in row1 and '⟳' in row1 and '⚙' in row1, 'row 1: back/forward/reload buttons and gear')
check('btui://newtab' in row1, 'row 1: address field shows start URL')
check('New Tab' in s.g.dump(rows=range(2, 10)), 'page area shows the New Tab page')

# address bar editing
s.send('\x0c', 0.2)                         # Ctrl-L: focus + select all
s.send('abc', 0.15)                         # replaces selection
check(wait_until(s, lambda: 'abc' in s.g.text(1) and 'btui' not in s.g.text(1), 2.0),
      'typing replaces the selected URL')
s.send('\x1b[D', 0.1)                       # Left
s.send('Z', 0.1)                            # insert in the middle
check(wait_until(s, lambda: 'abZc' in s.g.text(1), 2.0), 'Left + typing inserts at the cursor')
s.send('\x7f', 0.1)                         # Backspace
s.send('\x1b[H', 0.1)                       # Home
s.send('1', 0.1)                            # insert at start
check(wait_until(s, lambda: '1abc' in s.g.text(1), 2.0), 'Home + typing inserts at the start')
s.send('\x1b[3~', 0.1)                      # Delete
check(wait_until(s, lambda: '1bc' in s.g.text(1), 2.0), 'Delete removes the character under the cursor')
s.send('\x15', 0.1)                         # Ctrl-U clears before cursor (cursor at 1)
s.send('\x1b[F', 0.1)                       # End
s.send('\x1b', 0.25)                        # Esc cancels editing
check(wait_until(s, lambda: 'btui://newtab' in s.g.text(1), 2.0),
      'Esc cancels editing and restores the URL')

# navigate to a URL, history back/forward, reload
s.send('\x0c', 0.2)
s.send('example.com', 0.15)
s.send('\r', 0.3)
check(wait_until(s, lambda: is_example_tab(s.g.text(0)), 6.0), 'navigating sets the tab title')
check(wait_until(s, lambda: 'https://example.com' in s.g.text(1), 6.0), 'bare host is normalized to https')
check(wait_until(s, lambda: 'https://example.com' in s.g.dump(rows=range(2, 6)), 6.0), 'page area shows the new URL')
s.send('\x1b[1;3D', 0.25)                   # Alt-Left
check(wait_until(s, lambda: 'New Tab' in s.g.text(0) and 'btui://newtab' in s.g.text(1), 6.0), 'Alt-Left goes back')
s.send('\x1b[1;3C', 0.25)                   # Alt-Right
check(wait_until(s, lambda: is_example_tab(s.g.text(0)), 6.0), 'Alt-Right goes forward')
s.send('H', 0.2); check(wait_until(s, lambda: 'New Tab' in s.g.text(0), 6.0), 'H goes back')
s.send('L', 0.2); check(wait_until(s, lambda: is_example_tab(s.g.text(0)), 6.0), 'L goes forward')
s.send('r', 0.2); check(wait_until(s, lambda: is_example_tab(s.g.text(0)), 6.0), 'r reloads')

# tabs
s.send('t', 0.25)
check(wait_until(s, lambda: s.g.text(0).count('×') == 2 and 'New Tab' in s.g.text(0), 6.0), 't opens a new active tab')
s.send('1', 0.2)
check(wait_until(s, lambda: is_example_tab(s.g.text(0).split('×')[0]), 6.0), '1 switches to tab 1')
s.send('2', 0.2)
check(wait_until(s, lambda: 'New Tab' in s.g.text(0), 6.0), '2 switches to tab 2')
s.send('T', 0.2)                            # reopen with nothing closed: no-op
check(wait_until(s, lambda: s.g.text(0).count('×') == 2, 6.0), 'T with no closed tab is a no-op')

# search from the address bar
s.send('g', 0.2)
wait_until(s, lambda: address_focused(s), 6.0)
s.send('terminal browser', 0.15)
s.send('\r', 0.3)
check(wait_until(s, lambda: 'html.duckduckgo.com/html/?q=terminal+browser' in s.g.text(1), 6.0), 'plain query searches with DuckDuckGo')
s.send('x', 0.3)                            # close tab 2 -> tab 1 active
check(wait_until(s, lambda: s.g.text(0).count('×') == 1 and is_example_tab(s.g.text(0)), 6.0), 'x closes the active tab')
s.send('T', 0.25)                           # reopen closed tab (search tab) after current
check(wait_until(s, lambda: s.g.text(0).count('×') == 2), 'T reopens the closed tab')

# settings menu via keyboard
s.send('?', 0.25)
check(wait_until(s, lambda: 'Settings' in menu_dump(s)), '? opens the settings menu')
d = menu_dump(s)
check('Settings' in d and 'Search engine' in d and 'DuckDuckGo' in d, '? opens settings menu (search engine row)')
check('Theme' in d and 'Default' in d, 'menu shows theme row')
check('Character width' in d and '8 px' in d and 'Character height' in d and '18 px' in d, 'menu shows character calibration rows')
check('Set home to current page' in d and 'About btui' in d and 'Close' in d, 'menu shows action rows')
s.send('\r', 0.2)                           # cycle search engine forward
check(wait_until(s, lambda: 'Google' in menu_dump(s)), 'Enter cycles the search engine to Google')
s.send('\x1b[B', 0.12)                      # Down -> Theme
s.send('\r', 0.25)                          # High contrast
check(wait_until(s, lambda: 'High contrast' in menu_dump(s)), 'Enter on Theme switches to High contrast')
check(wait_until(s, lambda: b'48;5;226' in s.raw[-8192:]), 'theme change emits the high-contrast palette')
s.send('\x1b[D', 0.2)                       # Left -> back to Default
check(wait_until(s, lambda: 'Default' in menu_dump(s)), 'Left cycles the theme back to Default')
for _ in range(3):
    s.send('\x1b[B', 0.12)                  # Down past the calibration rows
s.send('\r', 0.25)                          # Set home row
check(wait_until(s, lambda: 'Settings' not in menu_dump(s), 6.0), 'Enter on Set home closes the menu')
check(wait_until(s, lambda: 'Home page set to' in s.g.dump(rows=range(18, 24)), 6.0), 'setting home shows a notice')
s.send('\x1b', 0.2)                         # any key clears the notice
wait_until(s, lambda: 'Home page set to' not in s.g.dump(rows=range(18, 24)), 6.0)

# search with the new engine (Google)
s.send('g', 0.2)
wait_until(s, lambda: address_focused(s), 6.0)
s.send('btui test', 0.15)
s.send('\r', 0.3)
check(wait_until(s, lambda: 'google.com/search?q=btui+test' in s.g.text(1), 6.0), 'search uses the selected engine and encodes spaces')

# mouse: gear click, menu item click, tab click and × click
s.send('\x1b[<0;78;2M\x1b[<0;78;2m', 0.3)
check(wait_until(s, lambda: 'Settings' in menu_dump(s), 6.0), 'clicking the gear opens settings')
s.send('\x1b[<0;77;10M\x1b[<0;77;10m', 0.3)  # "About btui" item
check(wait_until(s, lambda: 'About' in s.g.dump(rows=range(4, 20)), 6.0), 'clicking About btui opens the about dialog')
s.send('\r', 0.25)
check(wait_until(s, lambda: 'About' not in s.g.dump(rows=range(4, 20)), 6.0), 'Enter closes the about dialog')
s.send('\x1b[<0;78;2M\x1b[<0;78;2m', 0.3)   # gear again
def close_item_y():
    for y in range(2, 14):
        if 'Close' in s.g.text(y):
            return y
    return None
wait_until(s, lambda: close_item_y() is not None, 6.0)
close_y = close_item_y()
check(close_y is not None, 'Close item is visible in the menu')
if close_y is not None:
    col = s.g.text(close_y).find('Close')
    s.send(f'\x1b[<0;{col+2};{close_y+1}M\x1b[<0;{col+2};{close_y+1}m', 0.25)
    check(wait_until(s, lambda: 'Settings' not in menu_dump(s), 6.0), 'clicking Close closes the menu')

wait_until(s, lambda: s.g.text(0).count('×') == 2, 6.0)
row0 = s.g.text(0)
xs = [i for i, ch in enumerate(row0) if ch == '×']
if len(xs) == 2:
    s.send(f'\x1b[<0;{xs[0]+1};1M\x1b[<0;{xs[0]+1};1m', 0.3)   # click first tab's ×
    check(wait_until(s, lambda: s.g.text(0).count('×') == 1, 6.0), 'clicking × closes that tab')
    check(wait_until(s, lambda: 'google.com' in s.g.text(1), 6.0), 'the other tab becomes visible')
else:
    check(False, 'expected two tabs before tab-click test, saw ' + row0)
# click the + button (just right of the last tab's ×)
row0 = s.g.text(0)
plus_col = row0.find('+')
if plus_col >= 0:
    n_before = row0.count('×')
    s.send(f'\x1b[<0;{plus_col+1};1M\x1b[<0;{plus_col+1};1m', 0.3)
    check(wait_until(s, lambda: s.g.text(0).count('×') == n_before + 1, 6.0), 'clicking + opens a new tab')
# click the address field to focus, then page to blur
s.send('\x1b[<0;30;2M\x1b[<0;30;2m', 0.2)
wait_until(s, lambda: address_focused(s), 6.0)
s.send('abc', 0.15)                          # replaces selected URL
check(wait_until(s, lambda: 'abc' in s.g.text(1), 6.0), 'clicking the address field focuses it')
s.send('\x1b[<0;10;12M\x1b[<0;10;12m', 0.2)
check(wait_until(s, lambda: 'abc' not in s.g.text(1), 6.0), 'clicking the page leaves editing')

# resize
s.resize(100, 30)
check(wait_until(s, lambda: '⚙' in s.g.text(1) and s.g.text(1).index('⚙') >= 95, 6.0),
      'layout reflows on resize to 100x30')

# quit with q; terminal must be restored
os.write(s.fd, b'q')
pid, st = s.wait_exit(5.0)
check(pid == s.pid and os.WIFEXITED(st) and os.WEXITSTATUS(st) == 0, 'q exits cleanly with status 0')
check(b'\x1b[?1049l' in s.raw[-200:] and b'\x1b[?25h' in s.raw[-200:], 'alt screen and cursor restored on exit')
s.close()

# ---------------------------------------------------------------- page cursor, selection, wheel, input capture
s = Session(); s.read(0.6)
check(s.g.rev_cells(2) == [0], 'page cursor starts at page cell 0x0 (row 2, col 0)')
check(sum(len(s.g.rev_cells(y)) for y in range(2, 23)) == 1, 'exactly one page cursor cell is drawn')
s.send('\x1b[27;2;27~', 0.2)                # Shift+Esc with nothing locked
check(s.g.rev_cells(2) == [0] and 'LOCKED' not in s.g.text(23), 'Shift+Esc is harmless when nothing is locked')
s.send('\x1b[C' * 3, 0.15)                  # Right x3
check(s.g.rev_cells(2) == [3], 'Right moves the page cursor')
s.send('\x1b[B' * 2, 0.15)                  # Down x2 onto a blank line
check(s.g.rev_cells(4) == [3], 'Down moves the page cursor (also onto blank lines)')
s.send('\x1b[B', 0.12)                      # to the "New Tab" line
s.send('\x1b[H', 0.12)
check(s.g.rev_cells(5) == [0], 'Home jumps to the start of the line')
s.send('\x1b[F', 0.12)
check(s.g.rev_cells(5) == [7] and s.g.text(5) == 'New Tab', 'End jumps to the end of the line text')
s.send('\x1b[1;2C' * 3, 0.2)                # Shift+Right x3 (CSI 1;2C)
check(s.g.sel_cells(5) == [7, 8, 9] and s.g.rev_cells(5) == [10], 'Shift+Right selects text from the cursor')
s.send('\x1b[C', 0.15)
check(s.g.sel_cells(5) == [] and s.g.rev_cells(5) == [11], 'a plain arrow key clears the selection')
s.send('\x1b[5~', 0.15)                     # PgUp: from line 3 to the top
check(s.g.rev_cells(2) == [11], 'PgUp moves the cursor a screen up')
s.send('\x1b[6~', 0.15)                     # PgDn: to the last line, scrolling it into view
check(s.g.rev_cells(22) == [11] and 'Chrome only' in s.g.text(22), 'PgDn moves the cursor a screen down and scrolls')
s.send('\x1b[5~', 0.15)                     # PgUp: back to the top
check(s.g.rev_cells(2) == [11] and 'btui' in s.g.text(2), 'PgUp scrolls back up')
s.send('\x0c', 0.2)                         # Ctrl-L
check(all(s.g.rev_cells(y) == [] for y in range(2, 23)), 'page cursor is hidden while the address bar is focused')
s.send('\x1b', 0.25)
check(s.g.rev_cells(2) == [11], 'Esc returns to the page and shows the cursor again')

# mouse: click places the cursor, drag selects, release copies via OSC 52
s.send('\x1b[<0;1;6M', 0.15)                # press on "New Tab" (row 5 0-based, col 0)
check(s.g.rev_cells(5) == [0] and s.g.sel_cells(5) == [], 'clicking the page places the cursor at the clicked cell')
s.send('\x1b[<32;8;6M', 0.2)                # drag motion to col 7 (0-based 7 = after "New Tab")
check(s.g.sel_cells(5) == list(range(0, 7)) and s.g.rev_cells(5) == [7], 'dragging highlights the selected cells')
s.send('\x1b[<0;8;6m', 0.3)                 # release
check(s.g.sel_cells(5) == list(range(0, 7)), 'the selection stays highlighted after release')
check(b'\x1b]52;c;' + base64.b64encode(b'New Tab') + b'\x07' in s.raw, 'releasing a drag copies the selection (OSC 52)')
check('Copied 7 characters' in s.g.text(23), 'status row reports the copy')
n_osc = s.raw.count(b'\x1b]52;c;')
s.send('\x1b[<0;20;8M\x1b[<0;20;8m', 0.25)  # plain click on a blank line (0-based row 7, col 19)
check(s.g.sel_cells(5) == [] and s.g.rev_cells(7) == [19], 'a plain click moves the cursor and drops the selection')
check(s.raw.count(b'\x1b]52;c;') == n_osc, 'a click without a drag copies nothing')

# wheel scrolling (the New Tab page is taller than the 21-row viewport)
check('btui' in s.g.text(2) and 'Chrome only' not in s.g.text(22), 'New Tab page starts at the top')
s.send('\x1b[<65;40;10M' * 2, 0.25)          # wheel down x2
check('a terminal web browser' in s.g.text(2) and 'Chrome only' in s.g.text(22), 'wheel down scrolls the page to the end')
s.send('\x1b[<64;40;10M' * 2, 0.25)          # wheel up x2
check('btui' in s.g.text(2) and 'Chrome only' not in s.g.text(22), 'wheel up scrolls back to the top')
s.send(' ', 0.25)                            # Space scrolls a screen down
check('a terminal web browser' in s.g.text(2), 'Space scrolls the page down')

# btui://capture: the page locks keys + mouse; Shift+Esc takes input back
s.send('g', 0.15); s.send('btui://capture', 0.1); s.send('\r', 0.3)
check('Capture demo' in s.g.text(0) and 'btui://capture' in s.g.text(1), 'btui://capture loads and names the tab')
check('Input capture demo — locked' in s.g.dump(rows=range(2, 16)), 'capture page reports that input is locked')
check('LOCKED keys + mouse' in s.g.text(23) and 'Shift+Esc' in s.g.text(23), 'status row shows the lock badge')
locked_page = s.g.dump(rows=range(2, 23))
locked_cur = [s.g.rev_cells(y) for y in range(2, 23)]
s.send('\x1b[C' * 3 + '\x1b[B' * 2, 0.2)    # arrows while locked
check(s.g.dump(rows=range(2, 23)) == locked_page, 'locked page: arrows neither move the cursor nor change the page')
check([s.g.rev_cells(y) for y in range(2, 23)] == locked_cur, 'locked page: the page cursor stays put on arrows')
check('Keys locked by page' in s.g.text(23), 'a locked arrow press explains how to release')
s.send('\x1b[<0;30;10M\x1b[<0;30;10m', 0.25) # click while locked
check([s.g.rev_cells(y) for y in range(2, 23)] == locked_cur, 'locked page: clicks do not move the page cursor')
check('Mouse locked by page' in s.g.text(23), 'a locked click explains how to release')
s.send('\x1b[<65;40;10M', 0.2)               # wheel while locked
check('Mouse locked by page' in s.g.text(23), 'a locked wheel is refused too')
n_osc = s.raw.count(b'\x1b]52;c;')
s.send('\x1b[<0;15;4M\x1b[<32;30;4M\x1b[<0;30;4m', 0.3)  # drag while locked
check(s.raw.count(b'\x1b]52;c;') == n_osc, 'locked page: dragging does not select or copy')
s.send('\x1b', 0.3)                          # plain Esc (what Shift+Esc looks like without modifyOtherKeys)
check('Page holds keys/mouse' in s.g.text(23) and 'LOCKED' in s.g.text(23), 'plain Esc only shows a hint while the page is locked')
s.send('\x1b[27;2;27~', 0.3)                 # Shift+Esc (xterm modifyOtherKeys form)
check('Input capture demo — released' in s.g.dump(rows=range(2, 16)), 'Shift+Esc releases the page lock')
check('LOCKED' not in s.g.text(23) and 'Released page lock on keys and mouse' in s.g.text(23), 'status row confirms the release')
s.send('\x1b[C' * 4, 0.2)
check(s.g.rev_cells(2) == [4], 'after the release the arrows move the cursor again')
s.send('\x1b[<0;35;12M\x1b[<0;35;12m', 0.25)
check(s.g.rev_cells(11) == [34], 'after the release mouse clicks place the cursor again')
s.send('r', 0.3)                             # reload re-locks the capture page
check('Input capture demo — locked' in s.g.dump(rows=range(2, 16)) and 'LOCKED keys + mouse' in s.g.text(23), 'reload locks the capture page again')
s.send('t', 0.25)                            # a new tab is not affected by the other tab's lock
check('btui://newtab' in s.g.text(1) and 'LOCKED' not in s.g.text(23) and s.g.text(0).count('×') == 2, 'a new tab is not locked')
s.send('1', 0.2)                             # back to the capture tab: it kept its own lock
check('LOCKED keys + mouse' in s.g.text(23) and 'btui://capture' in s.g.text(1), 'locks are per tab')
s.send('x', 0.25)                            # close the locked tab -> New Tab active, no lock
check('btui://newtab' in s.g.text(1) and 'LOCKED' not in s.g.text(23), 'closing the locked tab leaves an unlocked tab')
os.write(s.fd, b'q'); s.wait_exit(1.0); s.close()

# ---------------------------------------------------------------- network page loading (local HTTP server)
import urllib.parse

hits = {}
PNG_4X2_B64 = 'iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAIAAADwyuo0AAAAE0lEQVR4nGP4z8AARGDiPwMyBwBnsgf5Q2OaZwAAAABJRU5ErkJggg=='
PNG_1X2_B64 = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAACCAIAAAAW4yFwAAAADUlEQVR4nGP4zwAC/wEIAAH/2ZC7NQAAAABJRU5ErkJggg=='
PNG_4X2 = base64.b64decode(PNG_4X2_B64)
PNG_1X2 = base64.b64decode(PNG_1X2_B64)
GIF_4X2_B64 = 'R0lGODdhBAACAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACwAAAAABAACAAAIDAABBBAwgMAAAQECAgA7'
GIF_4X2 = base64.b64decode(GIF_4X2_B64)
FROGFIND_GIF_B64 = 'R0lGODlhrgBQAPZfAAAAAEJ7HQAAAQEAAAABAEN8HUJ7HkJ8HUF7HkN7HUF7HQABAQEAAUJ8HkN7HkN8HkJ6HkF8HkJ6HQEBAEN6HkF8Hf/3O//2O/73OzFUEP72PP73PP/3PP/4O/72O//3OorNWonMWYnNWojOWonOWonNWYjOWYrOWojMWojNWonMWonOWShKEYrNWYjNWUN6HYnNWyhLEidKEkF6HidKEShLEIjNW4rMWorOWSdLEYnOWyhLEYrNW4nMWyhKECdMESdLECdLEihKEojMWYjOW4jMW4rMWZaCY5WBZH1iPZaCZJWCZJWCY5aDY66kk5aBZJWDZMS7qsS6qcW5qcS6qsW6qsS5qsS5qcW6qcW7qcW7qsS7qcW5qpaBY1lWUgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQF4AFfACwAAAAArgBQAAAH/4BfgoOEhYaHiImKi4yNjo+QkZKTlJWWl4QCAJsEnJ6YoKGio6SDnqcDmqWrrK2WqJmcBQYHAQgJtgq0Bqifrr/ArLCmsrm7xgG9C5vBzc6vAMgHnZoOs9K1u5vWug/I1APP4uOJ2963vKkE2Njm2ccIvuTz4u7Z6tHs7w32+vyn9AL+6pcuFTp457Tl28ftIL5UAiOussdgob9utSasw8UQXidbDwFIHHmJ4saO11JaI4jx3UcF4JiRnEnJE8KLEioks9gQ4UuOBUXSHOrIJs52JxsA9ckTJieiUMs17XlUlzJlKpVykxcVKkuqNyPsi3n1a8anXWka1VpV3yYLcP8xZJhL94IGs7k0qUo7Uu+CsAlRhtWkYQMHC3TrYsA7iyvfceCMmVzaFiSAuB4wGwTM0PHjZmt3smV8USPmzIZJS0b7+Zlqj2WTuuzF2Z/n1q1ery7LFijW2gdHs8YdDBXYf5pAhBAxgkQJ5s+V/wQuGOdt4qWMI93kHHr0FSmY66YcuLpf7MBYsHhetnl37+HfQ8dHvf52oehXqRd/Fb58//yNZ989w+U3inoxyACgCgs2yCCA1VVG3jQFGogJgjX85+B3G+LgnIQDBmVhKfvFh4IOLnTIYYfqtQSiWxWOWEkO66lo4oMarvhciy8Ch4+MBypoY47uebggj2Ll1Fv/iKsBKUoNOeAo5ZAsssBkfTI5GQqUO/ig443KmQDemDYi6WKPHGWppSUJ0khlmF+KCZ+ZEUqo5ppstvkmmHwySCeFaCb5I555utknkWVaCVugSl1HKCQ0dCnpnoeGyWM1jDb5aKE0ClEppSlcOhWae20qSaSgIgrnjixMl+lspkaCqqqpdqeegG0tE6sjs36aYq3RfYVrQ3fuikivcQLL4WZUMftiqcYesomhySrLgwjCjrrktgpBFK0h0+4wxKow3EAmudWWey54mOo0W1YgOmqqPSVOie69DYa22nHc+ijAt7G8U2+6+N6rr6DaulunpsYerFSXzPngZcHrAojX/7BnOoTfrg43ALEIElNMK7YJY9yvU9+ao3IxH1tbwksrR6zoqyJynM/K5lDrq4or08IdyDOfLPRuG8e6MiEt76y0cz//bMTTPPwZaCcp37wxshWn2jQAUEMt9ZVnAfyFmlC6bO/IMvObJLyAFbsp2TQQrO6Jv5r99dATUi32IDovbbZ3d4fodrQD/93Cm4EPCO23hcttOH8L50rA3l8EEbffj58AeeQLLx7VEUgkkYQSSoi+BBOip54EI31nXS04aCuTOOc6DT4U6aYfkbvqorMuruMLwj6y7EEHZ/xRng/lxPLMN7/8E1DgPnrpvCP9e90i0/1yUsKv2DHYax9jO/9JzpfvBBOnQ7F79XxfD/zhIEzX/bLFqJ2p3l0tH4UUU/BfRf/mC+D5lsC76WVPczdyVVBCgrcGRmh8I9Hf//yHBSkI0HzoKyASlAAqBZLlezTLy7/SIsEKmvAKE6RCCvlXQgtiUHepQ9t7FBhCwRUtKi1coRVOyAUTtjCAp1Pd2QpGQwfaT2Gdm9xjcqjCHlJwhUx0ogub1wUCJqFDkanhEcPHlM9EUYdN/N8XAei8DF5xiAGSjRHXCIEketF5TwyjFK8wRjCWz2Bq1OKVBsWX8oFRjiqsIwrDeEc+FRF8r5LXM7zAyEY68pFeaN4W+sfDSgpyjpPs4fK+BLM8ItKIht4aCSRH2UhJUrKSKbzkHzepo07qUXHUaAYpIUmJC1JQlYO8pRMkxUtJmeyTxLqhK2b5yFoKMJVOAGQcd5iFXLqwl71sFzDBl7xLEJOR47igNs3HiA96MzbgBGcprumFbG7znMvr5jfXyc5w+gWChyAnNilnIHmWk55dISc+LaTPffrznzQJBAAh+QQFCgACACx2AA0ADAAGAAACDYyPqQew7F5oT9ioWgEAOw=='
FROGFIND_GIF = base64.b64decode(FROGFIND_GIF_B64)
class PageHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a):
        pass
    def reply(self, status, body, ctype='text/plain; charset=utf-8', extra=()):
        if isinstance(body, str):
            body = body.encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(body)))
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)
    def do_POST(self):
        it = urllib.parse.urlsplit(self.path)
        n = int(self.headers.get('Content-Length', '0'))
        data = self.rfile.read(n).decode('utf-8', 'replace')
        hits[it.path + ' POST'] = hits.get(it.path + ' POST', 0) + 1
        if it.path == '/echo-post':
            ctype = self.headers.get('Content-Type', '')
            self.reply(200, ('posted %s %s' % (ctype, data)).encode())
        elif it.path == '/post-redirect':
            self.reply(303, b'', extra=[('Location', '/post-dest')])
        else:
            self.reply(404, b'no such route')
    def do_GET(self):
        it = urllib.parse.urlsplit(self.path)
        path, qs = it.path, urllib.parse.parse_qs(it.query)
        hits[path] = hits.get(path, 0) + 1
        if path == '/page':
            body = b'Hello from the local test server.\nSecond line of the page body.'
            if 'x' in qs:
                body += b' query=' + qs['x'][0].encode()
            self.reply(200, body)
        elif path == '/page2':
            self.reply(200, b'Another local page entirely.')
        elif path == '/redirect-page':
            self.reply(302, b'', extra=[('Location', '/page2')])
        elif path == '/post-dest':
            self.reply(200, b'POST REDIRECT DEST GET')
        elif path == '/post-redirect':
            body = ('<!doctype html><html><head><title>Post Redirect</title></head><body>'
                    '<form action="/post-redirect" method="post">'
                    '<input type="submit" value="Send303">'
                    '</form></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/cookie-page':
            body = ('<!doctype html><html><head><title>Cookies</title></head><body>'
                    '<div id="out">loading</div><script>'
                    "document.cookie='js=2; Path=/';"
                    "setTimeout(function(){ fetch('/cookie-echo').then(function(r){return r.text();}).then(function(t){"
                    "var d=document.cookie.split('; ').sort().join('|');"
                    "var h=t.split('; ').sort().join('|');"
                    "document.getElementById('out').textContent='COOKIE '+String(navigator.cookieEnabled)+' '+d+' / '+h;"
                    "}); }, 20);"
                    '</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8', [('Set-Cookie', 'srv=1; Path=/')])
        elif path == '/cookie-echo':
            self.reply(200, self.headers.get('Cookie', '').encode())
        elif path == '/storage':
            body = ('<!doctype html><html><head><title>Storage</title></head><body>'
                    '<div id="out">loading</div><script>'
                    "localStorage.setItem('persist','yes'); sessionStorage.setItem('tab','one');"
                    "document.getElementById('out').textContent='STORAGE SET '+localStorage.getItem('persist');"
                    '</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/storage-read':
            body = ('<!doctype html><html><head><title>Storage Read</title></head><body>'
                    '<div id="out">loading</div><script>'
                    "document.getElementById('out').textContent='STORAGE L='+String(localStorage.getItem('persist'))+' S='+String(sessionStorage.getItem('tab'));"
                    '</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/missing':
            self.reply(404, b'this page is missing')
        elif path == '/count':
            self.reply(200, ('visit %d' % hits[path]).encode())
        elif path == '/slow':
            time.sleep(1.0)
            self.reply(200, b'late arrival')
        elif path == '/evil':
            body = b'evil \x1b[31mRED\x1b[0m \x07 end\ninvalid \xff\xfe bytes\nwide \xe4\xb8\xad\xe6\x96\x87 ok\n'
            self.reply(200, body)
        elif path == '/links':
            body = ('<!doctype html><html><head><title>Links</title>'
                    '<style>.gone { display: none; }</style></head><body>'
                    '<p><a href="/page2">Go to page two</a></p>'
                    '<p><a href="page">Relative page</a> and <a href="javascript:void(0)">dead link</a></p>'
                    '<div class="gone">hidden by css</div>'
                    '<p>After hidden.</p>'
                    '</body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/echo':
            self.reply(200, ('echo ' + it.query).encode())
        elif path == '/centered':
            body = ('<!doctype html><html><head><title>Centered</title></head><body>'
                    '<div align="center">CENTERED LINE</div>'
                    '<center>centre via tag</center>'
                    '<p>left aligned paragraph</p>'
                    '</body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/form':
            body = ('<!doctype html><html><head><title>Form</title></head><body>'
                    '<form action="/echo" method="get">'
                    '<input type="text" name="q" value="hi"> '
                    '<input type="checkbox" name="c" value="yes"> '
                    '<select name="s"><option value="one">One</option>'
                    '<option value="two" selected>Two</option><option value="three">Three</option></select> '
                    '<input type="submit" value="Go" name="go"> <input type="reset" value="Clear">'
                    '</form></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/isindex':
            q = it.query if it.query else '(none)'
            body = ('<!doctype html><html><head><title>Index</title>'
                    '<isindex prompt="Find:"></head>'
                    '<body><p>query: ' + q + '</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/postform':
            body = ('<!doctype html><html><head><title>Post</title></head><body>'
                    '<form action="/echo-post" method="post">'
                    '<input type="text" name="msg" value="hello world"> '
                    '<input type="hidden" name="h" value="1">'
                    '<input type="submit" value="Send">'
                    '</form></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/html':
            body = ('<!doctype html><html><head><title>Local &amp; HTML</title>'
                    '<style>body { color: red; }</style>'
                    '<script>var x = "<p>not text</p>";</script></head>'
                    '<body><h1>Heading One</h1>'
                    '<p>First paragraph with <b>bold</b> and &copy; entity.</p>'
                    '<p>Second paragraph<br>with a break.</p>'
                    '<ul><li>alpha<li>beta</ul>'
                    '<table><caption>Grid</caption>'
                    '<tr><th>Name<th>Value<tr><td>a<td>1<tr><td>b<td>2</table>'
                    '<pre>  pre line\n    indented</pre>'
                    '<!-- a comment that must not show --></body></html>').encode('utf-8')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/html-latin1':
            body = (b'<html><head><meta charset="windows-1252"><title>Caf\xe9 page</title></head>'
                    b'<body><p>caf\xe9 \x93quoted\x94</p></body></html>')
            self.reply(200, body, 'text/html')
        elif path == '/html-evil':
            body = (b'<html><head><title>bad \x1b[31m title</title></head>'
                    b'<body><p>safe \x1b[31mRED\x1b[0m end</p></body></html>')
            self.reply(200, body, 'text/html')
        elif path == '/csspage':
            body = ('<!doctype html><html><head><title>CSS</title><base href="/cssbase/">'
                    '<link rel="stylesheet" href="/ext.css">'
                    '<style>@import url("imp.css");</style></head><body>'
                    '<p class="ext">External</p><p class="imp">Imported</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/cssresize':
            body = ('<!doctype html><html><head><title>Resize CSS</title>'
                    '<style>body{margin:0}.half{width:50%;background-color:#0000ff}</style></head>'
                    '<body><div class="half">Half</div></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/cssmedia':
            body = ('<!doctype html><html><head><title>Media CSS</title>'
                    '<link rel="stylesheet" href="/narrow.css" media="(max-width: 600px)">'
                    '<style>body{margin:0}</style></head>'
                    '<body><div class="m">Media</div></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/cssvh':
            body = ('<!doctype html><html><head><title>Viewport CSS</title>'
                    '<style>body{margin:0}'
                    '@media (max-height: 350px){.m{color:#00ff00}}'
                    '.bottom{position:fixed;left:0;bottom:0}</style></head>'
                    '<body><p class="m">VHCHECK</p><div class="bottom">ATBOTTOM</div></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/dynimport':
            body = ('<!doctype html><html><head><title>Dynamic Import</title>'
                    '<style id="st"></style><script>'
                    'var sh = document.getElementById("st").sheet;'
                    'sh.insertRule(\'@import url("/dynimp.css");\', 0);'
                    'var rule = sh.cssRules[0];'
                    'document.title = (rule instanceof CSSImportRule && rule.styleSheet) ? "Dynamic Import OK" : "Dynamic Import FAIL";'
                    '</script></head><body><p class="dyn">DYNAMIC</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/dynimp.css':
            self.reply(200, '.dyn { color: #ff0000; }', 'text/css; charset=utf-8')
        elif path == '/cssruntime':
            body = ('<!doctype html><html><head><title>CSS Runtime</title>'
                    '<link id="lk" rel="stylesheet" href="/rt.css">'
                    '<style>html,body{margin:0;padding:0}'
                    '#m{width:4ch;height:1lh;background:#ff0000;'
                    'offset-path:path(\'M 0 0 L 160 0\');offset-distance:50%;offset-rotate:0deg;offset-anchor:0 0}'
                    '#h{margin:0}'
                    '@keyframes fade{from{opacity:0}to{opacity:1}}'
                    '#anim{width:4ch;height:1lh;animation:fade 1000ms linear both}'
                    '::highlight(mark){background-color:#ffff00}'
                    '.spacer{height:30lh}</style></head><body>'
                    '<div id="m"></div><p id="h">ABCDE</p>'
                    '<div id="anim" style="animation-timeline: scroll()"></div><div id="out"></div>'
                    '<div class="spacer"></div><div>TAIL</div>'
                    '<script>'
                    'var linkOk=false,obsOk=false,hlOk=false,vtOk=false,scrollOk=false;'
                    'function upd(){if(linkOk&&obsOk&&hlOk&&vtOk)document.title=scrollOk?"CSS Scroll OK":"CSS Ready";}'
                    'var lk=document.getElementById("lk");'
                    'lk.addEventListener("load",function(){linkOk=true;upd();});'
                    'var m=document.getElementById("m");'
                    'var ro=new ResizeObserver(function(es){if(es&&es[0]&&Math.round(es[0].contentRect.width)===32){obsOk=true;upd();}});'
                    'ro.observe(m);'
                    'var h=document.getElementById("h");'
                    'var r=document.createRange();r.setStart(h.firstChild,1);r.setEnd(h.firstChild,4);'
                    'CSS.highlights.set("mark",new Highlight(r));'
                    'hlOk=h.querySelectorAll("[data-btui-highlight]").length>0;'
                    'upd();'
                    'var vt=document.startViewTransition(function(){h.setAttribute("data-vt","1");});'
                    'vt.finished.then(function(){vtOk=true;upd();});'
                    'var anim=document.getElementById("anim");'
                    'setInterval(function(){if(!scrollOk&&parseFloat(anim.style.opacity)>0.1)scrollOk=true;upd();},20);'
                    '</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/rt.css':
            self.reply(200, '.x { color: #ff0000; }', 'text/css; charset=utf-8')
        elif path == '/nested':
            rows = ''.join('<div>ROW%d</div>' % i for i in range(10))
            body = ('<!doctype html><html><head><title>Nested Scroll</title>'
                    '<style>html,body{margin:0;padding:0}'
                    '#box{width:20ch;height:5lh;overflow:auto}'
                    '#box div{height:1lh}#below{height:40lh}</style></head><body>'
                    '<div id="box">' + rows + '</div><div id="below"><div style="height:45lh"></div>BOTTOMPAGE</div>'
                    '</body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/scrollx':
            body = ('<!doctype html><html><head><title>Scroll X</title>'
                    '<style>html,body{margin:0;padding:0}'
                    '#wide{width:160ch;white-space:pre}#out{height:1lh}</style></head><body>'
                    '<div id="wide">LEFTAREA' + (' ' * 81) + 'RIGHTAREA' + (' ' * 50) + 'TAIL</div>'
                    '<div id="out">SX=0</div><script>'
                    'window.addEventListener("scroll",function(){'
                    'document.title="SX="+Math.round(window.scrollX);});'
                    'setTimeout(function(){ window.scrollTo(200,0); }, 30);'
                    '</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/scrollsnap':
            items = ''.join('<div>S%d</div>' % i for i in range(6))
            body = ('<!doctype html><html><head><title>Scroll Snap</title>'
                    '<style>html,body{margin:0;padding:0}'
                    '#fl{display:flex;width:20ch}'
                    '#box{width:20ch;height:3lh;overflow:auto;scroll-snap-type:y mandatory;'
                    'scrollbar-width:thin;scrollbar-color:#ff0000 #0000ff}'
                    '#box div{height:2lh;scroll-snap-align:start}</style></head><body>'
                    '<div id="fl"><div id="box">' + items + '</div></div></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/narrow.css':
            self.reply(200, '.m { background-color: #00ff00; }', 'text/css; charset=utf-8')
        elif path == '/prog':
            body = ('<!doctype html><html><head><title>Progressive</title>'
                    '<link rel="stylesheet" href="/progslow.css"></head><body>'
                    '<p>PROGRESSIVE TEXT</p><img src="/progslow.gif" alt="prog fallback">'
                    '</body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/progform':
            body = ('<!doctype html><html><head><title>Prog Form</title>'
                    '<link rel="stylesheet" href="/progform.css"></head><body>'
                    '<p>PROGFORM</p><form><input type="text" name="a" value="AAA"> '
                    '<input type="text" name="b" value="BBB"></form></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/progform.css':
            time.sleep(1.0)
            self.reply(200, 'input[name=a] { display: none; }', 'text/css; charset=utf-8')
        elif path == '/ctrlreorder':
            body = ('<!doctype html><html><head><title>Control Reorder</title></head><body>'
                    '<p>CTRLREORDER</p><form><input type="text" name="a" value="AAA"> '
                    '<input type="text" name="b" value="BBB"></form>'
                    '<script>setTimeout(function(){var f=document.querySelector(\'form\');'
                    'var i=document.createElement(\'input\');i.setAttribute(\'type\',\'text\');'
                    'i.setAttribute(\'name\',\'c\');i.setAttribute(\'value\',\'CCC\');'
                    'f.insertBefore(i,f.firstChild);},150);</script></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/progslow.css':
            time.sleep(1.0)
            self.reply(200, 'p { color: #ff0000; }', 'text/css; charset=utf-8')
        elif path == '/progslow.gif':
            time.sleep(1.0)
            self.reply(200, GIF_4X2, 'image/gif')
        elif path == '/ext.css':
            body = '.ext { color: #ff0000; } .ext::before { content: "["; } .ext::after { content: "]"; }'
            self.reply(200, body, 'text/css; charset=utf-8')
        elif path == '/cssbase/imp.css':
            body = '.imp { color: #00ff00; }'
            self.reply(200, body, 'text/css; charset=utf-8')
        elif path == '/png':
            self.reply(200, PNG_4X2, 'image/png')
        elif path == '/png1x2':
            self.reply(200, PNG_1X2, 'image/png')
        elif path == '/badpng':
            self.reply(200, b'this is not a png file at all', 'image/png')
        elif path == '/imgdata':
            body = ('<!doctype html><html><head><title>Inline PNG</title></head><body>'
                    '<p>before</p><img src="data:image/png;base64,' + PNG_1X2_B64 + '" alt="fallback">'
                    '<p>after</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/imgsync':
            imgs = ''.join('<img src="/imgsync/%d.png" alt="">' % i for i in range(8))
            body = ('<!doctype html><html><head><title>Image batch</title></head><body>'
                    '<p>IMGSYNC-BASE</p><p>' + imgs + '</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path.startswith('/imgsync/') and path.endswith('.png'):
            idx = int(path[len('/imgsync/'):-4])
            time.sleep(0.08 if idx < 4 else 0.25)
            self.reply(200, PNG_4X2, 'image/png')
        elif path == '/gif':
            self.reply(200, GIF_4X2, 'image/gif')
        elif path == '/photo':
            self.reply(200, GIF_4X2, 'image/gif')
        elif path == '/photo.webp':
            self.reply(404, b'no webp variant', 'text/plain')
        elif path == '/orig.webp':
            self.reply(200, GIF_4X2, 'image/gif')
        elif path == '/orig':
            self.reply(200, PNG_4X2, 'image/png')
        elif path == '/badgif':
            self.reply(200, b'this is not a gif file at all', 'image/gif')
        elif path == '/frogfind.gif':
            self.reply(200, FROGFIND_GIF, 'image/gif')
        elif path == '/imgpage':
            body = ('<!doctype html><html><head><title>Remote images</title></head><body>'
                    '<p>before</p><img src="/gif" alt="remote gif fallback">'
                    '<p>after</p><img src="/badgif" alt="remote broken fallback">'
                    '</body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/centerimg':
            body = ('<!doctype html><html><head><title>Centred image</title></head><body>'
                    '<center><img src="/gif" alt="centred gif fallback"></center></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frogfind':
            body = ('<!DOCTYPE HTML PUBLIC "-//W3C//DTD HTML 3.2 Final//EN"><html><head><title>FrogFind!</title></head>'
                    '<body><br><br>'
                    '<center><h1><font color="#008000">FrogFind!</font></h1></center>'
                    '<center><img src="/frogfind.gif" width="174" height="80" alt="FrogFind frog logo"></center>'
                    '<center><p>Web search</p></center></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/img404':
            body = ('<!doctype html><html><head><title>Missing image</title></head><body>'
                    '<p>before</p><img src="/does-not-exist.png" alt="remote missing fallback">'
                    '<p>after</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/webpimg':
            body = ('<!doctype html><html><head><title>WebP fallback</title></head><body>'
                    '<p>before</p><img src="/photo.webp" alt="webp fallback">'
                    '<p>after</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/origimg':
            body = ('<!doctype html><html><head><title>Original image</title></head><body>'
                    '<p>orig-before</p><img src="/orig.webp" alt="orig alt">'
                    '<p>orig-after</p></body></html>')
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/chunked':
            self.send_response(200)
            self.send_header('Content-Type', 'text/plain')
            self.send_header('Transfer-Encoding', 'chunked')
            self.end_headers()
            for part in (b'chunk one ', b'chunk two ', b'chunk three'):
                self.wfile.write(b'%x\r\n' % len(part) + part + b'\r\n')
            self.wfile.write(b'0\r\n\r\n')
        elif path == '/js':
            body = ("<!doctype html><html><head><title>Before JS</title></head><body>"
                    "<p id='a'>initial</p><p id='b'>no timer</p>"
                    "<script>document.title='After JS';"
                    "document.getElementById('a').textContent='inline ran';"
                    "var d=document.createElement('div'); d.textContent='appended';"
                    "document.body.appendChild(d);"
                    "setTimeout(function(){ document.getElementById('b').textContent='timer ran'; }, 120);"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/slowfirstpaint':
            body = ("<!doctype html><html><head><title>Slow script</title></head><body>"
                    "<p>FIRST-PAINT-STATIC</p><p id='later'>script-pending</p>"
                    "<script>var until=performance.now()+1000; while(performance.now()<until){} "
                    "document.getElementById('later').textContent='SCRIPT-FINISHED';</script>"
                    "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/ext.js':
            self.reply(200, "document.title='External JS'; document.body.appendChild(document.createTextNode('ext ran'));",
                       'application/javascript')
        elif path == '/jsext':
            body = ("<!doctype html><html><head><title>Ext</title></head><body>"
                    "<script src='/ext.js'></script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/scriptslice':
            scripts = ''.join("<script src='/scriptslice/%d.js'></script>" % i for i in range(8))
            fillers = ''.join("<p>FILLER-%d</p>" % i for i in range(40))
            body = ("<!doctype html><html><head><title>Script slice</title></head><body style='margin:0'>"
                    "<p>FILLER-TOP</p><div id='out'>slice-wait</div>" + fillers + scripts + "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path.startswith('/scriptslice/') and path.endswith('.js'):
            idx = int(path[len('/scriptslice/'):-3])
            js = ("var __until=performance.now()+200; while(performance.now()<__until){};"
                  "window.__slice=(window.__slice||'')+'%d,';"
                  "document.getElementById('out').textContent=window.__slice;" % idx)
            if idx == 7:
                js += "document.title='Slice Done';"
            self.reply(200, js, 'application/javascript')
        elif path == '/fontcss.css':
            self.reply(200, '@font-face{font-family:ExtFont;src:local(monospace)} body{color:#123456}', 'text/css')
        elif path == '/extfont':
            body = ("<!doctype html><html><head><title>Ext font</title>"
                    "<link id='fl' rel='stylesheet' href='/fontcss.css'></head><body>"
                    "<div id='out'>font-wait</div><script>"
                    "document.getElementById('fl').addEventListener('load',function(){"
                    "setTimeout(function(){document.getElementById('out').textContent='fontfaces='+document.fonts.size;},120);});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/cssslice':
            links = ''.join("<link rel='stylesheet' href='/cssslice/%d.css'>" % i for i in range(8))
            fillers = ''.join("<p>CFILL-%d</p>" % i for i in range(40))
            body = ("<!doctype html><html><head><title>CSS slice</title>" + links +
                    "<style>body{margin:0}</style></head><body>"
                    "<p>CSS-FILLER-TOP</p><div id='out'>css-wait</div>" + fillers +
                    "<script>var got=0;var ls=document.querySelectorAll('link');"
                    "for(var i=0;i<ls.length;i++){ls[i].addEventListener('load',function(){"
                    "var t=performance.now()+200;while(performance.now()<t){}"
                    "got++;document.getElementById('out').textContent='cssload='+got;"
                    "if(got===8)document.title='CSS Done';});}</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path.startswith('/cssslice/') and path.endswith('.css'):
            self.reply(200, '.x%d{color:#123456}' % int(path[len('/cssslice/'):-4]), 'text/css')
        elif path == '/manyjs':
            scripts = ''.join("<script src='/manyjs/%d.js'></script>" % i for i in range(18))
            body = ("<!doctype html><html><head><title>Many JS</title></head><body>"
                    "<div id='out'>waiting</div>" + scripts + "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path.startswith('/manyjs/') and path.endswith('.js'):
            idx = int(path[len('/manyjs/'):-3])
            js = "window.__many=(window.__many||0)+1;window.__manyOrder=(window.__manyOrder||'')+'%d,';" % idx
            if idx == 17:
                js += ("document.getElementById('out').textContent='many scripts ran:'+"
                       "(window.__many===18?'18':'bad')+':'+window.__manyOrder;")
            self.reply(200, js, 'application/javascript')
        elif path == '/api/text':
            self.reply(200, b'api-data')
        elif path == '/redir':
            self.reply(302, b'', 'text/plain', [('Location', '/api/text')])
        elif path == '/jsfetch':
            body = ("<!doctype html><html><head><title>Fetch</title></head><body>"
                    "<p id='f'>fetch pending</p><p id='x'>xhr pending</p>"
                    "<p id='r'>redir pending</p><p id='m'>manual pending</p><p id='e2'>error pending</p>"
                    "<script>"
                    "fetch('/api/text').then(function(r){return r.text();})"
                    ".then(function(t){document.getElementById('f').textContent='got:'+t;})"
                    ".catch(function(e){document.getElementById('f').textContent='fetch-err';});"
                    "var rd=0;"
                    "fetch('/redir').then(function(r){rd=r.redirected;return r.text();})"
                    ".then(function(t){document.getElementById('r').textContent='redir:'+(rd?'1':'0')+':'+t;})"
                    ".catch(function(e){document.getElementById('r').textContent='redir-err';});"
                    "fetch('/redir',{redirect:'manual'}).then(function(r){document.getElementById('m').textContent='manual:'+r.type+':'+r.status;})"
                    ".catch(function(e){document.getElementById('m').textContent='manual-err';});"
                    "fetch('/redir',{redirect:'error'}).then(function(){document.getElementById('e2').textContent='error:resolved';})"
                    ".catch(function(){document.getElementById('e2').textContent='error:rejected';});"
                    "var x=new XMLHttpRequest(); x.open('GET','/api/text');"
                    "x.onload=function(){document.getElementById('x').textContent='xhr:'+x.responseText;};"
                    "x.onerror=function(){document.getElementById('x').textContent='xhr-err';}; x.send();"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/jscors':
            body = ("<!doctype html><html><head><title>CORS</title></head><body>"
                    "<p id='c1'>c1 pending</p><p id='c2'>c2 pending</p><p id='c3'>c3 pending</p>"
                    "<script>"
                    "function put(id,s){document.getElementById(id).textContent=s;}"
                    "fetch('" + BASE2 + "/cors').then(function(r){return r.text();})"
                    ".then(function(t){put('c1','simple:'+t);}).catch(function(e){put('c1','err');});"
                    "fetch('" + BASE2 + "/preflight',{method:'POST',headers:{'X-Custom':'yes'},body:'hi'})"
                    ".then(function(r){return r.text();})"
                    ".then(function(t){put('c2','pre:'+t);}).catch(function(e){put('c2','err');});"
                    "fetch('" + BASE2 + "/nocors').then(function(r){return r.text();})"
                    ".then(function(t){put('c3','leak:'+t);}).catch(function(e){put('c3','blocked');});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/jsevents':
            body = ("<!doctype html><html><head><title>Events</title></head><body>"
                    "<p id='e'>start</p>"
                    "<p><a id='lk' href='/page'>prevent link</a></p>"
                    "<form id='fm' action='/echo'><input name='x' value='1'> <button id='sb'>Sub</button></form>"
                    "<script>"
                    "document.getElementById('lk').addEventListener('click',function(ev){ev.preventDefault();document.getElementById('e').textContent='link prevented';});"
                    "document.getElementById('fm').addEventListener('submit',function(ev){ev.preventDefault();document.getElementById('e').textContent='submit prevented';});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/jshist':
            body = ("<!doctype html><html><head><title>Hist</title></head><body>"
                    "<p id='h'>start</p>"
                    "<p><button id='go'>Go</button></p>"
                    "<script>"
                    "document.getElementById('go').addEventListener('click',function(){"
                    "history.pushState({},'','/state-path'); document.getElementById('h').textContent='pushed';});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/inlineclick':
            body = ("<!doctype html><html><head><title>Inline click</title></head><body>"
                    "<div id='outer'>prefix <span id='tag'>SPAN TARGET</span> suffix</div>"
                    "<div><span id='box' style='display:inline-block;width:8ch;height:2lh'>BOX</span></div>"
                    "<div><a id='card' href='/page2' style='display:inline-block'><strong>CARD LINK</strong></a></div>"
                    "<p id='out'>out=none</p><p id='outerout'>outer=none</p><p id='boxout'>box=none</p>"
                    "<script>"
                    "document.getElementById('tag').addEventListener('click',function(e){"
                    "document.getElementById('out').textContent='span:'+e.target.id;});"
                    "document.getElementById('outer').addEventListener('click',function(e){"
                    "document.getElementById('outerout').textContent='outer:'+e.target.id;});"
                    "document.getElementById('box').addEventListener('click',function(e){"
                    "document.getElementById('boxout').textContent='box:'+e.target.id;});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/nestedframes':
            body = ("<!doctype html><html><head><title>Nested frames</title></head>"
                    "<body style='margin:0'><p id='ptop'>PARENT-TOP</p>"
                    "<iframe id='outer' src='/frame_outer' style='display:block;width:60ch;height:10lh;"
                    "border:0;padding:0;margin:0'></iframe>"
                    "<p>PARENT-BOTTOM</p></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frame_outer':
            body = ("<!doctype html><html><body style='margin:0'><p>OUTER-TOP</p>"
                    "<iframe id='inner' src='/frame_inner' style='display:block;width:44ch;height:5lh;"
                    "border:0;padding:0;margin:0'></iframe>"
                    + ''.join('<p>OFILL%d</p>' % i for i in range(8)) +
                    "<p>OUTER-BOTTOM</p></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frame_inner':
            body = ("<!doctype html><html><body style='margin:0'>"
                    "<p><span id='innerlink'>INNER-LINK</span></p>"
                    "<p id='innerlog'>inner=none</p>"
                    + ''.join('<p>ILINE%d</p>' % i for i in range(2, 6)) +
                    "<p><a id='innernav' href='/frame_clicked'>INNER-NAV</a></p>"
                    "<p>INNER-BOTTOM</p>"
                    "<script>"
                    "document.getElementById('innerlink').addEventListener('click',function(){"
                    "document.getElementById('innerlog').textContent='inner:clicked';});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frame_clicked':
            self.reply(200, "<!doctype html><html><body><p>FRAME CLICKED TARGET</p></body></html>",
                       'text/html; charset=utf-8')
        elif path == '/frameform':
            body = ("<!doctype html><html><body style='margin:0'><p style='margin:0'>PARENT-FORM</p>"
                    "<iframe src='/frameformchild' style='display:block;width:50ch;height:8lh;border:0;margin:0'></iframe>"
                    "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frameformchild':
            body = ("<!doctype html><html><body style='margin:0'>"
                    "<p id='flog' style='margin:0'>flog=none</p>"
                    "<form action='/frameformsubmit' method='get' style='margin:0'>"
                    "<p style='margin:0'><input id='c' type='checkbox' name='c'> CHECK</p>"
                    "<p style='margin:0'><input id='t' name='t' value='abc'></p>"
                    "<p style='margin:0'><button id='s'>Sub</button> <button id='r' type='reset'>Reset</button></p>"
                    "</form><script>"
                    "document.getElementById('c').addEventListener('change',function(e){"
                    "document.getElementById('flog').textContent='changed='+e.target.checked;});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/frameformsubmit':
            query = self.path.split('?', 1)[1] if '?' in self.path else ''
            body = "<!doctype html><html><body><p>FRAME FORM SUBMITTED " + query + "</p></body></html>"
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/framepointer':
            body = ("<!doctype html><html><body style='margin:0'><p style='margin:0'>FRAME-POINTER</p>"
                    "<iframe src='/framepointerchild' style='display:block;width:50ch;height:8lh;border:0;margin:0'></iframe>"
                    "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/framepointerchild':
            body = ("<!doctype html><html><body style='margin:0'>"
                    "<p id='log' style='margin:0'>drag=none</p>"
                    "<p id='target' style='margin:0'>DRAG TARGET</p>"
                    "<script>var log=document.getElementById('log'), t=document.getElementById('target');"
                    "t.addEventListener('pointerdown',function(e){"
                    "log.textContent='down='+e.clientX+','+e.clientY;});"
                    "t.addEventListener('pointermove',function(e){"
                    "log.textContent='move='+e.clientX+','+e.clientY;});"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/framescript':
            body = ("<!doctype html><html><body style='margin:0'><p style='margin:0'>SCRIPT-PARENT</p>"
                    "<iframe src='/framescriptchild' style='display:block;width:40ch;height:5lh;border:0;margin:0'></iframe>"
                    "</body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/framescriptchild':
            body = ("<!doctype html><html><body style='margin:0'>"
                    "<p style='margin:0'>SCRIPT-TOP</p>"
                    + ''.join("<p style='margin:0'>SLINE%d</p>" % i for i in range(2, 10)) +
                    "<p style='margin:0'>SCRIPT-BOTTOM</p>"
                    "<script>window.scrollTo(0, 180);</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        elif path == '/jsclicks':
            filler = ''.join('<p>spacer %d</p>' % i for i in range(40))
            body = ("<!doctype html><html><head><title>Clicks</title></head><body>"
                    "<p id='log'>ev=none</p><p id='coords'>coords=none</p>"
                    "<p id='btnlog'>btn=none</p><p id='timer'>timer-pending</p>"
                    "<p><a id='prevent' href='/page2'>Prevent link</a></p>"
                    "<p id='plain'>Plain target</p>"
                    "<p><button id='btn'>Btn click</button></p>"
                    "<p><input id='cb' type='checkbox'></p>"
                    "<div>prefix <span style='display:inline-block;position:relative;width:15ch'>base"
                    "<a id='ov' href='/page2' style='position:absolute;left:0;top:0'>OVERLAY</a>"
                    "</span> suffix</div>"
                    "<div>" + filler + "</div>"
                    "<p><a id='low' href='/page2'>Low link</a></p>"
                    "<script>"
                    "var ev=[];"
                    "function el(i){return document.getElementById(i);}"
                    "var ts=['pointerdown','mousedown','pointerup','mouseup','click'];"
                    "for(var i=0;i<ts.length;i++)(function(t){"
                    "el('prevent').addEventListener(t,function(e){"
                    "ev.push(t); el('log').textContent='ev='+ev.join('>');"
                    "if(t==='pointerdown') el('coords').textContent='pd='+e.clientX+','+e.clientY+':'+"
                    "String(e instanceof PointerEvent)+':'+String(e instanceof MouseEvent)+':'+e.button+':'+e.buttons;"
                    "if(t==='click'){e.preventDefault(); el('log').textContent+='|prevented';}"
                    "});})(ts[i]);"
                    "el('btn').addEventListener('click',function(e){"
                    "el('btnlog').textContent='btnclick='+e.clientX+','+e.clientY+':prevented='+e.defaultPrevented;"
                    "});"
                    "el('plain').addEventListener('click',function(e){"
                    "el('plain').textContent='plain='+e.clientX+','+e.clientY+':'+e.button+':'+e.buttons;"
                    "});"
                    "setTimeout(function(){el('timer').textContent='timer-fired';},600);"
                    "</script></body></html>")
            self.reply(200, body, 'text/html; charset=utf-8')
        else:
            self.reply(404, b'no such route')

srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), PageHandler)
srv.daemon_threads = True
srv.block_on_close = False
threading.Thread(target=srv.serve_forever, daemon=True).start()
PORT = srv.server_address[1]
BASE = 'http://127.0.0.1:%d' % PORT

class OriginHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a):
        pass
    def reply(self, status, body, extra=()):
        if isinstance(body, str):
            body = body.encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', 'text/plain; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        if body:
            self.wfile.write(body)
    def origin(self):
        return self.headers.get('Origin', '')
    def do_OPTIONS(self):
        path = urllib.parse.urlsplit(self.path).path
        if path == '/preflight':
            extra = [('Access-Control-Allow-Origin', self.origin()),
                     ('Access-Control-Allow-Methods', 'POST, GET'),
                     ('Access-Control-Allow-Headers', self.headers.get('Access-Control-Request-Headers', 'X-Custom'))]
            self.reply(204, b'', extra)
        else:
            self.reply(404, b'no route')
    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        n = int(self.headers.get('Content-Length', '0'))
        data = self.rfile.read(n).decode('utf-8', 'replace')
        if path == '/preflight':
            self.reply(200, 'preflight-ok:' + data, [('Access-Control-Allow-Origin', self.origin())])
        else:
            self.reply(404, b'no route')
    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        if path == '/cors':
            self.reply(200, b'cors-ok', [('Access-Control-Allow-Origin', self.origin())])
        elif path == '/nocors':
            self.reply(200, b'secret')
        else:
            self.reply(404, b'no route')

srv2 = http.server.ThreadingHTTPServer(('127.0.0.1', 0), OriginHandler)
srv2.daemon_threads = True
srv2.block_on_close = False
threading.Thread(target=srv2.serve_forever, daemon=True).start()
PORT2 = srv2.server_address[1]
BASE2 = 'http://127.0.0.1:%d' % PORT2

def wait_for(s, pred, timeout=6.0):
    end = time.time() + timeout * SLOW_FACTOR
    while time.time() < end:
        s.read(0.1)
        if pred():
            return True
    return False

def page_text(s):
    return '\n'.join(s.g.text(y) for y in range(2, 23))

def goto(s, url):
    s.send('\x0c', 0.2)
    s.send(url, 0.15)
    s.send('\r', 0.1)

def find_text(s, needle, y0=2, y1=23):
    for y in range(y0, y1):
        x = s.g.text(y).find(needle)
        if x >= 0:
            return x, y
    return None

def click(s, x, y, wait=0.25):
    s.send('\x1b[<0;%d;%dM\x1b[<0;%d;%dm' % (x + 1, y + 1, x + 1, y + 1), wait)

# a) load a plain page; header line, body text, title, address, notice
s = Session(); s.read(0.6)
goto(s, '%s/page' % BASE)
check(wait_for(s, lambda: 'Hello from the local test server.' in page_text(s)), 'navigating to a local URL loads and shows the response body')
check('HTTP 200 OK' in s.g.text(2) and 'text/plain' in s.g.text(2) and 'bytes' in s.g.text(2), 'page starts with HTTP status, content type and size line')
check('Second line of the page body.' in page_text(s), 'multi-line response body is displayed line by line')
check('%s/page' % BASE in s.g.text(1), 'address bar keeps the fetched URL')
check('127.0.0.1' in s.g.text(0).split('×')[0], 'tab title shows the host')
check(wait_for(s, lambda: 'Loaded HTTP 200' in s.g.text(23), 1.5), 'status row reports the finished load')
check('Loading' not in page_text(s), 'loading page is replaced by the response')
check(hits.get('/page', 0) == 1, 'exactly one request was made for the page')

# cached back/forward: no refetch
s.send('\x1b[1;3D', 0.35)                  # Alt-Left -> New Tab
check('New Tab' in s.g.text(0) and 'btui://newtab' in s.g.text(1), 'Alt-Left returns to the previous entry')
s.send('\x1b[1;3C', 0.4)                   # Alt-Right -> cached page
check('Hello from the local test server.' in page_text(s) and 'HTTP 200 OK' in s.g.text(2), 'Alt-Right shows the page again from cache')
check(hits.get('/page', 0) == 1, 'back/forward does not refetch the page')
check('Loading' not in page_text(s), 'cached page appears immediately without a loading state')

# a2) a redirect updates the address bar to the final URL
goto(s, '%s/redirect-page' % BASE)
check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)), 'redirected page shows the final response body')
check(('%s/page2' % BASE) in s.g.text(1), 'address bar updates to the redirect target')
check('redirect-page' not in s.g.text(1) and 'requested:' not in page_text(s), 'redirected entry drops the old URL and extra requested line')

# a3) document.cookie and fetch share the process cookie jar.
goto(s, '%s/cookie-page' % BASE)
check(wait_for(s, lambda: 'COOKIE true js=2|srv=1 / js=2|srv=1' in page_text(s), 4.0),
      'document.cookie, navigator.cookieEnabled and fetch share server cookies')

# a4) localStorage persists across pages and tabs; sessionStorage is per tab.
goto(s, '%s/storage' % BASE)
check(wait_for(s, lambda: 'STORAGE SET yes' in page_text(s)), 'page can write local and session storage')
goto(s, '%s/storage-read' % BASE)
check(wait_for(s, lambda: 'STORAGE L=yes S=one' in page_text(s)), 'local and session storage persist across same-tab navigation')
s.send('t', 0.25)
goto(s, '%s/storage-read' % BASE)
check(wait_for(s, lambda: 'STORAGE L=yes S=null' in page_text(s)), 'localStorage is shared across tabs while sessionStorage is per tab')
s.send('x', 0.25)

# a5) reloading a POST that redirected with 303 repeats it as GET.
goto(s, '%s/post-redirect' % BASE)
check(wait_for(s, lambda: 'Send303' in page_text(s)), 'POST redirect form page is shown')
pos = find_text(s, 'Send303')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
check(wait_for(s, lambda: 'POST REDIRECT DEST GET' in page_text(s)), '303 redirect follows to the GET destination')
check(hits.get('/post-redirect POST', 0) == 1, 'POST redirect form submitted once')
s.send('r', 0.1)
check(wait_for(s, lambda: 'POST REDIRECT DEST GET' in page_text(s)), 'reloading after a 303 keeps showing the GET destination')
check(hits.get('/post-redirect POST', 0) == 1 and hits.get('/post-dest', 0) == 2,
      'reload after a 303 resends GET instead of POST')

# b) http 404 is shown as a page, not an error page
goto(s, '%s/missing' % BASE)
check(wait_for(s, lambda: 'this page is missing' in page_text(s)), 'HTTP 404 body is displayed')
check('HTTP 404 Not Found' in s.g.text(2), '404 page header shows the status and reason')
check(wait_for(s, lambda: 'Loaded HTTP 404' in s.g.text(23), 1.5), 'status row reports HTTP 404 as a finished load')
check("couldn't be loaded" not in page_text(s), 'HTTP 404 is not treated as a network error')

# c) reload refetches; content changes
goto(s, '%s/count' % BASE)
check(wait_for(s, lambda: 'visit 1' in page_text(s)), 'counter page first load shows visit 1')
s.send('r', 0.1)
check(wait_for(s, lambda: 'visit 2' in page_text(s)), 'r reloads the page and shows new content (visit 2)')
check(hits.get('/count', 0) == 2, 'reload made a second request')
s.send('H', 0.4)                            # back to the 404 page
check('this page is missing' in page_text(s) and 'HTTP 404' in s.g.text(2), 'back after reload still shows the cached 404 entry')

# d) connection refused -> error page
tmp = socket.socket(); tmp.bind(('127.0.0.1', 0)); closed_port = tmp.getsockname()[1]; tmp.close()
goto(s, 'http://127.0.0.1:%d/' % closed_port)
check(wait_for(s, lambda: "couldn't be loaded" in page_text(s)), 'connection refused shows an error page')
check('could not connect' in page_text(s), 'error page explains the connection failure')
check(wait_for(s, lambda: 'Load failed' in s.g.text(23), 1.5), 'status row reports the failed load')
check('%s/' % ('http://127.0.0.1:%d' % closed_port) in s.g.text(1), 'address bar keeps the failed URL')

# e) slow page: loading state, navigate away, background completion of old entry
goto(s, '%s/slow' % BASE)
s.read(0.25)
check('Loading' in s.g.text(2) and 'Fetching' in page_text(s), 'slow page shows a loading state while the fetch is in flight')
goto(s, '%s/page2' % BASE)
check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)), 'navigating away from a slow page loads the new page immediately')
time.sleep(1.3)
s.read(0.3)
check('Another local page entirely.' in page_text(s) and 'late arrival' not in page_text(s), 'late completion of the old page does not replace the current page')
check(hits.get('/slow', 0) == 1, 'slow page was requested once')
s.send('\x1b[1;3D', 0.4)                   # Alt-Left -> the slow entry, now finished in the background
check('late arrival' in page_text(s) and 'HTTP 200 OK' in s.g.text(2), 'back to the slow entry shows its finished response')
check(hits.get('/slow', 0) == 1, 'background-finished entry is served from cache')

# f) control characters and invalid UTF-8 are sanitized before reaching the terminal
goto(s, '%s/evil' % BASE)
check(wait_for(s, lambda: 'RED' in page_text(s)), 'page with control bytes is displayed')
ev = page_text(s)
check('evil' in ev and ' end' in ev and 'wide' in ev, 'visible text around the control bytes survives')
check('\ufffd' in ev, 'control characters and invalid UTF-8 become replacement characters')
check(b'\x1b[31m' not in s.raw and b'\x07' not in s.raw, 'raw escape/control bytes from the response never reach the terminal')
check('\u4e2d\u6587' in ev, 'valid UTF-8 text in the body is kept')

# g) chunked response through the browser path
goto(s, '%s/chunked' % BASE)
check(wait_for(s, lambda: 'chunk three' in page_text(s)), 'chunked response body is displayed')
check('chunk one chunk two chunk three' in page_text(s), 'chunked body is reassembled')

# g2) HTML pages: visible text, extracted <title>, entities, lists, tables, pre
goto(s, '%s/html' % BASE)
check(wait_for(s, lambda: 'Heading One' in page_text(s)), 'HTML page shows its visible text')
ht = page_text(s)
check('text/html' in s.g.text(2) and 'HTTP 200 OK' in s.g.text(2), 'HTML page keeps the HTTP status line with its content type')
check('First paragraph with bold and \u00a9 entity.' in ht, 'inline tags are stripped and entities decoded')
check('Second paragraph' in ht and 'with a break.' in ht, 'paragraph text and <br> break are shown')
check('\u2022 alpha' in ht and '\u2022 beta' in ht, 'list items are marked with bullets')
row_hdr = next((l for l in ht.split('\n') if 'Name' in l and 'Value' in l), '')
row_a = next((l for l in ht.split('\n') if l.strip().split() == ['a', '1']), '')
row_b = next((l for l in ht.split('\n') if l.strip().split() == ['b', '2']), '')
check(row_hdr and row_a and row_b and row_hdr.index('Name') == row_a.index('a') == row_b.index('b') and row_hdr.index('Value') == row_a.index('1') == row_b.index('2'), 'table rows are aligned in columns under their headers')
check('pre line' in ht and 'indented' in ht, 'preformatted text is shown')
check('not text' not in ht and 'color: red' not in ht and 'a comment' not in ht, 'script, style and comment content is dropped')
check('Local & HTML' in s.g.text(0), 'tab title comes from the <title> element')
check('Local & HTML' not in ht, 'the title is not repeated in the page body')

# g2a) external stylesheets, inline style @import and pseudo-element content
goto(s, '%s/csspage' % BASE)
check(wait_for(s, lambda: '[External]' in page_text(s) and 'Imported' in page_text(s)), 'external and imported CSS apply in the browser')
pos = find_text(s, '[External]')
check(pos is not None and s.g.fg[pos[1]][pos[0] + 1] == 9, 'linked stylesheet colours text red')
posi = find_text(s, 'Imported')
check(posi is not None and s.g.fg[posi[1]][posi[0]] == 10, 'inline style @import colours text green')

# g2a1b) a dynamic @import inserted by script is fetched over HTTP and applies.
goto(s, '%s/dynimport' % BASE)
check(wait_for(s, lambda: 'DYNAMIC' in page_text(s) and 'Dynamic Import OK' in s.g.text(0)),
      'dynamic @import loads over HTTP and exposes CSSImportRule.styleSheet')
check(hits.get('/dynimp.css', 0) == 1, 'dynamic @import made one HTTP request for the imported sheet')
posd = find_text(s, 'DYNAMIC')
check(posd is not None and s.g.fg[posd[1]][posd[0]] == 9, 'dynamic @import rules colour the page text red')

# g2a2) CSS keeps up with terminal resize: percentage widths reflow and
# media-qualified linked stylesheets apply when the viewport matches.
goto(s, '%s/cssresize' % BASE)
check(wait_for(s, lambda: 'Half' in page_text(s)), 'CSS resize test page is shown')
def half_blue_width():
    for y in range(2, s.g.h - 1):
        if 'Half' in s.g.text(y):
            return sum(1 for x in range(s.g.w) if s.g.bg[y][x] == 12)
    return -1
check(half_blue_width() == 40, '50% width is 40 columns at 80 columns')
s.resize(40, 24)
check(wait_for(s, lambda: half_blue_width() == 20), 'CSS width reflows to 20 columns after narrowing to 40')
s.resize(80, 24)
check(wait_for(s, lambda: half_blue_width() == 40), 'CSS width reflows back to 40 columns after widening to 80')

goto(s, '%s/cssmedia' % BASE)
check(wait_for(s, lambda: 'Media' in page_text(s)), 'CSS media test page is shown')
def media_is_green():
    for y in range(2, s.g.h - 1):
        x = s.g.text(y).find('Media')
        if x >= 0:
            return s.g.bg[y][x] == 10
    return False
check(not media_is_green(), 'media-qualified stylesheet is inactive at 80 columns')
s.resize(40, 24)
check(wait_for(s, lambda: media_is_green()), 'media-qualified stylesheet applies after narrowing to 40 columns')
s.resize(80, 24)
check(wait_for(s, lambda: 'Media' in page_text(s) and not media_is_green()), 'media-qualified stylesheet stops applying after widening back')

# g2a2a2) nested scroll containers absorb wheel/Space scrolling before the page.
goto(s, '%s/nested' % BASE)
check(wait_for(s, lambda: 'ROW0' in page_text(s) and 'BOTTOMPAGE' not in page_text(s)),
      'nested scroll page is shown at the top')
npos = find_text(s, 'ROW0')
check(npos is not None, 'first row of the nested container is visible')
if npos is not None:
    cx, cy = npos
    s.send('\x1b[<65;%d;%dM' % (cx + 2, cy + 1), 0.3)  # wheel down inside container
    check(wait_for(s, lambda: 'ROW3' in page_text(s) and 'ROW0' not in page_text(s)),
          'wheel scrolls the nested container, not the page')
    check('BOTTOMPAGE' not in page_text(s), 'page viewport stays at the top while the container scrolls')
    click(s, cx + 2, cy, 0.25)
    s.send(' ', 0.3)
    check(wait_for(s, lambda: 'ROW5' in page_text(s) and 'ROW9' in page_text(s)),
          'Space scrolls the nested container to its bottom')
    check('BOTTOMPAGE' not in page_text(s), 'nested scroll still leaves the page at the top')
    s.send(' ', 0.3)                           # container is at its bottom: scroll the page
    check(wait_for(s, lambda: 'BOTTOMPAGE' not in page_text(s)), 'Space at the container bottom starts page scrolling')
    s.send(' ', 0.3)
    check(wait_for(s, lambda: 'BOTTOMPAGE' in page_text(s)), 'further page scroll reaches content below the container')

# g2a2a3) horizontal page scroll (programmatic, Ctrl+Right, wheel right) and
# flex-container scroll snap with explicit character-cell scrollbars.
goto(s, '%s/scrollx' % BASE)
check(wait_for(s, lambda: 'RIGHTAREA' in page_text(s) and 'SX=200' in s.g.text(0)),
      'horizontal page scrollTo updates page offset and scroll metrics')
check('LEFTAREA' not in page_text(s), 'horizontal scroll moves left content out of view')
check('RIGHTAREA' in page_text(s), 'horizontal scroll reveals content to the right')
s.send('\x1b[1;5C', 0.3)                      # Ctrl+Right
check(wait_for(s, lambda: 'SX=520' in s.g.text(0)), 'Ctrl+Right scrolls the page horizontally')
s.send('\x1b[<67;10;5M', 0.3)                 # wheel right
check(wait_for(s, lambda: 'SX=544' in s.g.text(0)), 'horizontal wheel scrolls the page horizontally')
goto(s, '%s/scrollsnap' % BASE)
check(wait_for(s, lambda: 'S0' in page_text(s)), 'scroll snap page is shown')
s0pos = find_text(s, 'S0')
check(s0pos is not None, 'scroll snap first item is visible')
if s0pos is not None:
    sx0, sy0 = s0pos
    s.send('\x1b[<65;%d;%dM' % (sx0 + 2, sy0 + 1), 0.35)  # wheel down inside the flex scroll box
    check(wait_for(s, lambda: 'S1' in s.g.text(sy0)), 'mandatory scroll snap aligns item S1 to the container start')
    check('S0' not in s.g.text(sy0), 'scroll snap scrolls past S0')
    check(any(ch in s.g.text(sy0) for ch in '█│'), 'explicit scrollbar paints a thumb or track cell')

# g2a2c) browser runtime integration: link load events, ResizeObserver geometry,
# CSS.highlights painting, View Transition cleanup, single-applied motion path
# transform and scroll-driven CSS animation.
goto(s, '%s/cssruntime' % BASE)
check(wait_for(s, lambda: 'CSS Ready' in s.g.text(0)), 'browser CSS runtime reaches ready state')
check('ABCDE' in page_text(s), 'runtime test page content is shown')
posh = find_text(s, 'ABCDE')
check(posh is not None and s.g.bg[posh[1]][posh[0] + 1] == 11, 'CSS.highlights paints the highlighted text')
red_cols = sorted(set(x for y in range(2, 23) for x in range(s.g.w) if s.g.bg[y][x] == 9))
check(red_cols == [10, 11, 12, 13], 'CSS offset-path transform is applied once at 10 cells')
s.send('\x1b[<65;40;12M', 0.3)             # wheel down scrolls the page
check(wait_for(s, lambda: 'CSS Scroll OK' in s.g.text(0)),
      'scroll-driven CSS animation updates the page')

# g2a2b) the layout viewport height is the visible page area (rows h-3), so
# height media queries and position:fixed bottom use the real page height.
goto(s, '%s/cssvh' % BASE)
check(wait_for(s, lambda: 'VHCHECK' in page_text(s) and 'ATBOTTOM' in page_text(s)), 'viewport-height test page is shown')
def vh_green():
    for y in range(2, s.g.h - 1):
        x = s.g.text(y).find('VHCHECK')
        if x >= 0:
            return s.g.fg[y][x] == 10
    return False
def bottom_row():
    for y in range(2, s.g.h - 1):
        if 'ATBOTTOM' in s.g.text(y):
            return y
    return -1
check(vh_green(), 'max-height media query matches the visible page area below the header at 24 terminal rows')
check(bottom_row() == s.g.h - 2, 'position:fixed bottom:0 sits on the last page row, above the status row')
s.resize(80, 30)
check(wait_for(s, lambda: bottom_row() == s.g.h - 2 and not vh_green()), 'growing the terminal moves fixed content and re-evaluates height media queries')
s.resize(80, 24)
check(wait_for(s, lambda: bottom_row() == s.g.h - 2 and vh_green()), 'shrinking the terminal moves fixed content back and restores height media queries')

# g2a3) the HTML document is shown before slow stylesheet/image subresources
# finish; both load in parallel and update the page when they arrive.
goto(s, '%s/prog' % BASE)
check(wait_for(s, lambda: 'PROGRESSIVE TEXT' in page_text(s), 2.0),
      'HTML page is displayed before slow CSS and image subresources finish')
def prog_ready():
    pt = page_text(s)
    if 'prog fallback' in pt:
        return False
    for y in range(2, 23):
        x = s.g.text(y).find('PROGRESSIVE TEXT')
        if x >= 0:
            return s.g.fg[y][x] == 9
    return False
check(wait_for(s, lambda: prog_ready(), 5.0),
      'slow stylesheet and image both apply after the document is already shown')

# g2a4) form values survive progressive CSS hiding an earlier control.
goto(s, '%s/progform' % BASE)
check(wait_for(s, lambda: '[AAA' in page_text(s) and '[BBB' in page_text(s), 2.0),
      'form page is interactive before its stylesheet arrives')
pos = find_text(s, '[BBB')
check(pos is not None, 'form field BBB is visible before its stylesheet arrives')
if pos is not None:
    click(s, pos[0] + 2, pos[1])
s.send('\x7f\x7f\x7fzz', 0.2)
check(wait_for(s, lambda: 'AAA' not in page_text(s) and '[zz' in page_text(s), 5.0),
      'typed form value stays on its control after progressive CSS hides an earlier control')

# g2a5) inserting a control with its default keeps existing controls aligned.
goto(s, '%s/ctrlreorder' % BASE)
check(wait_for(s, lambda: '[CCC' in page_text(s) and '[AAA' in page_text(s) and '[BBB' in page_text(s), 4.0),
      'inserted control keeps its own default and existing controls keep their values')

# g2b) links, CSS hiding, clicking through history, form controls
goto(s, '%s/links' % BASE)
check(wait_for(s, lambda: 'Go to page two' in page_text(s)), 'links page is laid out and shown')
lt = page_text(s)
check('hidden by css' not in lt, 'author CSS display:none content is not rendered')
check('After hidden.' in lt, 'content after a CSS-hidden block is shown')
pos = find_text(s, 'Go to page two')
check(pos is not None, 'link text is on screen')
click(s, pos[0] + 2, pos[1])
check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)), 'clicking a link follows it')
check((' %s/page2 ' % BASE) in s.g.text(1), 'clicking a link navigates to the resolved absolute URL')
s.send('\x1b[1;3D', 0.5)   # Alt-Left back to the cached links page
check(wait_for(s, lambda: 'Go to page two' in page_text(s)), 'back returns to the links page')
pos = find_text(s, 'Relative page')
click(s, pos[0] + 2, pos[1])
check(wait_for(s, lambda: 'Hello from the local test server.' in page_text(s)), 'relative link resolves against the page URL')
check((' %s/page ' % BASE) in s.g.text(1), 'relative link target is an absolute URL')
s.send('\x1b[1;3D', 0.4)
check(wait_for(s, lambda: 'Go to page two' in page_text(s)), 'back to the links page again')
pos = find_text(s, 'dead link')
click(s, pos[0] + 1, pos[1])
check(wait_for(s, lambda: 'no web address' in s.g.text(23), 2.0) and 'Go to page two' in page_text(s), 'javascript: link does not navigate')

# GET form: keyboard editing, Tab/Space/Enter, reset button, mouse clicks
goto(s, '%s/form' % BASE)
check(wait_for(s, lambda: '[ Two' in page_text(s)), 'form controls render with their default values')
ft = page_text(s)
check('[hi                  ]' in ft and '[ ]' in ft and '[ Two \u25be ]' in ft and '[ Go ]' in ft and '[ Clear ]' in ft, 'text, checkbox, select, submit and reset controls are drawn as widgets')
pos = find_text(s, '[hi')
click(s, pos[0] + 3, pos[1])
s.send('\x7f\x7f', 0.2)
s.send('cat', 0.3)
check('[cat                 ]' in page_text(s), 'clicking a text field focuses it and typing edits its value')
s.send('\t', 0.3)
s.send(' ', 0.3)
check('[x]' in page_text(s), 'Tab focuses the checkbox and Space toggles it')
s.send('\t', 0.25)
s.send(' ', 0.3)
check('[ Three \u25be ]' in page_text(s), 'Space cycles a focused select')
s.send('\t', 0.25)
s.send('\r', 0.25)
check(wait_for(s, lambda: 'echo q=cat&c=yes&s=three&go=Go' in page_text(s)), 'Enter on the focused submit button submits the GET form')
check('/echo?q=cat&c=yes&s=three&go=Go' in s.g.text(1), 'GET form submission puts the fields in the query string')
s.send('\x1b[1;3D', 0.5)
check(wait_for(s, lambda: '[cat' in page_text(s)), 'back returns to the form with its values preserved')
pos = find_text(s, '[ Clear ]')
click(s, pos[0] + 2, pos[1])
check('[hi                  ]' in page_text(s) and '[ ]' in page_text(s) and '[ Two \u25be ]' in page_text(s), 'clicking the reset button restores the form defaults')
pos = find_text(s, '[ ]')
click(s, pos[0] + 1, pos[1])
check('[x]' in page_text(s), 'clicking a checkbox toggles it')
pos = find_text(s, 'Two \u25be')
click(s, pos[0] + 1, pos[1])
check('[ Three \u25be ]' in page_text(s), 'clicking a select cycles its option')
pos = find_text(s, '[ Go ]')
click(s, pos[0] + 2, pos[1])
check(wait_for(s, lambda: 'echo q=hi&c=yes&s=three&go=Go' in page_text(s)), 'clicking the submit button submits the form')

# HTML 1.0/2.0 <isindex>: prompt + unnamed field; the text becomes the query
# string of the page's own URL (no field name, no '=').
goto(s, '%s/isindex' % BASE)
check(wait_for(s, lambda: 'Find:' in page_text(s) and '[                    ]' in page_text(s)), 'isindex renders its prompt and a 20-cell search field')
pos = find_text(s, '[')
click(s, pos[0] + 1, pos[1])
s.send('hello world', 0.3)
s.send('\r', 0.4)
check(wait_for(s, lambda: 'query: hello+world' in page_text(s)), 'isindex submits the text as the query string of the page URL')
check('/isindex?hello+world' in s.g.text(1), 'isindex URL has no field name or equals sign')

# POST form: typed edit, hidden input included, urlencoded body
goto(s, '%s/postform' % BASE)
check(wait_for(s, lambda: 'hello world' in page_text(s)), 'POST form page is shown')
pos = find_text(s, 'hello world')
click(s, pos[0] + 2, pos[1])
s.send('\x7f' * 11, 0.3)
s.send('yo', 0.25)
check('[yo                  ]' in page_text(s), 'editing replaces the prefilled text')
s.send('\t', 0.25)   # skips the hidden input and lands on Send
s.send('\r', 0.3)
check(wait_for(s, lambda: 'posted application/x-www-form-urlencoded msg=yo&h=1' in page_text(s)), 'POST form submission sends the urlencoded body including hidden fields')
check(hits.get('/echo-post POST', 0) == 1, 'the server saw exactly one POST request for the form')

# g2c) the page viewport is the whole page area: cell 0x0 is at (row 2, col 0),
# text is laid out at the full terminal width and alignment centres in it
def centre_offset(s, needle):
    for y in range(2, s.g.h - 1):
        row = ''.join(s.g.cells[y])
        x = row.find(needle)
        if x >= 0:
            left = x                                 # row starts at column 0, spaces not rstrip'd
            right = len(row) - (x + len(needle))
            return abs(left - right), x, y
    return None
def page_row(s, needle):
    for y in range(2, s.g.h - 1):
        row = s.g.text(y)
        if needle in row:
            return row
    return None
goto(s, '%s/centered' % BASE)
check(wait_for(s, lambda: 'CENTERED LINE' in page_text(s)), 'centred page is shown')
status = page_row(s, 'HTTP 200 OK')
check(status is not None and status.startswith('HTTP 200 OK'), 'page cell 0x0 is at the left edge (row 2, col 0)')
c = centre_offset(s, 'CENTERED LINE')
check(c is not None and c[0] <= 1, 'align=center text is centred in an 80-column terminal')
c2 = centre_offset(s, 'centre via tag')
check(c2 is not None and c2[0] <= 1, '<center> text is centred in an 80-column terminal')
lt = page_row(s, 'left aligned paragraph')
check(lt is not None and lt.startswith('left aligned paragraph'), 'left-aligned text starts at column 0 of the page')
s.resize(120, 30)
reflowed = wait_for(s, lambda: (centre_offset(s, 'CENTERED LINE') or (99, 0, 0))[1] > 40)
c3 = centre_offset(s, 'CENTERED LINE')
check(reflowed and c3 is not None and c3[0] <= 1 and c3[1] > 40, 'centred text stays centred after widening the terminal to 120 columns')
lt2 = page_row(s, 'left aligned paragraph')
check(lt2 is not None and lt2.startswith('left aligned paragraph'), 'left-aligned text still starts at column 0 at 120 columns')
s.resize(80, 24)
wait_for(s, lambda: 'CENTERED LINE' in page_text(s))

# meta charset decoding in the browser
goto(s, '%s/html-latin1' % BASE)
check(wait_for(s, lambda: 'caf\u00e9' in page_text(s)), 'windows-1252 page decodes through the meta charset')
check('caf\u00e9 \u201cquoted\u201d' in page_text(s), 'C1 punctuation is decoded from windows-1252')
check('Caf\u00e9 page' in s.g.text(0), 'tab title is decoded with the page charset')

# control bytes in an HTML title and body are sanitized
raw_mark = len(s.raw)
goto(s, '%s/html-evil' % BASE)
check(wait_for(s, lambda: 'RED' in page_text(s) and 'safe' in page_text(s)), 'HTML page with control bytes is displayed')
check('end' in page_text(s), 'text after a control byte survives')
check(b'\x1b[31m' not in s.raw[raw_mark:] and b'\x07' not in s.raw[raw_mark:], 'raw escape bytes in HTML title/body never reach the terminal')
check('bad' in s.g.text(0), 'tab title containing an escape byte still renders as text')
os.write(s.fd, b'q'); s.wait_exit(1.5); s.close()

# PNG/GIF images: own decoders, coloured character art, decode errors
s = Session(); s.read(0.5)
BLOCKS = '█▀▄▌▐▖▗▘▝▚▞▙▛▜▟▁▂▃▅▆▇▉▊▋▍▎▏▔▕░▒▓'
ASCII_GLYPHS = ''.join(chr(c) for c in range(33, 127))
def is_art(y, x):
    ch = s.g.cells[y][x]
    if ch in BLOCKS:
        return s.g.fg[y][x] is not None or s.g.bg[y][x] is not None
    return ch in ASCII_GLYPHS and s.g.bg[y][x] is not None

# Default calibration is 8 x 18 screen pixels per character cell, so images
# occupy their real pixel size (one image pixel is one screen pixel).
goto(s, '%s/frogfind' % BASE)
check(wait_for(s, lambda: 'FrogFind!' in page_text(s) and any(is_art(y, x) for y in range(5, 23) for x in range(80))), 'FrogFind logo renders at real pixel size with default cells')
check('FrogFind frog logo' not in page_text(s), 'FrogFind logo alt text is replaced by the image')
art_rows = [y for y in range(5, 23) if any(is_art(y, x) for x in range(80))]
art_xs = [x for y in art_rows for x in range(80) if is_art(y, x)]
check(3 <= len(art_rows) <= 5, '174x80 logo takes 5 rows at 18 px per cell (got %d)' % len(art_rows))
check(art_xs and max(art_xs) - min(art_xs) + 1 <= 22, '174x80 logo takes 22 columns at 8 px per cell (got %d)' % (max(art_xs) - min(art_xs) + 1 if art_xs else 0))
check(art_xs and min(art_xs) >= 29, 'logo is centred for its 22-cell width')

goto(s, '%s/centerimg' % BASE)
check(wait_for(s, lambda: any(is_art(y, x) for y in range(2, 23) for x in range(80)) and 'centred gif fallback' not in page_text(s)), 'centred 4x2 GIF collapses to one cell with default cells')
cx = None
for y in range(2, 23):
    for x in range(80):
        if is_art(y, x):
            cx = x
            break
    if cx is not None:
        break
check(cx == 39, 'one-cell centred image starts at column 39 in an 80-column terminal')

goto(s, '%s/png' % BASE)
check(wait_for(s, lambda: s.g.cells[5][0] == '▌'), '4x2 PNG samples two colours in one cell with default cells')
check(s.g.fg[5][0] == 9 and s.g.bg[5][0] == 12, 'PNG cell uses red ink and blue background')
check(all(c is None for c in s.g.fg[5][1:]) and all(c is None for c in s.g.bg[5][1:]), 'a one-column image leaves the rest of the row unstyled')

# Image batches arriving in waves coalesce into one relayout instead of
# repainting once per wave.
os.write(s.fd, b'\x0c'); s.read(0.03)
os.write(s.fd, ('%s/imgsync' % BASE).encode()); s.read(0.03)
os.write(s.fd, b'\r')
art_counts = []
t_start = time.time()
while time.time() - t_start < 1.4:
    s.read(0.01)
    n_art = sum(1 for y in range(2, 23) for x in range(80) if is_art(y, x))
    if not art_counts or art_counts[-1] != n_art:
        art_counts.append(n_art)
    if art_counts[-1] >= 8 and time.time() - t_start > 0.6:
        break
check(art_counts and art_counts[-1] >= 8, 'all batched images appear (%r)' % (art_counts,))
check(len(art_counts) <= 2 and (len(art_counts) == 1 or (art_counts[0] == 0 and len(art_counts) == 2)),
      'an image batch repaints once instead of per wave (%r)' % (art_counts,))

# Calibrate the character cell to 1 x 2 px through the settings menu so the
# remaining image checks can inspect individual pixel cells.
s.send('?', 0.25)
check('Character width' in menu_dump(s) and '8 px' in menu_dump(s), 'calibration menu shows the 8 px default width')
check('Character height' in menu_dump(s) and '18 px' in menu_dump(s), 'calibration menu shows the 18 px default height')
s.send('j', 0.1)
s.send('j', 0.1)
check('Character width' in menu_dump(s), 'j moves the menu selection to Character width')
s.send('h' * 7, 0.25)
check('1 px' in menu_dump(s), 'h decreases the character width to 1 px')
s.send('j', 0.1)
s.send('h' * 16, 0.3)
check('2 px' in menu_dump(s), 'h decreases the character height to 2 px')
s.send('\x1b', 0.2)
check('Settings' not in menu_dump(s), 'Esc closes the settings menu after calibrating')

goto(s, '%s/png' % BASE)
check(wait_for(s, lambda: s.g.text(5).startswith('████')), 'PNG page renders block character art')
check('HTTP 200 OK' in s.g.text(2) and 'image/png' in s.g.text(2), 'PNG response header shows status and content type')
check([s.g.fg[5][x] for x in range(4)] == [9, 9, 12, 12], 'PNG pixel colours map to red and blue ink')
check([s.g.bg[5][x] for x in range(4)] == [9, 9, 12, 12], 'PNG cells fill the background with the pixel colour')
check(all(c is None for c in s.g.fg[5][4:]) and all(c is None for c in s.g.bg[5][4:]), 'cells to the right of the image stay unstyled')

goto(s, '%s/badpng' % BASE)
check(wait_for(s, lambda: "couldn't be decoded" in page_text(s)), 'invalid PNG shows a decode error')
check('unknown image format' in page_text(s), 'PNG decode error names the problem')
check(not any(is_art(y, x) for y in range(5, 23) for x in range(80)), 'invalid PNG draws no image cells')

goto(s, '%s/imgdata' % BASE)
check(wait_for(s, lambda: 'before' in page_text(s) and 'after' in page_text(s) and any(is_art(y, x) for y in range(2, 23) for x in range(80))), 'inline data:image/png is drawn in an HTML page')
check('fallback' not in page_text(s), 'inline PNG alt text is not shown when the image decodes')
ix = iy = None
for y in range(2, 23):
    for x in range(80):
        if is_art(y, x):
            ix, iy = x, y
            break
    if ix is not None:
        break
check(ix is not None and s.g.fg[iy][ix] == 9 and s.g.bg[iy][ix] == 12, 'inline PNG cell uses the red foreground and blue background')

goto(s, '%s/gif' % BASE)
check(wait_for(s, lambda: s.g.text(5).startswith('▀▀█▀')), 'GIF page renders block character art')
check('HTTP 200 OK' in s.g.text(2) and 'image/gif' in s.g.text(2), 'GIF response header shows status and content type')
check([s.g.fg[5][x] for x in range(4)] == [9, 10, 12, 11], 'GIF ink colours map to xterm colours')
check([s.g.bg[5][x] for x in range(4)] == [233, 11, 12, 10], 'GIF background colours map to xterm colours')
check(all(c is None for c in s.g.fg[5][4:]) and all(c is None for c in s.g.bg[5][4:]), 'cells to the right of the GIF stay unstyled')

goto(s, '%s/badgif' % BASE)
check(wait_for(s, lambda: "couldn't be decoded" in page_text(s)), 'invalid GIF shows a decode error')
check('unknown image format' in page_text(s), 'GIF decode error names the problem')
check(not any(is_art(y, x) for y in range(5, 23) for x in range(80)), 'invalid GIF draws no image cells')

goto(s, '%s/imgpage' % BASE)
check(wait_for(s, lambda: 'before' in page_text(s) and 'after' in page_text(s) and '▀▀█▀' in page_text(s)), 'remote <img src> GIF is fetched and drawn in an HTML page')
check('remote gif fallback' not in page_text(s), 'remote GIF alt text is not shown when the image loads')
ix = iy = None
for y in range(2, 23):
    if '▀▀█▀' in s.g.text(y):
        ix, iy = s.g.text(y).index('▀▀█▀'), y
        break
check(ix is not None and [s.g.fg[iy][ix + k] for k in range(4)] == [9, 10, 12, 11], 'remote GIF uses the GIF ink colours')
check(ix is not None and [s.g.bg[iy][ix + k] for k in range(4)] == [233, 11, 12, 10], 'remote GIF uses the GIF background colours')
check('[remote broken fallback]' in page_text(s), 'remote image that fails to decode falls back to alt text')

goto(s, '%s/centerimg' % BASE)
check(wait_for(s, lambda: '▀▀█▀' in page_text(s) and 'centred gif fallback' not in page_text(s)), 'centred remote GIF is drawn without alt text')
cx = None
for y in range(2, 23):
    if '▀▀█▀' in s.g.text(y):
        cx = s.g.text(y).index('▀▀█▀')
        break
check(cx == 38, 'centred 4-cell image starts at column 38 in an 80-column terminal')

goto(s, '%s/frogfind' % BASE)
check(wait_for(s, lambda: 'FrogFind!' in page_text(s) and any(is_art(y, x) for y in range(5, 23) for x in range(80))), 'FrogFind-like page renders its remote logo as character art')
check('FrogFind frog logo' not in page_text(s), 'FrogFind logo alt text is replaced by the image')
art_rows = [y for y in range(5, 23) if any(is_art(y, x) for x in range(80))]
art_xs = [x for y in art_rows for x in range(80) if is_art(y, x)]
check(len(art_rows) <= 18, 'calibrated 1x2 px FrogFind logo fits the visible rows (got %d)' % len(art_rows))
check(art_xs and max(art_xs) - min(art_xs) + 1 <= 80, 'calibrated 1x2 px FrogFind logo is shrunk to at most 80 columns (got %d)' % (max(art_xs) - min(art_xs) + 1 if art_xs else 0))

goto(s, '%s/img404' % BASE)
check(wait_for(s, lambda: 'remote missing fallback' in page_text(s)), 'missing remote image falls back to alt text')
check(not any(is_art(y, x) for y in range(5, 23) for x in range(80)), 'missing remote image draws no image cells')

goto(s, '%s/webpimg' % BASE)
check(wait_for(s, lambda: 'before' in page_text(s) and '▀▀█▀' in page_text(s)), 'a .webp image URL falls back to the original format')
check('webp fallback' not in page_text(s), 'webp fallback image alt text is not shown when the fallback decodes')

goto(s, '%s/origimg' % BASE)
check(wait_for(s, lambda: 'orig-before' in page_text(s) and '▀▀█▀' in page_text(s)), 'a .webp image URL uses the original URL when it decodes')
check(hits.get('/orig.webp', 0) == 1 and hits.get('/orig', 0) == 0, 'decodable original .webp URL does not request the suffix-less fallback')
os.write(s.fd, b'q'); s.wait_exit(1.5); s.close()


# ---------------------------------------------------------------- JavaScript and CORS
s = Session(); s.read(0.6)
goto(s, '%s/js' % BASE)
check(wait_for(s, lambda: 'inline ran' in page_text(s)), 'inline script runs and updates the DOM')
check(wait_for(s, lambda: 'timer ran' in page_text(s), 3.0), 'setTimeout callback runs')
check('After JS' in s.g.text(0), 'document.title updates the tab title')
check('appended' in page_text(s), 'script-created nodes are rendered')
check('initial' not in page_text(s) and 'no timer' not in page_text(s), 'DOM text replacements are reflected')

goto(s, '%s/slowfirstpaint' % BASE)
check('FIRST-PAINT-STATIC' in page_text(s),
      'static page content paints before a slow inline script finishes')
check('script-pending' in page_text(s) and 'SCRIPT-FINISHED' not in page_text(s),
      'the script has not run yet at first paint')
check(wait_for(s, lambda: 'SCRIPT-FINISHED' in page_text(s), 4.0),
      'the deferred inline script still runs and updates the page')

goto(s, '%s/jsext' % BASE)
check(wait_for(s, lambda: 'ext ran' in page_text(s), 4.0), 'external script is fetched and executed')
check('External JS' in s.g.text(0), 'external script updates the title')

goto(s, '%s/manyjs' % BASE)
want_many = 'many scripts ran:18:' + ','.join(str(i) for i in range(18)) + ','
check(wait_for(s, lambda: want_many in page_text(s), 6.0), 'more than 16 external scripts all execute in document order')

goto(s, '%s/extfont' % BASE)
check(wait_for(s, lambda: 'fontfaces=1' in page_text(s), 3.0),
      'external @font-face still registers with document.fonts for normal sheets')

goto(s, '%s/cssslice' % BASE)
check(wait_for(s, lambda: 'CSS-FILLER-TOP' in page_text(s), 2.0),
      'page with many stylesheets shows content before link load events finish')
t_scroll = time.time()
os.write(s.fd, b' ')
scrolled = False
while time.time() - t_scroll < 1.2:
    s.read(0.02)
    if 'CSS-FILLER-TOP' not in page_text(s):
        scrolled = True
        break
scroll_delay = time.time() - t_scroll
check(scrolled and scroll_delay < 0.6,
      'page scrolls while stylesheet load events are running (%.2fs)' % scroll_delay)
check('CSS Done' not in s.g.text(0), 'stylesheet load events have not all run when scroll is handled')
check(wait_for(s, lambda: 'CSS Done' in s.g.text(0), 6.0),
      'all stylesheet load events still run')

goto(s, '%s/scriptslice' % BASE)
check(wait_for(s, lambda: 'FILLER-TOP' in page_text(s), 2.0),
      'script-heavy page shows content before external scripts finish')
t_scroll = time.time()
os.write(s.fd, b' ')
scrolled = False
while time.time() - t_scroll < 1.2:
    s.read(0.02)
    if 'FILLER-TOP' not in page_text(s):
        scrolled = True
        break
scroll_delay = time.time() - t_scroll
check(scrolled and scroll_delay < 0.9,
      'page scrolls while external scripts are still executing (%.2fs)' % scroll_delay)
check('Slice Done' not in s.g.text(0), 'scripts have not all finished when the scroll is handled')
check(wait_for(s, lambda: 'Slice Done' in s.g.text(0), 6.0),
      'all time-sliced external scripts still run in order')

goto(s, '%s/jsfetch' % BASE)
check(wait_for(s, lambda: 'got:api-data' in page_text(s), 4.0), 'fetch() resolves a same-origin response')
check(wait_for(s, lambda: 'xhr:api-data' in page_text(s), 4.0), 'XMLHttpRequest loads a same-origin response')
check(wait_for(s, lambda: 'redir:1:api-data' in page_text(s), 4.0), 'fetch() follows redirects and sets redirected')
check(wait_for(s, lambda: 'manual:opaqueredirect:0' in page_text(s), 4.0), "fetch() redirect:'manual' returns an opaque redirect")
check(wait_for(s, lambda: 'error:rejected' in page_text(s), 4.0), "fetch() redirect:'error' rejects on redirect")

goto(s, '%s/jscors' % BASE)
check(wait_for(s, lambda: 'simple:cors-ok' in page_text(s), 4.0), 'cross-origin simple fetch succeeds with ACAO')
check(wait_for(s, lambda: 'pre:preflight-ok:hi' in page_text(s), 4.0), 'cross-origin preflighted POST succeeds')
check(wait_for(s, lambda: 'blocked' in page_text(s) and 'c3 pending' not in page_text(s), 4.0), 'cross-origin fetch without ACAO is blocked')
check('leak:secret' not in page_text(s), 'blocked cross-origin response body is not exposed')

goto(s, '%s/jsevents' % BASE)
check(wait_for(s, lambda: 'prevent link' in page_text(s)), 'event page renders')
pos = find_text(s, 'prevent link')
click(s, pos[0] + 2, pos[1])
check(wait_for(s, lambda: 'link prevented' in page_text(s)), 'click listener runs and preventDefault cancels link navigation')
check('%s/jsevents' % BASE in s.g.text(1), 'cancelled link stays on the page')
pos = find_text(s, '[ Sub ]')
click(s, pos[0] + 1, pos[1])
check(wait_for(s, lambda: 'submit prevented' in page_text(s)), 'submit listener runs and preventDefault cancels form submission')
check('%s/jsevents' % BASE in s.g.text(1), 'cancelled submit stays on the page')

goto(s, '%s/jshist' % BASE)
check(wait_for(s, lambda: '[ Go ]' in page_text(s)), 'history page renders')
pos = find_text(s, '[ Go ]')
click(s, pos[0] + 1, pos[1])
check(wait_for(s, lambda: 'pushed' in page_text(s)), 'pushState click handler runs')
check(wait_for(s, lambda: '/state-path' in s.g.text(1)), 'pushState updates the address bar')
os.write(s.fd, b'q'); s.wait_exit(1.0); s.close()

s = Session(); s.read(0.6)
goto(s, '%s/jsclicks' % BASE)
check(wait_for(s, lambda: 'Prevent link' in page_text(s)), 'click test page renders')
rev0 = [s.g.rev_cells(y) for y in range(2, 23)]
s.send('\x1b[<0;6;24M\x1b[<0;6;24m', 0.25)  # status row is outside the page viewport
check([s.g.rev_cells(y) for y in range(2, 23)] == rev0, 'clicking the status row is ignored by the page')
pos = find_text(s, 'Prevent link')
check(pos is not None, 'preventDefault link is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'ev=pointerdown>mousedown>pointerup>mouseup>click|prevented' in page_text(s)),
          'mouse and pointer events fire in order and click preventDefault is honoured')
    check(wait_for(s, lambda: ('pd=%d,%d:true:true:0:1' % ((pos[0] + 1) * 8, (pos[1] - 2) * 18)) in page_text(s)),
          'pointerdown carries mapped viewport coordinates and button state')
    check('%s/jsclicks' % BASE in s.g.text(1), 'prevented link stays on the page')
pos = find_text(s, 'Plain target')
check(pos is not None, 'plain element target is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'plain=%d,%d:0:0' % ((pos[0] + 1) * 8, (pos[1] - 2) * 18) in page_text(s)),
          'click reaches a plain element listener with mapped coordinates')
pos = find_text(s, 'Btn click')
check(pos is not None, 'test button is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'btnclick=' in page_text(s) and 'prevented=false' in page_text(s)),
          'button click reaches its click listener with button 0')
pos = find_text(s, '[ ]')
check(pos is not None, 'checkbox is visible before click')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: '[x]' in page_text(s)), 'clicking a checkbox toggles it using the cached page layout')
check(wait_for(s, lambda: 'timer-fired' in page_text(s), 2.0), 'timer callback still runs after clicks')
pos = find_text(s, 'OVERLAY')
check(pos is not None, 'absolute overlay link is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)),
          'clicking a link inside an absolute overlay navigates')
goto(s, '%s/jsclicks' % BASE)
check(wait_for(s, lambda: 'Prevent link' in page_text(s)), 'click test page reloads')
for _ in range(6):
    if find_text(s, 'Low link') is not None:
        break
    s.send(' ', 0.2)
pos = find_text(s, 'Low link')
check(pos is not None, 'low link is visible after scrolling')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)),
          'clicking a link after scrolling hits the scrolled cell')
goto(s, '%s/inlineclick' % BASE)
check(wait_for(s, lambda: 'SPAN TARGET' in page_text(s)), 'inline click test page loads')
pos = find_text(s, 'SPAN TARGET')
check(pos is not None, 'inline span is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'span:tag' in page_text(s)), 'click targets the real inline span element')
    check(wait_for(s, lambda: 'outer:tag' in page_text(s)), 'inline click bubbles from the span to its enclosing block')
pos = find_text(s, 'BOX')
check(pos is not None, 'inline-block box is visible')
if pos is not None:
    click(s, pos[0] + 5, pos[1] + 1)
    check(wait_for(s, lambda: 'box:box' in page_text(s)), 'click in an inline-block box blank area targets the box')
pos = find_text(s, 'CARD LINK')
check(pos is not None, 'inline-block anchor link is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'Another local page entirely.' in page_text(s)),
          'clicking an inline-block anchor follows its link')
goto(s, '%s/nestedframes' % BASE)
check(wait_for(s, lambda: 'PARENT-TOP' in page_text(s) and 'OUTER-TOP' in page_text(s)),
      'parent page and outer iframe load')
check(wait_for(s, lambda: 'INNER-LINK' in page_text(s) and 'inner=none' in page_text(s)),
      'nested inner iframe loads and appears inside the outer frame')
check('INNER-BOTTOM' not in page_text(s), 'inner iframe content below its viewport is clipped before scrolling')
pos = find_text(s, 'INNER-LINK')
check(pos is not None, 'inner iframe span is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'inner:clicked' in page_text(s)),
          'click reaches an inline element in the nested iframe')
    check('%s/nestedframes' % BASE in s.g.text(1), 'clicking inside the inner frame does not navigate the top page')
pos = find_text(s, 'ILINE2')
check(pos is not None, 'inner iframe filler line is visible')
if pos is not None:
    for _ in range(4):
        s.send('\x1b[<65;%d;%dM' % (pos[0] + 1, pos[1] + 1), 0.3)
    check(wait_for(s, lambda: 'INNER-BOTTOM' in page_text(s)),
          'wheel over the inner iframe scrolls the inner iframe content')
    check('PARENT-TOP' in page_text(s) and 'OUTER-TOP' in page_text(s),
          'scrolling the inner iframe leaves the outer frame and top page in place')
pos = find_text(s, 'INNER-NAV')
check(pos is not None, 'inner iframe link is visible after inner scroll')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'FRAME CLICKED TARGET' in page_text(s)),
          'clicking a link inside the inner iframe loads the target in that frame')
    check('%s/nestedframes' % BASE in s.g.text(1), 'nested frame link navigation keeps the top page URL')
pos = find_text(s, 'OFILL0')
check(pos is not None, 'outer iframe content is visible')
if pos is not None:
    for _ in range(5):
        s.send('\x1b[<65;%d;%dM' % (pos[0] + 1, pos[1] + 1), 0.3)
    check(wait_for(s, lambda: 'OUTER-BOTTOM' in page_text(s)),
          'wheel over the outer iframe scrolls the outer iframe content')
    check('PARENT-TOP' in page_text(s), 'scrolling the outer iframe leaves the top page in place')
goto(s, '%s/frameform' % BASE)
check(wait_for(s, lambda: 'PARENT-FORM' in page_text(s) and 'CHECK' in page_text(s) and 'flog=none' in page_text(s)),
      'iframe form page loads')
pos = find_text(s, '[ ]')
check(pos is not None, 'iframe checkbox is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: '[x]' in page_text(s)), 'clicking an iframe checkbox toggles it')
    check(wait_for(s, lambda: 'changed=true' in page_text(s)), 'iframe change event sees the checked value')
pos = find_text(s, '[ Reset ]')
check(pos is not None, 'iframe reset button is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: '[x]' not in page_text(s) and '[ ]' in page_text(s)),
          'iframe reset button resets the frame checkbox')
pos = find_text(s, '[ ]')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: '[x]' in page_text(s)), 'iframe checkbox toggles again before submit')
pos = find_text(s, '[ Sub ]')
check(pos is not None, 'iframe submit button is visible')
if pos is not None:
    click(s, pos[0] + 1, pos[1])
    check(wait_for(s, lambda: 'FRAME FORM SUBMITTED' in page_text(s)), 'iframe form submits inside the frame')
    check(wait_for(s, lambda: 'c=on' in page_text(s)), 'iframe form submit sends the frame checkbox value')
    check('%s/frameform' % BASE in s.g.text(1), 'iframe form submit keeps the top page URL')
goto(s, '%s/framepointer' % BASE)
check(wait_for(s, lambda: 'FRAME-POINTER' in page_text(s) and 'DRAG TARGET' in page_text(s)),
      'iframe pointer page loads')
pos = find_text(s, 'DRAG TARGET')
check(pos is not None, 'iframe drag target is visible')
if pos is not None:
    px0 = pos[0] + 2
    py0 = pos[1]
    s.send('\x1b[<0;%d;%dM' % (px0 + 1, py0 + 1), 0.15)
    check(wait_for(s, lambda: 'down=' in page_text(s)), 'pointerdown inside an iframe is reported')
    down = None
    for line in page_text(s).splitlines():
        if 'down=' in line:
            down = line.split('down=', 1)[1].split()[0]
    s.send('\x1b[<32;%d;%dM' % (px0 + 6, py0 + 1), 0.3)
    check(wait_for(s, lambda: 'move=' in page_text(s)), 'pointermove inside an iframe is reported')
    moved = None
    for line in page_text(s).splitlines():
        if 'move=' in line:
            moved = line.split('move=', 1)[1].split()[0]
    check(down is not None and moved is not None and down != moved,
          'iframe pointermove updates client coordinates')
    if down is not None and moved is not None:
        try:
            dx, dy = [int(v) for v in down.split(',')]
            mx, my = [int(v) for v in moved.split(',')]
            check(mx == dx + 5 * 8 and my == dy,
                  'iframe pointermove coordinates match the dragged cell offset')
        except ValueError:
            check(False, 'iframe pointermove coordinates parse')
    s.send('\x1b[<0;%d;%dM' % (px0 + 6, py0 + 1), 0.2)
goto(s, '%s/framescript' % BASE)
check(wait_for(s, lambda: 'SCRIPT-PARENT' in page_text(s)),
      'scripted frame scroll page loads')
check(wait_for(s, lambda: 'SCRIPT-BOTTOM' in page_text(s)),
      'window.scrollTo inside a frame scrolls that frame')
check('SCRIPT-PARENT' in page_text(s), 'scripted frame scroll leaves the top page in place')
os.write(s.fd, b'q'); s.wait_exit(1.0); s.close()

# h) URL given on the command line loads at startup
s = Session(args=['--no-such-flag'])
pid, st = s.wait_exit(2.0)
check(pid == s.pid and os.WIFEXITED(st) and os.WEXITSTATUS(st) != 0, 'unknown option exits with an error status')
s.close()

s = Session(args=['127.0.0.1:%d/page?x=cli' % PORT]); s.read(0.5)
check(wait_for(s, lambda: 'Hello from the local test server.' in page_text(s)), 'URL given on the command line loads at startup')
check('query=cli' in page_text(s) and '?x=cli' in s.g.text(1), 'startup URL keeps its query string')
os.write(s.fd, b'q'); s.wait_exit(1.5); s.close()

srv.shutdown()
srv.server_close()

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
check(wait_until(s, lambda: 'Mono' in menu_dump(s), 6.0), 'NO_COLOR starts in the Mono theme')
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
check(wait_until(s, lambda: 'New Tab' in s.g.text(0), 6.0), 'empty address + Enter goes to the home page')
os.write(s.fd, b'q'); s.wait_exit(1.0); s.close()

print()
print('RESULT:', 'ALL PASS' if not fails else f'{len(fails)} FAILED: {fails}')
sys.exit(1 if fails else 0)
