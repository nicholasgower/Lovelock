"""Text catalogs of Lovelock's own pages (docs/LOCALIZATION.md).

    py -3.14 tools/host_text_catalog.py             check
    py -3.14 tools/host_text_catalog.py --update    take over new and changed texts
    py -3.14 tools/host_text_catalog.py --strict    a missing translation is an error
    py -3.14 tools/host_text_catalog.py --pseudo F  write a longer, accented test catalog
    py -3.14 tools/host_text_catalog.py --selftest

The English text stays in the C sources, in host_text("key", "English") calls and
a few tables.  This tool collects it, so nothing has to be registered.  After
adding or changing text, run it with --update: each src/recomp/host/lang/*.txt gets
the new keys with an empty translation, which the game shows in English.  Without
that the check only warns, so nobody has to know another language.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LANG = ROOT / "src" / "recomp" / "host" / "lang"
KEY = re.compile(r"[a-z][a-z0-9_]*(\.[a-z0-9_-]+)+\Z")
TOKEN = re.compile(
    r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"|\'(?:[^\'\\\n]|\\.)*\'|\w+|\s+|.', re.S)
ESC = {"n": 10, "t": 9, "r": 13, "0": 0, "a": 7, "b": 8, "f": 12, "v": 11}
# What a translation must keep: printf conversions in this order, and {names}.
# As in host_text.c: a space is a flag too.
PRINTF = re.compile(r"%[ \-+#0-9.*hlzjt]*[diouxXeEfgGcspn%]")
BRACES = re.compile(r"\{\w+\}")


class TextError(Exception):
    pass


def literal(tok: str) -> bytes:
    """The bytes of one C string literal."""
    out, s, i = bytearray(), tok[1:-1], 0
    while i < len(s):
        if s[i] != "\\":
            out += s[i].encode("utf-8")
            i += 1
        elif s[i + 1] == "x":
            m = re.match(r"[0-9A-Fa-f]+", s[i + 2:])
            out.append(int(m[0], 16) & 255)
            i += 2 + len(m[0])
        else:
            c = s[i + 1]
            out += bytes([ESC[c]]) if c in ESC else c.encode("utf-8")
            i += 2
    return bytes(out)


def tokens(source: str) -> list[tuple[str, str, int]]:
    """(kind, value, line) with comments gone and neighboring literals joined."""
    out: list[tuple[str, str, int]] = []
    line, raw = 1, []
    for t in TOKEN.findall(source):
        if not t.isspace() and not t.startswith(("//", "/*")):
            raw.append((t, line))
        line += t.count("\n")
    i = 0
    while i < len(raw):
        t, at = raw[i]
        if t[0] == '"':
            data = b""
            while i < len(raw) and raw[i][0][0] == '"':
                data += literal(raw[i][0])
                i += 1
            out.append(("str", data.decode("utf-8", "replace"), at))
        else:
            out.append(("tok", t, at))
            i += 1
    return out


class Texts:
    def __init__(self) -> None:
        self.english: dict[str, str] = {}
        self.where: dict[str, str] = {}
        self.errors: list[str] = []

    def add(self, key: str, english: str, where: str) -> None:
        if not english:
            return                      # nothing to translate
        if not KEY.match(key):
            self.errors.append(f"{where}: bad text key {key!r}")
        elif self.english.setdefault(key, english) != english:
            self.errors.append(f"{where}: {key} has another English text at {self.where[key]}")
        self.where.setdefault(key, where)


def scan_calls(t: Texts, path: str, source: str) -> None:
    """host_text("key", "English"), HOST_TEXT(...) and other neighbors of that form."""
    tk = tokens(source)
    macros = {"host_text": ""}
    for m in re.finditer(r'#define (\w+)\(key, english\) host_text\("([a-z.]*)" key, english\)',
                         source):
        macros[m[1]] = m[2]
    for i, (kind, value, line) in enumerate(tk):
        where = f"{path}:{line}"
        if kind == "tok" and value in macros and i + 2 < len(tk) and tk[i + 1][1] == "(":
            a = tk[i + 2]
            if a[0] != "str":
                continue
            if tk[i + 3][1] == "," and tk[i + 4][0] == "str" and tk[i + 5][1] == ")":
                t.add(macros[value] + a[1], tk[i + 4][1], where)
            elif tk[i - 1][1] != "define" and tk[i + 3][1] != "key":
                t.errors.append(f"{where}: {value}() wants two string literals")
        elif kind == "str" and KEY.match(value) and i + 2 < len(tk) and \
                tk[i + 1][1] == "," and tk[i + 2][0] == "str" and \
                (" " in tk[i + 2][1] or tk[i + 2][1][:1].isupper()) and \
                tk[i - 1][1] in "{,":
            t.add(value, tk[i + 2][1], where)       # a table with key and text


def table(source: str, start: str) -> list[list[tuple[str, str, int]]]:
    """The { } rows of the C table whose definition begins with start."""
    at = source.find(start)
    if at < 0:
        raise TextError(f"table not found: {start}")
    base = source.count("\n", 0, at)
    rows, row, depth = [], [], 0
    seen = False
    for tok in tokens(source[source.index("=", at):]):
        if tok[1] == "{" and tok[0] == "tok":
            depth += 1
            seen = True
            if depth == 2:
                row = []
                continue
        elif tok[1] == "}" and tok[0] == "tok":
            depth -= 1
            if depth == 1:
                rows.append(row)
            if seen and depth == 0:
                return rows
        if depth >= 2:
            row.append((tok[0], tok[1], base + tok[2]))
    raise TextError(f"table does not end: {start}")


def fields(row: list[tuple[str, str, int]], names: dict[str, str]) -> list:
    """Column values: strings, also by the name of a #define, or None."""
    out, now, depth = [], [], 0
    for tok in [*row, ("tok", ",", 0)]:
        depth += (tok[1] in "({[") - (tok[1] in ")}]") if tok[0] == "tok" else 0
        if tok[0] == "tok" and tok[1] == "," and depth == 0:
            one = now[0] if len(now) == 1 else ("", "", 0)
            out.append(one[1] if one[0] == "str" else names.get(one[1]))
            now = []
        else:
            now.append(tok)
    return out


