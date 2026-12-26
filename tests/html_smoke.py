#!/usr/bin/env python3
"""Local-server tests for btui's HTML pipeline (--dump).

Starts a local HTTP server and checks what --dump prints for HTML pages:
visible text, sniffing, charset handling (transport, BOM, meta, fallback),
entities, hidden elements, malformed markup and deep nesting. Plain-text
responses must still come out raw. Run via CTest or directly:

    python3 tests/html_smoke.py ./build/btui
"""

import base64
import http.server
import os
import subprocess
import sys
import tempfile
import threading

BTUI = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.abspath("build/btui")

passed = 0
failed = 0


def check(name, ok, detail=""):
    global passed, failed
    if ok:
        passed += 1
        print(f"ok   {name}")
    else:
        failed += 1
        print(f"FAIL {name}" + (f"  [{detail}]" if detail else ""))


# path -> (status, content_type or None, body bytes)
ROUTES = {}


def route(path, body, ctype="text/html; charset=utf-8", status=200):
    if isinstance(body, str):
        body = body.encode("utf-8")
    ROUTES[path] = (status, ctype, body)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_GET(self):
        path = self.path.split("?", 1)[0]
        entry = ROUTES.get(path)
        if entry is None:
            body = b"not found"
            self.send_response(404)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        status, ctype, body = entry
        self.send_response(status)
        if ctype is not None:
            self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


# ---------------------------------------------------------------- routes

route(
    "/full",
    '<!doctype html><html><head><title>Smoke Page</title>'
    '<style>body { color: red; }</style>'
    '<template><p>hidden template</p></template>'
    '<script>var x = "<p>not text</p>";</script></head><body>'
    '<h1>Main Heading</h1>'
    '<p>First paragraph with <b>bold</b>, <i>italic</i> and &copy; &amp; &lt;tags&gt;.</p>'
    '<p>Second paragraph.<br>After the break.</p>'
    '<ul><li>one<li>two</ul>'
    '<table><caption>Data</caption><tr><th>Key<th>Val<tr><td>a<td>1</table>'
    '<pre>line one\n  line two</pre>'
    '<!-- comment text -->'
    '<p title="secret attribute">Tail text</p>'
    '</body></html>',
)

route("/plain", "<p>not html at all</p>\n", "text/plain; charset=utf-8")
route("/octet-html", "<!doctype html><html><body><p>Sniffed octet</p></body></html>", "application/octet-stream")
route("/octet-text", "just text <not a tag", "application/octet-stream")
route("/no-ctype", "<!doctype html><p>Sniffed no type</p>", None)
route("/upper", "<p>Upper type caf\u00e9</p>", "Text/HTML; Charset=UTF-8")
route(
    "/xhtml",
    '<?xml version="1.0"?><html xmlns="http://www.w3.org/1999/xhtml"><body><p>XHTML ok</p></body></html>',
    "application/xhtml+xml; charset=utf-8",
)
route("/empty", "", "text/html")
route("/layout-only", "<!doctype html><html><head><title>Only a title</title></head><body> </body></html>", "text/html")
route("/comments-only", "<!-- just a comment -->", "text/html")

# charsets
route("/cp1252-auto", b"<html><body><p>caf\xe9 \x93quoted\x94</p></body></html>", "text/html")
route(
    "/cp1252-meta",
    b'<html><head><meta charset="windows-1252"><title>Caf\xe9 page</title></head>'
    b"<body><p>caf\xe9 \x93quoted\x94</p></body></html>",
    "text/html",
)
route(
    "/meta-late",
    b"<!--" + b"x" * 1100 + b'--><meta charset="windows-1252"><title>Late</title>'
    b"<p>caf\xe9 late</p>",
    "text/html",
)
route(
    "/transport-wins",
    b'<html><head><meta charset="windows-1252"></head><body><p>caf\xc3\xa9 transport</p></body></html>',
    "text/html; charset=utf-8",
)
route(
    "/utf8-bom",
    b"\xef\xbb\xbf" + b'<meta charset="windows-1252"><p>caf\xc3\xa9 bom</p>',
    "text/html",
)
route(
    "/utf16le-bom",
    b"\xff\xfe" + '<meta charset="utf-16"><p>wide le</p>'.encode("utf-16-le"),
    "text/html",
)
route(
    "/utf16be-bom",
    b"\xfe\xff" + '<meta charset="utf-16"><p>wide be</p>'.encode("utf-16-be"),
    "text/html",
)

