#!/usr/bin/env python3
"""Puts every Python script below one folder (the run folders with fits and
checks) under the budget of compute_run.py, also one that imports none of our
tools.

    python3 tools/compute_hook.py FOLDER      installs or updates the hook

The hook is one small file that Python loads at every start:
usercustomize.py in the user site folder of the python3 that runs this, and
sitecustomize.py in the library folder of each Python that uv installed
(~/.local/share/uv/python) — a virtual environment has no user site folder,
but it uses the library folder of the Python it was made from.

At the start of a script in a run folder (python -c, python -m and a script
from stdin: started in a run folder) the hook calls compute_run.guard(): the
first process pool waits for its share. Everywhere else it only compares two
paths and loads nothing of this repo. If it fails, the script goes on without
a limit; in a run folder one line on stderr says so.

Not covered: python -I, -s and -S, virtual environments of the system's python3
(python3 -m venv), a Python that uv installs later (install again), and scripts
that start processes without a pool. To take the hook away, delete the files
this command prints.
"""
import glob
import os
import site
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = "# unidaw compute hook"

HOOK = MARK + """, written by tools/compute_hook.py: do not edit, install again
def _hook(runs, tool):
    import os
    import sys
    script = getattr(sys, "argv", [""])[0]
    place = os.path.realpath(script if os.path.exists(script) else os.getcwd())
    if not place.startswith(os.path.realpath(runs) + os.sep):
        return
    try:
        from importlib.util import module_from_spec, spec_from_file_location
        # a name of its own: `import compute_run` in the script still finds the version next to it
        spec = spec_from_file_location("unidaw_compute_hook", tool)
        module = module_from_spec(spec)
        spec.loader.exec_module(module)
        module.guard()
    except (Exception, SystemExit) as e:
        print(f"unidaw compute hook: no limit for this script ({e!r})", file=sys.stderr)


try:
    _hook(%r, %r)
except Exception:   # never in the way of a script
    pass
del _hook
"""


def targets():
    yield os.path.join(site.getusersitepackages(), "usercustomize.py")
    libs = glob.glob(os.path.expanduser("~/.local/share/uv/python/cpython-*/lib/python3*/"))
    for lib in sorted({os.path.realpath(p) for p in libs}):   # uv has a link per minor version
        yield os.path.join(lib, "sitecustomize.py")


def main():
    if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
        raise SystemExit(__doc__)
    if os.path.isfile(os.path.join(REPO, ".git")):
        raise SystemExit("compute_hook: this is a worktree, the hook would lose its repo with it: run it in the main checkout")
    text = HOOK % (os.path.abspath(sys.argv[1]), os.path.join(REPO, "tools", "compute_run.py"))
    paths = list(targets())
    for path in paths:
        if os.path.exists(path):
            with open(path) as f:
                if not f.read().startswith(MARK):
                    raise SystemExit(f"compute_hook: {path} belongs to something else, nothing installed")
    for path in paths:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".new", "w") as f:
            f.write(text)
        os.replace(path + ".new", path)   # another Python may start right now
        print(path)


if __name__ == "__main__":
    main()
