#!/usr/bin/env python3
"""Which tests of tests/run_tests.py a change affects.

    tools/affected_tests.py FILE...            tests for these changed files
    tools/affected_tests.py --base origin/main tests for the change of the branch
                                               (merge base of the ref .. HEAD)
    tools/affected_tests.py --staged           tests for the staged change (index
                                               against HEAD; the pre-commit hook);
                                               with a commit: index against it
    tools/affected_tests.py --work origin/main tests for the working tree against the
                                               merge base of the ref, uncommitted and
                                               untracked files too (all of them;
                                               tests/run.sh chooses with tools/hooks/push_tests.py)
    tools/affected_tests.py --since COMMIT     like --work, against exactly this commit
                                               (tools/hooks/merge_tests.py)
    tools/affected_tests.py --direct ...       only the tests that belong directly to the
                                               change (the pre-commit hook, see below)
    tools/affected_tests.py --explain ...      per file: rule and tests
    tools/affected_tests.py --check            every file and every test mapped
    tools/affected_tests.py --tests a,b        these tests with what they need (the
                                               base tests, the chain before them)
    tools/affected_tests.py --groups a,b       2 if tests/run.sh runs this selection
                                               in two groups, else 1

Prints one line for UNIDAW_TESTS: the test names in suite order, or nothing
(no test). The rules are in tests/test_map.txt (glob -> targets, first match
wins). `full` for a file means: any test could be affected, nobody can say
which — a central file, a file no rule matches, or one whose rule reaches no
test without saying `none`. Such a file selects no tests (a note on stderr
names it), the other files of the change still select theirs; the full suite
of the nightly run covers it
(docs/decisions/2026-12-24-full-suite-only-at-night.md).
Most targets are derived, so a new test or op needs no new line:

- `code` (dawd/source): the ops whose handler the file defines, and the ops
  whose handlers use code of the file (calls, types, services of the
  context; not through the core files on `full`/`lines` lines) -> the tests
  that name one of these ops. With --base only the definitions around the
  changed lines count (comments, blank lines and #include do not). An op that more than
  WIDE tests name (state, addClip, render …) is preparation or reading in most
  of them: of its tests count only the ones about it (Suite.about), and with
  --base the ones that name a string of the changed lines (a field of the
  reply, a parameter).
- `lines` (the registry: OpRegistry.cpp, Ops.h, Undo.cpp): with --base the
  ops the changed lines name; a line of other logic means `full`.
- `plugin` (first target of a line): if the change only registers built-in
  audio effects — added lines of the kinds in REGISTERS, of a plugin with a
  `register<Name>Plugin (*engine)` in Dawd.cpp —, the tests of
  dawd/source/<Name>.cpp and PLUGIN_LIST_TESTS. The same for a new file in
  dawd/plugin-profiles that is the measured profile or the note of such a
  plugin (builtin-<type>.json, notes/builtin-<type>.md): unidaw reads both
  only by the type of the plugin at hand. Any other changed line, a changed or
  deleted profile, or a list of files without --base: the other targets of the
  line count.
- `mentions`: the tests that name the file (file name; the name without
  extension in quotes if it is not a plain word — test projects, guides;
  a Python module by import).
- `ui`: every test that drives the Flow UI in headless Chromium (the same
  rule as `ui` in UNIDAW_TESTS).
- `touched`: the tests whose lines the change of tests/run_tests.py touches
  (only with --base; with a list of files: `full`).
- `guide`: the walk through this one guide in the browser,
  `guides_all_flow:<guide>`; for a deleted guide the whole test.
- `like:<file>`: the tests of another file; `names:<word>`: the tests that
  name the word; a test name: that test.

`<test>:<part>` in a selection means only this part of the test
(tests/run_tests.py, only guides_all_flow has parts); the whole test covers
all its parts.

With --direct (a commit; the push adds random ones of the rest) every way from a
changed file to tests counts only if it reaches at most DIRECT tests — a wide
way says little about each of them:

- a test name in the map, `guide`, `plugin`: as above
- `code`, `lines`: the ops the change reaches; if these are more than DIRECT,
  only the ops whose handler has a changed line. Of each op the tests with the
  op in their name, and all that name it if they are few
- `code`, `lines`, `ui`: each string of the changed lines -> the tests of the
  whole selection that name it, if they are few
- `mentions`, `names:`, `like:`: their tests, if they are few
- `touched`: the tests whose own lines changed, not those of a changed helper

The ML tests and the walk through all guides only count if they changed themselves.

(docs/decisions/2026-12-27-small-commit-selection-before-pull-request.md)

A test's text is its function, the helper functions it calls (transitively)
and the tests/*.js files it names. To the selected tests come the base tests
(health, treeSeed_fields) and, for a test in CHAIN_TESTS (tests/run_tests.py:
needs the state of the tests before it), every test of group A before it.
(docs/decisions/2026-12-14-tests-mapped-to-source-files.md,
docs/decisions/2026-12-24-smaller-selection-for-wide-ops.md,
docs/decisions/2026-12-27-new-plugin-selects-its-own-tests.md)
"""
import ast
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUITE = "tests/run_tests.py"
MAP = "tests/test_map.txt"
SOURCE = "dawd/source/"
BASE_TESTS = ["health", "treeSeed_fields"]
KEYWORDS = {"full", "none", "code", "lines", "plugin", "mentions", "ui", "touched", "guide"}
# From this many tests on, tests/run.sh runs a selection in the two groups of the
# full suite (docs/decisions/2026-12-24-large-selection-in-two-groups.md)
SPLIT_MIN = 30
# the test that walks every guide in the browser; guides_all_flow:<guide> only this one
GUIDES_TEST = "guides_all_flow"
# tests that check the whole list of plugins (no doubles, core set, search) or
# read the files of all of them (profile, note, device view, names in the
# public state): a new built-in plugin changes what they see
PLUGIN_LIST_TESTS = ["plugin_action", "core_set_flow", "global_search_flow", "component_search_flow",
                     "plugin_info_flow", "profile_same_name_flow", "catalog_paths_flow", "builtin_views_flow",
                     "export_public_flow"]
