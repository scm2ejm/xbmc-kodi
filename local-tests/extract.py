"""Cuts the code under test out of the real Application.cpp and Application.h, so the tests never use a copy.
usage: extract.py <kodi source tree> <folder>"""
import pathlib, sys


def block(text, start):
    i = text.index(start)
    depth = 0
    for k in range(text.index("{", i), len(text)):
        depth += {"{": 1, "}": -1}.get(text[k], 0)
        if depth == 0:
            return text[i : k + 1]
    raise SystemExit(f"unbalanced braces after {start!r}")


tree, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
cpp = (tree / "xbmc/application/Application.cpp").read_text()
h = (tree / "xbmc/application/Application.h").read_text()
names = ("Render()", "LockFrameMoveGuard()", "UnlockFrameMoveGuard()", "FrameMove(bool processEvents, bool processGUI)")
(out / "Application.inc").write_text("\n\n".join(block(cpp, "void CApplication::" + n) for n in names) + "\n")
first = h.index("  CCriticalSection m_frameMoveGuard;")
(out / "Members.inc").write_text(h[first : h.index("  int m_ExitCode", first)])