def scan_tables(t: Texts, read) -> None:
    """Tables whose keys are put together at run time."""
    names = {m[0]: m[1] for p in ("src/main.c", "src/recomp/host/host_actions.h")
             for m in re.findall(r'^#define (\w+)\s+"([^"]*)"', read(p), re.M)}

    def columns(path: str, start: str, key: str, cols: dict[int, str]) -> None:
        for row in table(read(path), start):
            f = fields(row, names)
            for col, suffix in cols.items():
                if len(f) > col and f[0] and f[col]:
                    t.add(key + f[0] + suffix, f[col], f"{path}:{row[0][2]}")

    settings = "src/recomp/host/host_settings.c"
    for row in table(read(settings), "g_settings[HOST_UI_SET_COUNT]"):
        row = [x for x in row if not x[1].endswith("_HELP") and x[1] != "("]
        named = {row[i + 1][1]: row[i + 3][1] for i in range(len(row) - 3)
                 if row[i][1] == "." and row[i + 2][1] == "=" and row[i + 3][0] == "str"}
        where = f"{settings}:{row[0][2]}"
        t.add("settings." + named["key"], named["label"], where)
        if not named.get("help"):
            t.errors.append(f"{where}: cannot read the help of {named['key']}")
        t.add("settings." + named["key"] + ".help", named.get("help", ""), where)
    columns(settings, "g_tabs[HOST_TAB_COUNT]", "settings.tab.", {1: ""})
    columns("src/recomp/host_ui.c", "g_actions[]", "settings.", {1: "", 2: ".note", 3: ".help"})
    columns("src/recomp/host/page_hub.c", "HubEntry g_entries[]", "hub.", {1: "", 2: ".help"})
    columns("src/recomp/host/reference_entries.c", "HostReferenceEntry g_entries[]",
            "reference.", {2: ".title", 3: ".body"})
    columns("src/main.c", "HostActionDef g_ui_actions[]", "action.", {1: ""})


def english_texts() -> Texts:
    t = Texts()
    files = sorted(p for p in (ROOT / "src").rglob("*.[cm]")
                   if "gen" not in p.parts and "setup" not in p.parts)
    for p in files:
        scan_calls(t, p.relative_to(ROOT).as_posix(), p.read_text(encoding="utf-8"))
    scan_tables(t, lambda name: (ROOT / name).read_text(encoding="utf-8"))
    for p in files:
        hidden_keys(t, p.relative_to(ROOT).as_posix(), p.read_text(encoding="utf-8"))
    return t


# These run, wholly or partly, on threads of their own; host_text() is not for them.
OTHER_THREADS = {"speech_worker.c", "speech_engine.c", "audio.c", "crash_report.c"}


def hidden_keys(t: Texts, path: str, source: str) -> None:
    """Keys that reach host_text() through a helper, where no scan sees the text."""
    areas = {k.split(".")[0] for k in t.english}
    if path.rsplit("/", 1)[-1] in OTHER_THREADS and \
            any(kind == "tok" and value == "host_text" for kind, value, _ in tokens(source)):
        t.errors.append(f"{path}: host_text() is for the main thread only")
    tk = tokens(source)
    for i, (kind, value, line) in enumerate(tk):
        if [x[1] for x in tk[i + 1:i + 3]] == [",", ""]:
            continue        # a text that is empty on purpose
        if kind == "str" and KEY.match(value) and value.split(".")[0] in areas and \
                value not in t.english and not value.endswith((".h", ".txt", ".ini")):
            t.errors.append(f"{path}:{line}: \"{value}\" is not in the catalog; call "
                            "host_text() with the key and the text there")