# the lines that register the built-in effect <Name>, per file (whole line)
REGISTERS = {
    "dawd/CMakeLists.txt": r"source/(?P<name>\w+)\.cpp",
    "dawd/source/Dawd.cpp": r'#include "(?P<name>\w+)\.h"|register(?P<name2>\w+)Plugin \(\*engine\);',
    "dawd/source/ops/Processing.cpp":
        r'#include "\.\./(?P<name>\w+)\.h"|\{ "[^"]+",\s*(?P<name2>\w+)Plugin::xmlTypeName,\s*"audioFx" \},',
    # one entry; its name is the one listPlugins shows
    "dawd/plugin-profiles/coreset.json":
        r'"name": "(?P<shown>[^"]+)",|"format": "builtin",|"(?:category|purpose)": "[^"]*",?|\{|\},?',
    # CONTEXTS: settings that make a parameter of this plugin audible
    "tools/profile_plugin.py": r'"(?P<shown>[^"]+)": (?:_MOTION|\[\{.*\}\]?),|\{.*\}\]?,',
}
# the measured profile and the note of a built-in plugin (not the catalogs
# *-presets.json, *-sounds.json); <type> = its xmlTypeName in lower case
PROFILES = "dawd/plugin-profiles/**"
PROFILE = re.compile(r"dawd/plugin-profiles/(?:notes/builtin-(\w+)\.md|builtin-(\w+)\.json)")

# an op that more tests than this name is preparation or reading in most of them
# (docs/decisions/2026-12-24-smaller-selection-for-wide-ops.md)
WIDE = 20
DIRECT = 5  # --direct: a way from a file to more tests than this does not count
ABOUT = 8   # tests of a wide op that count: the first ones by calls and by share


STAGED = ":staged:"  # (+ commit) the base of --staged: the index against HEAD or it
WORK = ":work:"      # + commit, the base of --work: the working tree against it; + "commit tree": this tree
UNTRACKED = []       # with --work: files git does not track yet
FROM_INDEX = set()   # with --staged: files whose working copy differs from the index


def read(rel):
    if rel in FROM_INDEX:   # the staged content, not the working copy
        return subprocess.run(["git", "-C", ROOT, "show", f":{rel}"], capture_output=True,
                              check=True).stdout.decode("utf-8", errors="replace")
    with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as f:
        return f.read()


def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], capture_output=True, text=True, check=True).stdout


def since(base):
    """The diff arguments of the change: the staged one, the working tree
    or since the merge base of `base`."""
    if base.startswith(WORK):
        return base[len(WORK):].split()
    if base.startswith(STAGED):
        return ["--cached", base[len(STAGED):] or "HEAD"]
    return [f"{base}...HEAD"]


def changed_lines(base, path):
    """The removed and added lines ("-…", "+…") of the change since the
    merge base of `base`."""
    diff = git("diff", "-U0", *since(base), "--", path)
    return [l for l in diff.splitlines() if l[:1] in "+-" and not l.startswith(("+++", "---"))]


def added(base, path):
    """Is the file new since the merge base of `base`?"""
    return path in UNTRACKED or bool(git("diff", "--name-only", "--diff-filter=A", *since(base), "--", path).strip())


def test_of(name):
    """The test of an entry of a selection: guides_all_flow:gravel -> guides_all_flow"""
    return name.split(":", 1)[0]


def changed_strings(base, path):
    """The words in quotes in the changed lines, comments left out: fields,
    parameters, names of ops."""
    return {w for l in changed_lines(base, path) if not l[1:].strip().startswith("//")
            for w in re.findall(r'"(\w+)"', l)}


def changed_words(base, path):
    """The words in quotes and the ids (#name) in the changed lines of the Flow UI."""
    return {w for l in changed_lines(base, path) if not l[1:].strip().startswith("//")
            for w in re.findall(r"""["'`#]([\w-]{4,})""", l)}


def few(tests):
    """The tests of one way with --direct: none if they are more than DIRECT."""
    return tests if len(tests) <= DIRECT else set()


def changed_numbers(base, path):
    """Line numbers (from 1, in the new file) the change since the merge
    base touches; a removal counts at the lines around it."""
    out = set()
    for m in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", git("diff", "-U0", *since(base), "--", path), re.M):
        start, count = int(m.group(1)), int(m.group(2) or 1)
        out |= set(range(start, start + count)) if count else {start, start + 1}
    return out


