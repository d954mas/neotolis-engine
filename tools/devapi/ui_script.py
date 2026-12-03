"""Run a text UI scenario against a devapi host, as a user would drive its window.

    python -m tools.devapi.ui_script --script FILE --state METHOD [launch options] -- [host args]

One step per line; a line that starts with # is a comment; "quotes" keep spaces inside a word:

  click TEXT [N] [shift]   click the N-th (from 1) visible label whose text is TEXT or starts with TEXT and a space
  dbl TEXT [N]             a double-click on it
  hover TEXT [N]           move the mouse over it
  absent TEXT              no visible label starts with TEXT
  key [alt+][ctrl+][shift+]NAME   press and release (NAME: a letter, left, right, up, down, enter, esc,
                           backspace, home, end, pgup, pgdn, tab)
  type TEXT                type ASCII text
  expect KEY=VALUE ...     each KEY of the host's state command (METHOD) equals VALUE; KEY~TEXT: contains TEXT

A label is found once it is visible (not clipped by a scrolling list) and its bounds held still for a frame (a list
scrolls smoothly). The first failing step ends the run with FILE:LINE and exit 1; launch options are
tools/devapi/launch.py's (the host gets the arguments after --).
"""
import argparse
import shlex
import sys

from . import launch
from .client import DevApiClient

_KEYS = {"left": "ARROW_LEFT", "right": "ARROW_RIGHT", "up": "ARROW_UP", "down": "ARROW_DOWN", "enter": "ENTER", "esc": "ESCAPE",
         "backspace": "BACKSPACE", "home": "HOME", "end": "END", "pgup": "PAGE_UP", "pgdn": "PAGE_DOWN", "tab": "TAB"}
_MODS = {"alt": "LALT", "ctrl": "LCTRL", "shift": "LSHIFT"}
_SETTLE = 120  # frames a label may take to show and stop moving


class _Runner:
    def __init__(self, client: DevApiClient, path: str, state: str) -> None:
        self.client = client
        self.path = path
        self.state = state
        self.line = 0

    def fail(self, message: str) -> None:
        raise AssertionError(f"{self.path}:{self.line}: {message}")

    def hits(self, target: str) -> list:
        nodes = self.client.ui_tree()["nodes"]
        return [n for n in nodes if n["visible"] and (n["text"] == target or n["text"].startswith(target + " "))]

    def find(self, target: str, nth: int) -> dict:
        """The label's center once it shows and its bounds held still between two frames."""
        last = None
        for _ in range(_SETTLE):
            found = self.hits(target)
            node = found[nth - 1]["bounds"] if len(found) >= nth else None
            if node is not None and node == last:
                return {"x": node["x"] + node["w"] / 2, "y": node["y"] + node["h"] / 2}
            last = node
            self.client.wait_frames(1)
        if last is None:
            self.fail(f'no visible label "{target}" (#{nth}): {len(found)} shown')
        self.fail(f'label "{target}" (#{nth}) still moves after {_SETTLE} frames')

    def target(self, cmd: str, words: list, shift_ok: bool):
        if not words:
            self.fail(f"{cmd} needs a text")
        text, nth, shift = words[0], 1, False
        for word in words[1:]:
            if shift_ok and word == "shift":
                shift = True
            elif word.isdigit() and int(word) >= 1:
                nth = int(word)
            else:
                self.fail(f"{cmd} {text}: unexpected word {word}")
        return text, nth, shift

    def click(self, at: dict) -> None:
        self.client.ui_click(at)
        self.client.wait_frames(3)  # press, release, then a frame that shows what the click did

    def key(self, words: list) -> None:
        if len(words) != 1:
            self.fail("key needs one [alt+][ctrl+][shift+]NAME")
        *mods, name = words[0].split("+")
        if any(m not in _MODS for m in mods):
            self.fail(f"unknown modifier in {words[0]}")
        key = _KEYS.get(name, name.upper() if len(name) == 1 and name.isalpha() else None)
        if key is None:
            self.fail(f"unknown key {name}")
        for m in mods:
            self.client.key(_MODS[m], down=True)
        self.client.key(key, hold=1)
        self.client.wait_frames(2)
        for m in reversed(mods):
            self.client.key(_MODS[m], down=False)
        self.client.wait_frames(2)

    def expect(self, words: list) -> None:
        state = self.client.result(self.state)
        for word in words:
            at = min((i for i in (word.find("="), word.find("~")) if i >= 0), default=-1)
            if at < 0:
                self.fail(f"expect needs KEY=VALUE or KEY~TEXT, not {word}")
            key, op, want = word[:at], word[at], word[at + 1:]
            if key not in state:
                self.fail(f"unknown expect key {key}")
            actual = str(state[key])
            if (want not in actual) if op == "~" else (actual != want):
                self.fail(f'expected {key}{op}{want}, got "{actual}"')

    def step(self, words: list) -> None:
        cmd, args = words[0], words[1:]
        if cmd == "expect":
            self.expect(args)
        elif cmd == "click":
            text, nth, shift = self.target(cmd, args, True)
            at = self.find(text, nth)
            if shift:  # held through the release, which is the click
                self.client.key("LSHIFT", down=True)
            self.click(at)
            if shift:
                self.client.key("LSHIFT", down=False)
                self.client.wait_frames(1)
        elif cmd == "dbl":
            text, nth, _ = self.target(cmd, args, False)
            at = self.find(text, nth)
            self.client.ui_click(at)
            self.client.wait_frames(2)
            self.click(at)
        elif cmd == "hover":
            text, nth, _ = self.target(cmd, args, False)
            self.client.result("input.move", self.find(text, nth))
            self.client.wait_frames(2)  # the hovered item says its hint the frame after
        elif cmd == "absent":
            text, _, _ = self.target(cmd, args, False)
            if self.hits(text):
                self.fail(f'label "{text}" is shown')
        elif cmd == "key":
            self.key(args)
        elif cmd == "type":
            if len(args) != 1 or not args[0].isascii():
                self.fail("type needs one ASCII TEXT (quote it to keep spaces)")
            self.client.text(args[0])
            self.client.wait_frames(2)
        else:
            self.fail(f"unknown step {cmd}")

    def run(self) -> None:
        self.client.set_player_enabled(False)  # a real mouse over the window would move the bot's pointer
        self.client.wait_frames(3)  # the first frames load the font and lay the window out
        with open(self.path, encoding="utf-8") as f:
            for self.line, text in enumerate(f, 1):
                words = [] if text.lstrip().startswith("#") else shlex.split(text)
                if words:
                    self.step(words)
        print(f"{self.path}: {self.line} lines passed")


def main() -> int:
    argv = sys.argv[1:]
    cut = argv.index("--") if "--" in argv else len(argv)
    ap = argparse.ArgumentParser(add_help=False)
    ap.add_argument("--script", required=True)
    ap.add_argument("--state", required=True, help="the host's devapi command that returns its state for expect")
    own, rest = ap.parse_known_args(argv[:cut])
    sys.argv = [sys.argv[0], *rest, *argv[cut:]]
    return launch.main(lambda client, out_dir: _Runner(client, own.script, own.state).run())


if __name__ == "__main__":
    sys.exit(main())