# text shapes
route("/entities", "<p>&amp; &lt; &gt; &quot; &#39; &nbsp;x &hellip; &mdash;</p>", "text/html; charset=utf-8")
route("/attrs-hidden", '<p title="secret attribute" data-x="also hidden">visible</p>', "text/html")
route(
    "/script-tricky",
    '<script><!-- <script> x </script> --></script><p>after script</p>',
)
route("/unterminated-comment", "<p>before</p><!-- never closed", "text/html")
route("/nul-crlf", b"<p>a\r\nb\r\nc\x00d</p>", "text/html; charset=utf-8")
route("/whitespace", "<p>   spaced    out   </p>", "text/html")
route(
    "/malformed",
    "<div><p>one<p>two</div></span></p><table><td>orphan</table>trailing < broken &bogus; <div",
    "text/html",
)
route("/big-attr", '<p data-big="' + "z" * 100000 + '">after big attr</p>', "text/html")
route("/deep", "<div>" * 5000 + "deep text" + "</div>" * 5000, "text/html")
route("/long-text", "<p>" + "word " * 40000 + "</p>", "text/html")

# SVG (standalone documents and inline <svg> are rendered as text-symbol art)
route(
    "/svg-doc",
    '<?xml version="1.0"?>\n<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8" width="8" height="8">'
    '<title>SVG Smoke</title><rect width="8" height="8" fill="black"/></svg>',
    "image/svg+xml; charset=utf-8",
)
route(
    "/svg-sniffed",
    '<!-- c --><svg viewBox="0 0 8 8"><rect width="8" height="4"/></svg>',
    None,
)
route(
    "/svg-circle",
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 40">'
    '<circle cx="20" cy="20" r="15" fill="none" stroke="black" stroke-width="0.3"/></svg>',
    "image/svg+xml",
)
route(
    "/svg-empty",
    '<svg xmlns="http://www.w3.org/2000/svg"><defs><rect width="8" height="8"/></defs></svg>',
    "image/svg+xml",
)
PNG_4X2_B64 = 'iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAIAAADwyuo0AAAAE0lEQVR4nGP4z8AARGDiPwMyBwBnsgf5Q2OaZwAAAABJRU5ErkJggg=='
PNG_1X2_B64 = 'iVBORw0KGgoAAAANSUhEUgAAAAEAAAACCAIAAAAW4yFwAAAADUlEQVR4nGP4zwAC/wEIAAH/2ZC7NQAAAABJRU5ErkJggg=='
GIF_4X2_B64 = 'R0lGODdhBAACAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACwAAAAABAACAAAIDAABBBAwgMAAAQECAgA7'
route("/png", base64.b64decode(PNG_4X2_B64), "image/png")
route("/png-sniffed", base64.b64decode(PNG_1X2_B64), None)
route("/png-bad", b"this is not a png", "image/png")
route("/gif", base64.b64decode(GIF_4X2_B64), "image/gif")
route("/gif-sniffed", base64.b64decode(GIF_4X2_B64), None)
route("/gif-bad", b"this is not a gif", "image/gif")
route("/inline-svg", '<p>before</p><svg viewBox="0 0 8 8"><rect width="8" height="8"/></svg><p>after</p>')
route("/inline-svg-hidden", '<p>a</p><svg display="none"><rect width="8" height="8"/></svg><p>b</p>')


# ---------------------------------------------------------------- runner


def run(args, timeout=25):
    env = os.environ.copy()
    with tempfile.TemporaryDirectory() as td:
        log_path = os.path.join(td, "btui.log")
        env["BTUI_LOG"] = log_path
        try:
            p = subprocess.run([BTUI] + args, capture_output=True, timeout=timeout, env=env, cwd=td)
        except subprocess.TimeoutExpired:
            return 124, b"", "TIMEOUT (subprocess did not exit)", ""
        log_text = ""
        try:
            with open(log_path, "r", encoding="utf-8", errors="replace") as f:
                log_text = f.read()
        except OSError:
            pass
        return p.returncode, p.stdout, p.stderr.decode("utf-8", "replace"), log_text