# ---- the suite ---------------------------------------------------------------

class Suite:
    def __init__(self):
        src = read(SUITE)
        lines = src.splitlines()
        tree = ast.parse(src)
        funcs, self.names, self.ui, nodes = {}, [], set(), {}
        self.lists = {}
        for node in tree.body:
            if isinstance(node, ast.FunctionDef):
                name = None
                for d in node.decorator_list:
                    if (isinstance(d, ast.Call) and isinstance(d.func, ast.Name) and d.func.id == "t"
                            and d.args and isinstance(d.args[0], ast.Constant)):
                        name = d.args[0].value
                if name:
                    self.names.append(name)
                    nodes[name] = node
                else:
                    funcs[node.name] = node
            elif isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
                if node.targets[0].id in ("GROUP_B", "ML_TESTS", "MIDI_TESTS", "CHAIN_TESTS"):
                    self.lists[node.targets[0].id] = tuple(ast.literal_eval(node.value))

        def text(node):
            start = min([node.lineno] + [d.lineno for d in node.decorator_list])
            return "\n".join(lines[start - 1:node.end_lineno])

        uses = {}   # helper -> what it calls: many tests share a helper, walk it once

        def called(node):
            # names of helper functions it uses — not a local of the same name
            own, used = set(), set()
            for n in ast.walk(node):
                if isinstance(n, ast.Name):
                    if isinstance(n.ctx, ast.Store):
                        own.add(n.id)
                    if n.id in funcs:
                        used.add(n.id)
                elif isinstance(n, ast.arguments):
                    own |= {a.arg for a in n.args + n.kwonlyargs + n.posonlyargs}
                elif isinstance(n, ast.FunctionDef) and n is not node:
                    own.add(n.name)
            return used - own

        js = {f for f in os.listdir(os.path.join(ROOT, "tests")) if f.endswith(".js")}
        self.text, self.helpers, self.own = {}, {}, {}
        for name, node in nodes.items():
            own = text(node)
            if "require.resolve('playwright')" in own:   # = ui_tests() in run_tests.py
                self.ui.add(name)
            seen, todo = set(), list(called(node))
            while todo:
                f = todo.pop()
                if f not in seen:
                    seen.add(f)
                    if f not in uses:
                        uses[f] = called(funcs[f])
                    todo += uses[f] - seen
            self.helpers[name] = seen
            parts = [own] + [text(funcs[f]) for f in sorted(seen)]
            parts += [read("tests/" + f) for f in sorted(js) if any(f in p for p in parts)]
            self.text[name] = "\n".join(parts)
            # what the test itself does, without its helpers
            self.own[name] = "\n".join([own] + [read("tests/" + f) for f in sorted(js) if f in own])
        # the top level of the file: (first line, last line, kind, name)
        self.top = []
        for node in tree.body:
            first = min([node.lineno] + [d.lineno for d in getattr(node, "decorator_list", [])])
            name = next((n for n, x in nodes.items() if x is node), None)
            if name:
                self.top.append((first, node.end_lineno, "test", name))
            elif isinstance(node, ast.FunctionDef):
                self.top.append((first, node.end_lineno, "helper", node.name))
            elif isinstance(node, (ast.Assign, ast.AnnAssign)):
                targets = node.targets if isinstance(node, ast.Assign) else [node.target]
                self.top.append((first, node.end_lineno, "value", ",".join(t.id for t in targets if isinstance(t, ast.Name))))
            else:
                self.top.append((first, node.end_lineno, "other", ""))
        # index: word (file names with . and -) -> tests, quoted word -> tests
        self.words, self.quoted = {}, {}
        for n, text in self.text.items():
            for w in set(re.findall(r"[\w.-]+", text)):
                self.words.setdefault(w, set()).add(n)
            for w in set(re.findall(r"""['"/]([\w.-]+)['"]""", text)):
                self.quoted.setdefault(w, set()).add(n)

    def naming(self, word):
        """Tests whose text has the word (a file name: also inside a path)."""
        return self.words.get(word, set())

    def quoting(self, word):
        """Tests whose text has the word in quotes (an op, a test project)."""
        return self.quoted.get(word, set())

    def titled(self, op):
        """Tests that name the op and have it in their own name."""
        snake = re.sub(r"(?<!^)([A-Z])", r"_\1", op).lower()
        return {t for t in self.quoting(op) if re.search(rf"(?:^|_)(?:{op}|{snake})(?:_|$)", t)}

    def about(self, op, words=()):
        """Tests that check the op. Of a wide one (more than WIDE tests name it)
        only the tests with the op in their name, the ABOUT ones that call it
        most often, the ABOUT ones with the largest share of it in their quoted
        words, and those that name one of `words` (strings of the changed lines),
        unless that word is a wide one as well."""
        tests = self.quoting(op)
        if len(tests) <= WIDE:
            return tests
        out = self.titled(op)
        calls, share = {}, {}
        for t in tests:
            quoted = re.findall(r"""['"/]([\w.-]+)['"]""", self.own[t])
            if op in quoted:   # (else only a helper calls it)
                calls[t] = quoted.count(op)
                share[t] = calls[t] / len(quoted)
        for rank in (calls, share):
            out |= set(sorted(rank, key=lambda t: (-rank[t], self.names.index(t)))[:ABOUT])
        for w in words:
            naming = self.naming(w) & tests
            if len(naming) <= WIDE:
                out |= naming
        return out

    def touched(self, base, direct=False):
        """Tests the change of SUITE since the merge base touches: a test
        itself, a helper function -> the tests that call it, a value (a dict
        or list at the top) -> the tests that name it; "full" for a helper no
        test calls (run, main) or other code at the top (imports). direct: only
        the tests themselves."""
        out = set()
        for n in changed_numbers(base, SUITE):
            for first, last, kind, name in self.top:
                if first <= n <= last:
                    if kind == "test":
                        out.add(name)
                    elif direct:
                        continue
                    elif kind == "helper":
                        users = {t for t, seen in self.helpers.items() if name in seen}
                        if not users:
                            return "full"
                        out |= users
                    elif kind == "value":
                        # GROUP_B, CHAIN_TESTS …: run() reads them, no test
                        out |= set().union(*[self.naming(v) for v in name.split(",") if v])
                    else:
                        return "full"
        return out