# ---- catalogs --------------------------------------------------------------

ENTRY = re.compile(r'T\("((?:[^"\\]|\\.)*)", "((?:[^"\\]|\\.)*)"\)\Z')
ENGLISH = "// English: "
CHANGED = "// The English text has changed.  Check the translation and delete this line."


def quote(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


class Catalog:
    def __init__(self, text: str, name: str) -> None:
        self.name, self.head = name, []
        self.text: dict[str, str] = {}
        self.english: dict[str, str] = {}
        self.changed: set[str] = set()
        self.errors: list[str] = []
        english, changed, body = "", False, False
        for n, line in enumerate(text.splitlines(), 1):
            if line.startswith(ENGLISH):
                english, body = literal(line[len(ENGLISH):]).decode("utf-8"), True
            elif line == CHANGED:
                changed = body = True
            elif line.startswith("T("):
                m = ENTRY.match(line)
                if not m:
                    self.errors.append(f"{name}:{n}: not T(\"key\", \"text\")")
                    continue
                key, body = m[1], True
                if key in self.text:
                    self.errors.append(f"{name}:{n}: {key} is there twice")
                self.text[key] = literal(f'"{m[2]}"').decode("utf-8")
                self.english[key] = english
                if changed:
                    self.changed.add(key)
                english, changed = "", False
            elif line.startswith("//") or not line.strip():
                if not body:
                    self.head.append(line)
            else:
                self.errors.append(f"{name}:{n}: neither a comment nor T(...)")

    def update(self, english: dict[str, str]) -> None:
        for key, text in english.items():
            old = self.english.get(key)
            if self.text.setdefault(key, "") and old != text:
                self.changed.add(key)
            self.english[key] = text
        for key in set(self.text) - set(english):
            del self.text[key]

    def write(self) -> str:
        out = ["\n".join(self.head).rstrip(), ""]
        for key in sorted(self.text):
            if key in self.changed:
                out.append(CHANGED)
            out += [ENGLISH + quote(self.english[key]),
                    f"T({quote(key)}, {quote(self.text[key])})"]
        return "\n".join(out) + "\n"


def compatible(english: str, text: str) -> bool:
    """Like host_text_compatible() in C."""
    a, b = PRINTF.findall(english), PRINTF.findall(text)
    real = [x for x in a if " " not in x]
    plain = "%" in english and not real         # "150% or more" cannot be a format
    if a != b and not (plain and not b):
        return False
    if "%" in PRINTF.sub("", text) and not plain:
        return False
    a, b = BRACES.findall(english), BRACES.findall(text)
    return set(a) == set(b) and len(a) == len(b)


def drawable(c: str) -> bool:
    """Whether the bitmap font has a glyph for it, or for Latin-1 its base letter."""
    if c in "\n\u2026" or " " <= c <= "\xff":
        return True
    try:
        return bool(c.encode("cp437"))
    except UnicodeEncodeError:
        return False


def check(c: Catalog, english: dict[str, str]) -> tuple[list[str], list[str]]:
    """Mistakes, and translations that are missing."""
    bad, missing = list(c.errors), []
    for key, text in english.items():
        got = c.text.get(key, "")
        if not got:
            missing.append(f"{c.name}: {key} is not translated")
            continue
        if key in c.changed or c.english[key] != text:
            missing.append(f"{c.name}: the English text of {key} has changed")
        if not compatible(text, got):
            bad.append(f"{c.name}: {key} has other placeholders than the English text")
        if (text[:1] == " ") != (got[:1] == " ") or (text[-1:] == " ") != (got[-1:] == " "):
            bad.append(f"{c.name}: {key} needs the same spaces at its ends")
        lost = sorted({x for x in got if not drawable(x)})
        if lost:
            bad.append(f"{c.name}: {key} has characters without a glyph: {' '.join(lost)}")
    missing += [f"{c.name}: {key} is no longer used" for key in sorted(set(c.text) - set(english))]
    return bad, missing


def pseudo(text: str) -> str:
    """Accents, and longer in words of ordinary length: short texts by a third, long
    ones by a seventh, as with real translations."""
    marks = list(re.finditer(f"{PRINTF.pattern}|{BRACES.pattern}", text))
    out, at = "", 0
    table = str.maketrans("aeiouAEOUnc", "\u00e1\u00e9\u00ed\u00f3\u00fa\u00c4\u00c9\u00d6\u00dc\u00f1\u00e7")
    for m in marks:
        out += text[at:m.start()].translate(table) + m[0]
        at = m.end()
    out += text[at:].translate(table)
    tail = out[len(out.rstrip()):]
    n = len(text.strip())
    more = (n + 2) // 3 if n < 30 else 10 if n < 70 else n // 7
    pad = "".join("~" if (i + 1) % 8 else " " for i in range(more)).rstrip()
    return out.rstrip() + pad + tail


def write_pseudo(path: Path) -> None:
    c = Catalog("// Test catalog", "pseudo")
    c.update(english_texts().english)
    c.text = {k: pseudo(v) for k, v in c.english.items()}
    path.write_text(c.write(), encoding="utf-8", newline="\n")


def selftest() -> int:
    t = Texts()
    scan_calls(t, "a.c", """
#define T(key, english) host_text("x." key, english)
/* host_text("no.comment", "no") */
a = host_text("a.one", "One "
              "two \\"q\\" \\xC2\\xB0" "C");
b = T("two", "Two"), host_text(key, english);
s[] = { { "t.key", "Text" }, { "file.c", "not a text" == 1 } };
""")
    assert t.english == {"a.one": 'One two "q" \u00b0C', "x.two": "Two", "t.key": "Text",
                         "file.c": "not a text"}, t.english
    assert not t.errors, t.errors
    scan_calls(t, "b.c", 'host_text("a.one", "Other"); host_text("a.two", buf);')
    assert len(t.errors) == 2, t.errors
    hidden_keys(t, "c.c", 'say("a.one"); say("a.hidden", "x"); f("a.h"); g("a.none", "");')
    assert len(t.errors) == 3 and "a.hidden" in t.errors[2], t.errors
    hidden_keys(t, "x/speech_worker.c", 'f(host_text("a.one", "One two"));')
    assert "main thread" in t.errors[-1], t.errors
    rows = table('x T g[] = { { "a", F(1, 2), "b" }, { N, 0, "c" } };', "T g[]")
    assert [fields(r, {"N": "n"}) for r in rows] == [["a", None, "b"], ["n", None, "c"]]

    c = Catalog('// Name\n\n// English: "A %d"\nT("k.a", "B %d")\nT("k.old", "x")\n', "xx")
    assert c.head == ["// Name", ""] and c.text["k.a"] == "B %d" and not c.errors
    english = {"k.a": "A %d", "k.b": "New\n"}
    assert check(c, english)[0] == [] and len(check(c, english)[1]) == 2
    c.update(english)
    again = Catalog(c.write(), "xx")
    assert again.text == {"k.a": "B %d", "k.b": ""} and again.write() == c.write()
    again.update({"k.a": "C %d", "k.b": "New\n"})
    assert CHANGED in again.write() and Catalog(again.write(), "xx").changed == {"k.a"}
    for text in ("B %s", "B", "B %d ", "B %d \u4e2d"):
        c.text["k.a"] = text
        assert len(check(c, english)[0]) == 1, text
    assert len(Catalog('T("a.b", "x"\nT("a.b", "x")\nT("a.b", "y")\noops\n', "xx").errors) == 3
    assert compatible("50%% of {a} %d", "{a}: 50%% von %d") and not compatible("{a}", "{b}")
    assert compatible("150% or more", "ab 150%") and not compatible("All", "100 % der")
    assert not compatible("%s", "%s 100 % der") and not compatible("All", "Alle %")
    p = pseudo("Save %d of {all}...")
    assert compatible("Save %d of {all}...", p) and len(p) > 24 and "\u00e1" in p
    print("host_text_catalog selftest: OK")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--pseudo", metavar="FILE")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")
    if a.selftest:
        return selftest()
    t = english_texts()
    bad, missing = list(t.errors), []
    if len(t.english) < 600:
        bad.append(f"only {len(t.english)} texts found; is a table missing?")
    if a.pseudo:
        write_pseudo(Path(a.pseudo))
        return 0
    for path in sorted(LANG.glob("*.txt")):
        c = Catalog(path.read_text(encoding="utf-8"), path.name)
        if a.update and not c.errors:
            c.update(t.english)
            new = c.write()
            if new != path.read_text(encoding="utf-8"):
                path.write_text(new, encoding="utf-8", newline="\n")
                print(f"updated {path.relative_to(ROOT).as_posix()}")
        b, m = check(c, t.english)
        bad += b
        missing += m
        print(f"{path.name}: {len(t.english) - sum('not translated' in x for x in m)} "
              f"of {len(t.english)} texts translated")
    for line in bad:
        print("error:", line)
    for line in missing[:20]:
        print("missing:", line)
    if len(missing) > 20:
        print(f"missing: ... and {len(missing) - 20} more")
    if missing and not a.update:
        print("To take over new and changed texts, run tools/host_text_catalog.py --update.")
    failed = bool(bad or (a.strict and missing))
    print("host_text_catalog:", "FAILED" if failed else "OK")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