def main():
    if not os.path.exists(BTUI):
        print(f"btui binary not found: {BTUI}")
        sys.exit(2)

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    srv.daemon_threads = True
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{port}"
    print(f"local server on port {port}")

    def dump(path, secs=15):
        return run(["--timeout", str(secs), "--dump", base + path])

    # ---- visible text: tags stripped, hidden content dropped, structure kept
    code, out, err, _ = dump("/full")
    txt = out.decode("utf-8", "replace")
    check("rich HTML page dumps successfully", code == 0 and err.strip() == "", f"code={code} err={err.strip()!r}")
    check("HTML text is valid UTF-8 and newline-terminated", txt != "" and txt.endswith("\n") and "\ufffd" not in txt, repr(txt[:120]))
    check("heading text is shown", "Main Heading\n" in txt, repr(txt[:160]))
    check("inline tags are stripped and entities decoded", "First paragraph with bold, italic and \u00a9 & <tags>." in txt, repr(txt))
    check("paragraph and <br> break are shown", "Second paragraph." in txt and "After the break." in txt, repr(txt))
    check("list items are bulleted", "\u2022 one\n" in txt and "\u2022 two\n" in txt, repr(txt))
    check("table rows keep cell separators", "Key | Val\n" in txt and "a | 1\n" in txt, repr(txt))
    check("preformatted text keeps its spacing", "line one\n  line two\n" in txt, repr(txt))
    check("script, style, template and comment text is dropped", "not text" not in txt and "color: red" not in txt and "hidden template" not in txt and "comment text" not in txt, repr(txt))
    check("title is not repeated in the body", "Smoke Page" not in txt, repr(txt))
    check("attribute values are not shown", "secret attribute" not in txt and "Tail text" in txt, repr(txt))
    check("dump output is plain text with no markup or NUL bytes", "<" not in txt.replace("<tags>", "") and "\x00" not in txt, repr(txt[:200]))

    # ---- content-type based handling
    code, out, err, _ = dump("/plain")
    check("text/plain is printed raw", code == 0 and out == b"<p>not html at all</p>\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/octet-html")
    check("HTML in application/octet-stream is sniffed", code == 0 and out == b"Sniffed octet\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/octet-text")
    check("plain text in application/octet-stream stays raw", code == 0 and out == b"just text <not a tag", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/no-ctype")
    check("HTML without a Content-Type is sniffed", code == 0 and out == b"Sniffed no type\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/upper")
    check("Content-Type and charset parameter are case-insensitive", code == 0 and out.decode("utf-8", "replace").strip() == "Upper type caf\u00e9", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/xhtml")
    check("application/xhtml+xml is parsed as HTML", code == 0 and out == b"XHTML ok\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/empty")
    check("empty HTML body dumps nothing", code == 0 and out == b"", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/layout-only")
    check("HTML with only a title and empty body dumps nothing", code == 0 and out == b"", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/comments-only")
    check("HTML with only a comment dumps nothing", code == 0 and out == b"", f"code={code} out={out[:80]!r}")

    # ---- charset handling
    code, out, err, _ = dump("/cp1252-auto")
    check("non-UTF-8 HTML without meta falls back to windows-1252", code == 0 and out.decode("utf-8", "replace").strip() == "caf\u00e9 \u201cquoted\u201d", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/cp1252-meta")
    check("meta charset windows-1252 is honoured", code == 0 and out.decode("utf-8", "replace").strip() == "caf\u00e9 \u201cquoted\u201d", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/meta-late")
    check("meta charset beyond the first 1024 bytes still applies", code == 0 and out.decode("utf-8", "replace").strip() == "caf\u00e9 late", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/transport-wins")
    check("transport charset overrides a conflicting meta charset", code == 0 and out.decode("utf-8", "replace").strip() == "caf\u00e9 transport", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/utf8-bom")
    check("UTF-8 BOM overrides a conflicting meta charset", code == 0 and out.decode("utf-8", "replace").strip() == "caf\u00e9 bom", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/utf16le-bom")
    check("UTF-16LE BOM is decoded", code == 0 and out == b"wide le\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/utf16be-bom")
    check("UTF-16BE BOM is decoded", code == 0 and out == b"wide be\n", f"code={code} out={out[:80]!r}")

    # ---- entities, attributes and tricky text
    code, out, err, _ = dump("/entities")
    check("named, numeric and legacy entities decode; nbsp is kept as U+00A0", code == 0 and out.decode("utf-8", "replace").strip() == "& < > \" ' \u00a0x \u2026 \u2014", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/attrs-hidden")
    check("attributes stay hidden", code == 0 and out == b"visible\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/script-tricky")
    check("escaped script data ends at the real </script>", code == 0 and b"after script" in out and b"\nx\n" not in out, f"code={code} out={out[:120]!r}")
    code, out, err, _ = dump("/unterminated-comment")
    check("unterminated comment does not swallow earlier text", code == 0 and out == b"before\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/nul-crlf")
    check("NUL is ignored in body text and CRLF collapses like other whitespace in a paragraph", code == 0 and out == b"a b cd\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/whitespace")
    check("runs of whitespace collapse", code == 0 and out == b"spaced out\n", f"code={code} out={out[:80]!r}")

    # ---- hostile / malformed / large input
    code, out, err, _ = dump("/malformed")
    mt = out.decode("utf-8", "replace")
    check("malformed markup still dumps text", code == 0 and all(w in mt for w in ("one", "two", "orphan", "trailing")), f"code={code} out={mt[:160]!r}")
    try:
        out.decode("utf-8")
        valid_utf8 = True
    except UnicodeDecodeError:
        valid_utf8 = False
    check("malformed markup output is valid UTF-8 and newline-terminated", code == 0 and valid_utf8 and out.endswith(b"\n"), repr(out[:120]))
    code, out, err, _ = dump("/big-attr")
    check("a 100k attribute value does not hide the text", code == 0 and out == b"after big attr\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/deep")
    check("5000 nested elements still produce text", code == 0 and out == b"deep text\n", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/long-text")
    check("long text is dumped completely", code == 0 and len(out) >= 200000 and out.startswith(b"word word") and out.endswith(b"word\n"), f"code={code} len={len(out)}")

    # ---- SVG rendered as text-symbol art
    full60 = "\u2588" * 60
    code, out, err, _ = dump("/svg-doc")
    st = out.decode("utf-8", "replace")
    check("image/svg+xml dumps text art", code == 0 and err.strip() == "" and st != "", f"code={code} err={err.strip()!r}")
    check("full-viewBox SVG is 60x30 full blocks", st == (full60 + "\n") * 30, repr(st[:70]))
    check("SVG art uses only text symbols and newlines", set(st) <= {"\u2588", "\n"}, repr(set(st)))
    code, out, err, _ = dump("/svg-sniffed")
    check("SVG without a Content-Type is sniffed and rendered", code == 0 and out == (b"\xe2\x96\x88" * 60 + b"\n") * 15, f"code={code} len={len(out)}")
    code, out, err, _ = dump("/svg-circle")
    st = out.decode("utf-8", "replace")
    check("stroked SVG circle is drawn with braille cells", code == 0 and any(0x2800 <= ord(c) <= 0x28FF for c in st) and "\u2588" not in st and st.endswith("\n"), repr(st[:80]))
    code, out, err, _ = dump("/svg-empty")
    check("SVG with nothing to draw dumps nothing", code == 0 and out == b"", f"code={code} out={out[:80]!r}")
    code, out, err, _ = dump("/inline-svg")
    it = out.decode("utf-8", "replace")
    check("inline SVG in HTML is rendered as an art block between text", code == 0 and it.startswith("before\n\n") and "\n\nafter\n" in it and "\u2588" in it, repr(it[:80]))
    code, out, err, _ = dump("/inline-svg-hidden")
    check("display:none inline SVG is skipped", code == 0 and out == b"a\n\nb\n", f"code={code} out={out[:80]!r}")

    # ---- PNG decoded by btui's own decoder and dumped as braille art
    code, out, err, _ = dump("/png")
    check("image/png dumps braille art", code == 0 and err.strip() == "" and out == "\u281b\u281b\n".encode(), f"code={code} out={out!r} err={err.strip()!r}")
    code, out, err, _ = dump("/png-sniffed")
    check("PNG without a Content-Type is sniffed and dumped as braille", code == 0 and out == "\u2803\n".encode(), f"code={code} out={out!r}")
    code, out, err, _ = dump("/png-bad")
    check("broken PNG dumps nothing and reports the decode error on stderr", code == 0 and out == b"" and "image decode failed: unknown image format" in err, f"code={code} out={out!r} err={err.strip()!r}")

    # ---- GIF decoded by btui's own decoder and dumped as braille art
    code, out, err, _ = dump("/gif")
    check("image/gif dumps braille art", code == 0 and err.strip() == "" and out == "\u2803\u2803\n".encode(), f"code={code} out={out!r} err={err.strip()!r}")
    code, out, err, _ = dump("/gif-sniffed")
    check("GIF without a Content-Type is sniffed and dumped as braille", code == 0 and out == "\u2803\u2803\n".encode(), f"code={code} out={out!r}")
    code, out, err, _ = dump("/gif-bad")
    check("broken GIF dumps nothing and reports the decode error on stderr", code == 0 and out == b"" and "image decode failed: unknown image format" in err, f"code={code} out={out!r} err={err.strip()!r}")

    srv.shutdown()
    print(f"{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