# ---- the code of the daemon --------------------------------------------------

# A definition at the top of namespace dawd (indent 4) or one level deeper
# (anonymous namespace, method in a class): the signature, then "{" alone on
# a line with the same indent, the body up to "}" with that indent.
DEF = re.compile(r"^( {4}| {8})(?!return\b|else\b|if\b|for\b|while\b|switch\b|case\b|catch\b|namespace\b)"
                 r"[\w:<>,&*~][\w:<>,&*~ ]*?(?<![\w:])((?:\w+::)*~?\w+)\s*\(")
TYPE = re.compile(r"^( {4}| {8})(?:struct|class)\s+(\w+)\b[^;]*$")
EXTERNAL = re.compile(r"\b(?:std|juce|te|tracktion|tracktion_engine|Ort|RubberBand)::[\w:]*")   # not our code
NOT_NAMES = {"if", "for", "while", "switch", "return", "sizeof", "operator", "main"}
COMMON = 0.15   # an op more than this share of the tests names (state, treeSeed, treeOpen …)


def no_templates(line):
    while True:
        out = re.sub(r"<[^<>]*>", "", line)
        if out == line:
            return line
        line = out


def chunks(src):
    """Definitions in a C++ file: dicts with name, owner (class of a method),
    local (not visible in other files), type, lines, body."""
    lines = src.splitlines()
    out = []
    anon = []   # line ranges of anonymous namespaces at indent 4
    for i, line in enumerate(lines):
        if line.rstrip() == "    namespace" and i + 1 < len(lines) and lines[i + 1].rstrip() == "    {":
            end = next((k for k in range(i + 2, len(lines)) if lines[k].rstrip() == "    }"), len(lines))
            anon.append((i, end))
    for i, line in enumerate(lines):
        flat = no_templates(line)
        m = DEF.match(flat) or TYPE.match(flat)
        if not m or line.rstrip().endswith(";"):
            continue
        indent = m.group(1)
        j = None
        for k in range(i, min(i + 8, len(lines))):
            if lines[k].rstrip() == indent + "{":
                j = k
                break
            if k > i and lines[k].rstrip().endswith(";"):
                break
        if j is None:
            continue
        end = next((k for k in range(j + 1, len(lines)) if lines[k].rstrip() in (indent + "}", indent + "};")), None)
        if end is None:
            continue
        parts = m.group(2).split("::")
        out.append({"name": parts[-1], "owner": parts[-2] if len(parts) > 1 else None,
                    "type": m.re is TYPE, "indent": len(indent), "lines": (i, end),
                    "static": " static " in " " + line,
                    "anon": any(lo < i < hi for lo, hi in anon),
                    "body": "\n".join(lines[i:end + 1])})
    # a definition at indent 8 inside a class at indent 4 is its method
    for c in out:
        if c["indent"] == 8 and not c["owner"]:
            cls = [t for t in out if t["type"] and t["indent"] == 4 and t["lines"][0] < c["lines"][0] < t["lines"][1]]
            if cls:
                c["owner"] = cls[0]["name"]
        c["local"] = c["anon"] or c["static"] or (c["indent"] == 8 and not c["owner"])
    return out


