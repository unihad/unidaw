#!/usr/bin/env python3
"""Exit 0 if all ports of a suite with base port P are free, otherwise 1.

A suite (tests/run.sh, both groups) uses TCP P to P + 3, P + 7, P + 9
(resources_relocated_flow in group A or B), P + 20, P + 22 and UDP P + 1000 to P + 1003 (OSC tests). tests/run.sh uses this to find
a free base port, so that two suites (worktrees, pre-push hook) do not
use the same instance — 2026-11-09.

Usage: python3 tests/ports_free.py P
"""
import socket
import sys


def free(port, kind):
    s = socket.socket(socket.AF_INET, kind)
    # TIME_WAIT of an earlier run does not count as in use (dawd also binds
    # with SO_REUSEADDR), a listening socket does
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        s.bind(("127.0.0.1", port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def ports(p):
    """TCP and UDP ports of a suite with base port P (also read by
    workflow_video_flow: the recording chain stays outside them)."""
    return [p, p + 1, p + 2, p + 3, p + 7, p + 9, p + 20, p + 22], [p + 1000, p + 1001, p + 1002, p + 1003]


def main():
    tcp, udp = ports(int(sys.argv[1]))
    ok = all(free(x, socket.SOCK_STREAM) for x in tcp) and all(free(x, socket.SOCK_DGRAM) for x in udp)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
