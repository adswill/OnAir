# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
"""SO_RCVTIMEO / SO_SNDTIMEO take a DWORD of milliseconds on Windows, a timeval elsewhere.

A timeval handed to setsockopt on Windows is read as a DWORD: {5, 0} becomes 5 ms, {0, x} becomes 0 (no
timeout at all), so a socket either gives up at once or blocks forever. This check fails when a setsockopt
with one of these options passes a variable declared as a timeval in code that is also compiled on Windows
(not inside an `#ifndef _WIN32` block or the `#else` of an `#ifdef _WIN32`).

  python3 tools/lint/sock_timeo.py              check core/, app/, tests/
  python3 tools/lint/sock_timeo.py --self-test  check the checker
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SET = re.compile(r'setsockopt\([^;]*SO_(?:RCV|SND)TIMEO[^;]*&\s*(\w+)')
DECL = r'\btimeval\s+(?:\w+\s*(?:\{[^}]*\})?\s*,\s*)*'


def check_text(text):
    """Return the 1-based line numbers of timeval timeouts reachable on Windows."""
    lines = text.split('\n')
    onwin = []   # per line: compiled on Windows
    stack = []   # per open #if: True / False when it decides on _WIN32, None otherwise
    for line in lines:
        s = line.strip()
        if s.startswith('#if'):
            if re.match(r'#ifdef\s+_WIN32\b', s) or re.match(r'#if\s+defined\(_WIN32\)', s):
                stack.append(True)
            elif re.match(r'#ifndef\s+_WIN32\b', s) or re.match(r'#if\s+!\s*defined\(_WIN32\)', s):
                stack.append(False)
            else:
                stack.append(None)
        elif s.startswith('#el') and stack:
            if stack[-1] is not None:
                stack[-1] = not stack[-1]
        elif s.startswith('#endif') and stack:
            stack.pop()
        onwin.append(not any(v is False for v in stack))
    bad = []
    for i, line in enumerate(lines):
        m = SET.search(line)
        if not m or not onwin[i]:
            continue
        decl = re.compile(DECL + re.escape(m.group(1)) + r'\b')
        for j in range(i, max(-1, i - 15), -1):
            if decl.search(lines[j]):
                if onwin[j]:
                    bad.append(i + 1)
                break
    return bad


def self_test():
    good = '#ifdef _WIN32\nDWORD t = 100;\nsetsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof t);\n#else\ntimeval t{0, 100000};\nsetsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);\n#endif\n'
    bad = 'timeval to{5, 0};\nsetsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);\n'
    bad2 = '#ifdef __APPLE__\n#endif\ntimeval to{0, 300000}; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof to);\n'
    split = '#ifdef _WIN32\nDWORD to = 5000;\n#else\ntimeval to{5, 0};\n#endif\nsetsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);\n'
    ok = check_text(good) == [] and check_text(bad) == [2] and check_text(bad2) == [3] and check_text(split) == []
    print('sock_timeo self-test', 'ok' if ok else 'FAILED')
    return 0 if ok else 1


def main():
    if '--self-test' in sys.argv:
        return self_test()
    fails = 0
    for d in ('core', 'app', 'tests'):
        for p in sorted((ROOT / d).rglob('*')):
            if p.suffix not in ('.cpp', '.h', '.hpp', '.cc') or not p.is_file():
                continue
            for n in check_text(p.read_text(encoding='utf-8', errors='replace')):
                print(f'{p.relative_to(ROOT)}:{n}: timeval timeout also compiled on Windows (use a DWORD of milliseconds under _WIN32)')
                fails += 1
    if fails:
        return 1
    print('socket timeouts: ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