class Code:
    """The definitions in dawd/source, who uses whom, which op runs where."""

    def __init__(self, files, full, suite):
        self.files = [f for f in files if f.startswith(SOURCE) and f.endswith((".cpp", ".h"))
                      and os.path.exists(os.path.join(ROOT, f))]
        self.full = full
        self.nodes = []        # (file, name, chunk)
        # (file, name) -> nodes; name -> nodes visible everywhere (named: also
        # the ones other code reaches only with a namespace: separation::separate)
        # methods: camelCase method name -> nodes (a call a.name () means the
        # one method of that name, if there is only one)
        local, shared, named, methods = {}, {}, {}, {}
        for f in self.files:
            for c in chunks(read(f)):
                if len(c["name"]) <= 3 or c["name"] in NOT_NAMES:
                    continue
                body = re.sub(r"//[^\n]*", "", c["body"])
                body = re.sub(EXTERNAL, " ", body)
                # what it uses: calls name (…) and types — not members (a.reset (), p->close ())
                c["calls"] = set(re.findall(r"(?<![\w.>])(\w+)\s*\(", body)) - {c["name"]}
                c["words"] = set(re.findall(r"(?<![\w.>])\w+", body)) - {c["name"]}
                c["qualified"] = set(re.findall(r"\w::(\w+)\s*\(", body))   # separation::separate ()
                # services that live in the context: ctx.library.addRoot () (other
                # member calls are too often JUCE: buffer.addEvent ())
                c["members"] = set(re.findall(r"\bctx(?:(?:\.|->)\w+)*(?:\.|->)(\w+)\s*\(", body))
                k = len(self.nodes)
                self.nodes.append((f, c["name"], c))
                local.setdefault((f, c["name"]), []).append(k)
                # visible in other files: not local, no method, and a name of its
                # own — camelCase or a type (track, render, measure are words
                # other code uses for its own variables)
                if not c["local"] and not c["owner"]:
                    if re.search(r".[A-Z]|^[A-Z]", c["name"]):
                        shared.setdefault(c["name"], []).append(k)
                    named.setdefault(c["name"], []).append(k)
                if c["owner"] and re.search(r".[A-Z]", c["name"]):
                    methods.setdefault(c["name"], []).append(k)
        types = {n: ks for n, ks in shared.items() if all(self.nodes[k][2]["type"] for k in ks)}
        self.by_file = {}
        for k, (f, _, _) in enumerate(self.nodes):
            self.by_file.setdefault(f, []).append(k)
        # who uses whom: a name defined in the same file means that one,
        # else the one shared definition elsewhere (several = a common name)
        self.callers = {k: set() for k in range(len(self.nodes))}
        for i, (f, _, c) in enumerate(self.nodes):
            for w in c["calls"] | (c["words"] & types.keys()):
                targets = local.get((f, w)) or (shared[w] if len(shared.get(w, ())) == 1 else [])
                for k in targets:
                    self.callers[k].add(i)
            for w in c["qualified"]:
                for k in named[w] if len(named.get(w, ())) == 1 else []:
                    self.callers[k].add(i)
            for w in c["members"]:
                for k in methods[w] if len(methods.get(w, ())) == 1 else []:
                    self.callers[k].add(i)
        # a method counts for its class: whoever uses the class uses it
        for k, (f, _, c) in enumerate(self.nodes):
            owner = c["owner"]
            if owner:
                for t in local.get((f, owner)) or types.get(owner, [])[:1]:
                    if t != k:
                        self.callers[k].add(t)
        handler_ops = {}
        reg = read(SOURCE + "OpRegistry.cpp")
        for op, handler in re.findall(r'\{\s*"(\w+)",\s*"\w+",\s*(?:(?:true|false),\s*)+(\w+)\s*\}', reg):
            handler_ops.setdefault(handler, set()).add(op)
        self.handler_ops = handler_ops
        self.all_ops = {op for ops in handler_ops.values() for op in ops}
        self.named = named
        limit = COMMON * len(suite.names)
        self.common = {op for ops in handler_ops.values() for op in ops if len(suite.quoting(op)) > limit}
        # a header that only declares: its functions are defined elsewhere
        self.declared = {}
        for f in self.files:
            if f.endswith(".h"):
                names = {m.group(2).split("::")[-1] for line in read(f).splitlines() if (m := DEF.match(no_templates(line)))}
                self.declared[f] = {k for n in names for k in named.get(n, [])}

    def affected_ops(self, path, lines=None):
        """Ops whose handler is in the file, or uses code of the file
        (through code outside the `full` files); an op most tests run
        (state, treeSeed …) counts only from its own file — every selected
        test runs it anyway. lines: the changed line numbers (from 1) —
        then only the definitions around them count, as long as every
        changed line lies in one."""
        start = set(self.by_file.get(path, [])) | self.declared.get(path, set())
        if lines:
            text = read(path).splitlines()
            # a comment or a blank line changes no behaviour, an #include
            # only together with the lines that use it
            lines = [n for n in lines if n <= len(text) and text[n - 1].strip()
                     and not text[n - 1].strip().startswith(("//", "/*", "*", "#include"))]
            inner = set()
            for n in lines:
                around = [k for k in self.by_file.get(path, [])
                          if self.nodes[k][2]["lines"][0] < n <= self.nodes[k][2]["lines"][1] + 1]
                if not around:
                    break
                inner.add(min(around, key=lambda k: self.nodes[k][2]["lines"][1] - self.nodes[k][2]["lines"][0]))
            else:
                start = inner
            if not self.affected_ops(path) & self.spread(start, lambda k: True):
                # code no op reaches (it runs at the start): the ops that use
                # the file directly, not everything behind them; none: the file
                start = set(self.by_file.get(path, [])) | self.declared.get(path, set())
                users = start | {c for k in start for c in self.callers[k]}
                direct = {op for k in users for op in self.handler_ops.get(self.nodes[k][1], ())}
                if direct:
                    return direct & self.affected_ops(path)
        return self.spread({k for k in start if self.nodes[k][0] == path or self.nodes[k][0] not in self.full},
                           lambda k: self.nodes[k][0] == path)

    def spread(self, start, own):
        ops, seen, todo = set(), set(start), list(start)
        while todo:
            i = todo.pop()
            ops |= {op for op in self.handler_ops.get(self.nodes[i][1], ()) if own(i) or op not in self.common}
            for k in self.callers[i] - seen:
                if self.nodes[k][0] not in self.full:
                    seen.add(k)
                    todo.append(k)
        return ops

    def changed_handlers(self, path, lines=None):
        """Ops whose handler in the file has one of the changed lines (from 1);
        without lines: every op of the file."""
        return {op for k in self.by_file.get(path, []) for op in self.handler_ops.get(self.nodes[k][1], ())
                if lines is None or any(self.nodes[k][2]["lines"][0] < n <= self.nodes[k][2]["lines"][1] + 1 for n in lines)}

    def ops_of_lines(self, lines):
        """Ops that changed lines of a registry file (OpRegistry.cpp, Ops.h,
        Undo.cpp) name: an op in quotes, a handler, or a function whose ops
        then count. None if a line names none of these (then it is logic of
        the core). Of a line changed in place only the words that changed
        count (a list of ops that gained one)."""
        plus = [l for l in lines if l[0] == "+"]
        minus = [l for l in lines if l[0] == "-"]

        def words(ls):
            return {w for l in ls for w in re.findall(r"\w+", l[1:])}
        changed = words(plus) ^ words(minus)
        ops, start = set(), set()
        for l in lines:
            text = l[1:].strip()
            if text.startswith("//") or not re.search(r"\w", text):
                continue
            known = set()
            for w in set(re.findall(r'"(\w+)"', text)) & self.all_ops:
                known.add(("op", w))
            for w in set(re.findall(r"\w+", re.sub(r"//.*", "", text))):
                known |= {("op", op) for op in self.handler_ops.get(w, ())}
                if w in self.named and w not in self.handler_ops:
                    known |= {("code", k) for k in self.named[w] if self.nodes[k][0] not in self.full}
            if not known:
                return None
            for kind, x in known:
                if kind == "op" and (x in changed or len(known) == 1):
                    ops.add(x)
                elif kind == "code" and self.nodes[x][1] in changed:
                    start.add(x)
        return ops | self.spread(start, lambda k: False)


# ---- rules -------------------------------------------------------------------

def glob_rx(glob):
    rx = ""
    i = 0
    while i < len(glob):
        if glob.startswith("**/", i):
            rx += "(?:.*/)?"
            i += 3
        elif glob.startswith("**", i):
            rx += ".*"
            i += 2
        elif glob[i] == "*":
            rx += "[^/]*"
            i += 1
        elif glob[i] == "?":
            rx += "[^/]"
            i += 1
        else:
            rx += re.escape(glob[i])
            i += 1
    return re.compile(rx + "$")


def load_rules():
    rules = []
    for no, line in enumerate(read(MAP).splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if line:
            glob, *targets = line.split()
            rules.append((no, glob, glob_rx(glob), targets))
    return rules


class Mapper:
    def __init__(self, direct=False):
        self.direct = direct
        self.suite = Suite()
        self.rules = load_rules()
        self.rule_of = {}   # path -> its rule
        self.files = git("ls-files", "-z").split("\0")[:-1] + UNTRACKED
        # the core: code analysis does not go through these files
        full = {f for f in self.files if (r := self.rule(f)) and {"full", "lines"} & set(r[3])}
        self.code = Code(self.files, full, self.suite)

    def rule(self, path):
        if path not in self.rule_of:
            self.rule_of[path] = next((r for r in self.rules if r[2].match(path)), None)
        return self.rule_of[path]

    def registered(self, path, base):
        """The built-in effects the change of the file registers, if it does
        nothing else, or the built-in plugin a new profile or note belongs
        to; an empty set otherwise."""
        known = set(re.findall(r"^\s*register(\w+)Plugin \(\*engine\);", read(SOURCE + "Dawd.cpp"), re.M))
        if path not in REGISTERS:
            m = PROFILE.fullmatch(path)
            if not m or not added(base, path):
                return set()
            return {n for n in known if f"{SOURCE}{n}.cpp" in self.code.files
                    and (t := re.search(rf'\b{n}Plugin::xmlTypeName = "(\w+)"', read(f"{SOURCE}{n}.cpp")))
                    and t.group(1).lower() == (m.group(1) or m.group(2))}
        line_rx = re.compile(REGISTERS[path])
        shown = dict(re.findall(r'\{ "([^"]+)",\s*(\w+)Plugin::xmlTypeName,\s*"audioFx" \}',
                                read(SOURCE + "ops/Processing.cpp")))
        names = set()
        for line in changed_lines(base, path):
            text = line[1:].strip()
            if not text:
                continue
            m = line_rx.fullmatch(text)
            if line[0] != "+" or not m:
                return set()
            found = m.groupdict()
            name = found.get("name") or found.get("name2")
            if found.get("shown"):
                name = shown.get(found["shown"], "")
            if name is not None:
                if name not in known:
                    return set()
                names.add(name)
        return names

    def of_ops(self, ops, words, path, base):
        """The tests of the ops a change reaches."""
        whole = set().union(*[self.suite.about(op, words) for op in ops])
        if not self.direct:
            return whole
        if len(ops) > DIRECT:
            ops &= self.code.changed_handlers(path, changed_numbers(base, path) if base else None)
        return whole & set().union(*[self.suite.titled(op) | few(self.suite.quoting(op)) for op in ops],
                                   *[few(self.suite.naming(w)) for w in words])

    def resolve(self, path, base=None):
        """(tests or "full", reason) for one changed file."""
        r = self.rule(path)
        if not r:
            return "full", "no rule in " + MAP
        no, glob, _, targets = r
        why = f"{MAP}:{no} {glob} -> {' '.join(targets)}"
        if "plugin" in targets and base:
            names = sorted(self.registered(path, base))
            if names:
                tests = set(PLUGIN_LIST_TESTS)
                for name in names:
                    own, own_why = self.resolve(f"{SOURCE}{name}.cpp", base)
                    if own == "full":
                        return "full", own_why
                    tests |= own
                return tests, why + (f" (only registers {', '.join(names)})" if path in REGISTERS else f" (new, of {names[0]})")
        targets = [t for t in targets if t != "plugin"]
        if "full" in targets:
            return "full", why
        tests = set()
        for t in targets:
            if t == "code":
                if path not in self.code.files:
                    return "full", why + " (file not there)"
                lines = changed_numbers(base, path) if base else None
                words = changed_strings(base, path) if base else ()
                tests |= self.of_ops(self.code.affected_ops(path, lines), words, path, base)
            elif t == "mentions":
                name = os.path.basename(path)
                found = set(self.suite.naming(name))
                # the name without extension: test projects, guides ("automation-record"),
                # modules (import build_mcpb) — not a plain word like "new" or "mix"
                stem = os.path.splitext(name)[0]
                if re.search(r"[-_]", stem) or len(stem) >= 8:
                    found |= self.suite.quoting(stem)
                    if name.endswith(".py"):
                        found |= self.suite.naming(stem)
                tests |= few(found) if self.direct else found
            elif t.startswith("like:"):
                like, _ = self.resolve(t[5:], base)
                if like == "full":
                    return "full", why
                tests |= few(like) if self.direct else like
            elif t.startswith("names:"):
                found = self.suite.naming(t[6:])
                tests |= few(found) if self.direct else found
            elif t == "guide":
                there = path in self.files and os.path.exists(os.path.join(ROOT, path))
                stem = os.path.splitext(os.path.basename(path))[0]
                tests.add(f"{GUIDES_TEST}:{stem}" if there else GUIDES_TEST)
            elif t == "ui":
                if not self.direct:
                    tests |= self.suite.ui
                elif base:
                    tests |= set().union(*[few(self.suite.ui & self.suite.naming(w)) for w in changed_words(base, path)])
            elif t == "lines":
                if base is None:
                    return "full", why + " (changed lines only with --base)"
                ops = self.code.ops_of_lines(changed_lines(base, path))
                if ops is None:
                    return "full", why + " (a changed line is core logic)"
                if not ops:   # comments only
                    return set(), why
                tests |= self.of_ops(ops, changed_strings(base, path), path, base)
            elif t == "touched":
                if base is None:
                    return "full", why + " (touched lines only with --base)"
                touched = self.suite.touched(base, self.direct)
                if touched == "full":
                    return "full", why + " (code of the suite itself)"
                tests |= touched
            elif t != "none":
                tests.add(t)
        if not tests and not self.direct and not {"none", "touched"} & set(targets):
            return "full", why + " (reaches no test)"
        return tests, why

    def select(self, paths, base=None):
        """UNIDAW_TESTS value for the changed files."""
        chosen = self.affected(paths, base)
        return ",".join(self.expand(chosen)) if chosen else ""

    def affected(self, paths, base=None):
        """The tests the changed files affect, without what these need before
        them. A `full` file selects no tests: which ones it affects is not
        known, the nightly run has them all."""
        chosen = set()
        for p in paths:
            tests, why = self.resolve(p, base)
            if tests == "full":
                print(f"affected_tests: no tests for {p}, only the nightly full run covers it ({why})", file=sys.stderr)
            else:
                chosen |= tests
        if self.direct:   # slow: only if they changed themselves
            own = self.suite.touched(base, True) if base and SUITE in paths else set()
            chosen -= {GUIDES_TEST, *self.suite.lists.get("ML_TESTS", ())} - (own if own != "full" else set())
        return chosen

    def expand(self, chosen):
        """The tests in suite order, with the base tests and, for a test in
        CHAIN_TESTS, every test of group A before it."""
        chosen = set(chosen) | set(BASE_TESTS)
        names = self.suite.names
        tests = {test_of(c) for c in chosen}
        group_b = set(self.suite.lists.get("GROUP_B", ()))
        for c in self.suite.lists.get("CHAIN_TESTS", ()):
            if c in tests:
                chosen |= {n for n in names[:names.index(c)] if n not in group_b}
        return self.ordered(chosen)

    def ordered(self, chosen):
        """In suite order; the parts of a test only without the whole one."""
        parts = {}
        for c in sorted(chosen):
            parts.setdefault(test_of(c), []).append(c)
        return [c for n in self.suite.names for c in ([n] if n in chosen else parts.get(n, []))]

    def groups(self, selection):
        """How many groups (tests/run.sh) the UNIDAW_TESTS value runs in: 2 if
        it has SPLIT_MIN tests or more and some of them in each group."""
        lists, chosen = self.suite.lists, {test_of(n) for n in selection}
        if "ml" in chosen:   # like run() in tests/run_tests.py
            chosen |= set(lists.get("ML_TESTS", ()))
        if "ui" in chosen:
            chosen |= self.suite.ui
        chosen &= set(self.suite.names)
        in_b = len(chosen & set(lists.get("GROUP_B", ())))
        return 2 if len(chosen) >= SPLIT_MIN and 0 < in_b < len(chosen) else 1

    def check(self):
        """Problems: files without a rule or with an empty result, tests no
        file reaches, unknown names."""
        problems = []
        known = set(self.suite.names)
        matched = {r[0] for f in self.files if (r := self.rule(f))}
        for no, glob, _, targets in self.rules:
            bad = [t for t in targets if t not in KEYWORDS and t not in known
                   and not (t.startswith("like:") and t[5:] in self.files) and not t.startswith("names:")]
            if bad:
                problems.append(f"{MAP}:{no}: unknown tests {bad}")
            if "plugin" in targets and (glob not in {*REGISTERS, PROFILES} or len(targets) < 2):
                problems.append(f"{MAP}:{no}: plugin needs a file of REGISTERS or PROFILES and a target for other changes")
            # (a `none` line may match nothing: the public state lacks the internal folders)
            if targets != ["none"] and no not in matched:
                problems.append(f"{MAP}:{no}: {glob} matches no file")
        for lst, names in [*self.suite.lists.items(), ("PLUGIN_LIST_TESTS", PLUGIN_LIST_TESTS)]:
            if set(names) - known:
                problems.append(f"{lst}: unknown tests {sorted(set(names) - known)}")
        # a `full` file reaches every test; count only the mapped files
        reached = set()
        for f in self.files:
            r = self.rule(f)
            tests, why = self.resolve(f, base="HEAD")
            if r is None:
                problems.append(f"{f}: no rule in {MAP} (add one, `full` for central files)")
            elif tests == "full":   # tests named on a `full` line: only that line reaches them
                reached |= {t for t in r[3] if t in known}
                if why.endswith("(reaches no test)"):
                    problems.append(f"{f}: {why} (name tests or add `none`)")
            elif f != SUITE:
                reached |= {test_of(t) for t in tests}
        for n in self.suite.names:
            if n not in reached and n not in BASE_TESTS:
                problems.append(f"test {n}: no file reaches it (add it to a line in {MAP})")
        return problems


def main(argv):
    explain = "--explain" in argv
    direct = "--direct" in argv
    argv = [a for a in argv if a not in ("--explain", "--direct")]
    if argv[:1] == ["--staged"]:   # read the staged state, also where the working copy differs
        FROM_INDEX.update(git("diff", "--name-only", "-z").split("\0")[:-1])
    if argv[:1] in (["--work"], ["--since"]):
        UNTRACKED[:] = git("ls-files", "--others", "--exclude-standard", "-z").split("\0")[:-1]
    if argv[:1] == ["--groups"]:
        names = [n for n in ",".join(argv[1:]).split(",") if n]
        # a short list needs no look at the suite (that takes seconds)
        print(1 if len(names) < SPLIT_MIN and "ui" not in names else Mapper().groups(names))
        return 0
    m = Mapper(direct)
    if argv[:1] == ["--tests"]:   # e.g. the red tests of the nightly run, for a second run
        names = [n for n in ",".join(argv[1:]).split(",") if n]
        unknown = [n for n in names if test_of(n) not in m.suite.names]
        if unknown or not names:
            print(f"unknown tests: {unknown}" if unknown else "no tests named", file=sys.stderr)
            return 1
        print(",".join(m.expand(names)))
        return 0
    if argv[:1] == ["--check"]:
        problems = m.check()
        for p in problems:
            print(p)
        print(f"{len(m.files)} files, {len(m.suite.names)} tests: "
              + ("ok" if not problems else f"{len(problems)} problems"))
        return 1 if problems else 0
    base = None
    if argv[:1] == ["--base"]:
        base, argv = argv[1], argv[2:]
        argv += git("diff", "--name-only", "-z", f"{base}...HEAD").split("\0")[:-1]
    elif argv[:1] in (["--work"], ["--since"]):
        base = argv[1] if argv[0] == "--since" else git("merge-base", argv[1], "HEAD").strip()
        argv = argv[2:] + git("diff", "--name-only", "-z", base).split("\0")[:-1] + UNTRACKED
        base = WORK + base
    elif argv[:1] == ["--staged"]:
        base = STAGED + "".join(argv[1:2])
        argv = git("diff", *since(base), "--name-only", "-z").split("\0")[:-1]
    if explain:
        for p in argv:
            tests, why = m.resolve(p, base)
            shown = "full" if tests == "full" else ",".join(m.ordered(tests)) or "-"
            print(f"{p}: {why}\n    {shown}")
    print(m.select(argv, base))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
