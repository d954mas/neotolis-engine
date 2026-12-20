"""Run a text UI scenario against a devapi host, as a user would drive its window.

    python -m tools.devapi.ui_script --script FILE --state METHOD [launch options] -- [host args]

One step per line; a line that starts with # is a comment; "quotes" keep spaces inside a word:

  click TEXT [N] [row R] [col C] [shift]
                           click the visible label whose text is TEXT, else that starts with TEXT and a space;
                           row R / col C keep the ones that overlap the row / column of the one label R / C;
                           more than one left fails, unless N picks the N-th (from 1) in tree order
  dbl TEXT [N] [row R] [col C]     a double-click on it
  hover TEXT [N] [row R] [col C]   move the mouse over it
  see TEXT [N] [row R] [col C]     exactly N (default 1) visible labels match, and the N-th holds still
  absent TEXT              no visible label is TEXT or starts with TEXT and a space
  key [alt+][ctrl+][shift+]NAME   press and release (NAME: a letter, left, right, up, down, enter, esc,
                           backspace, home, end, pgdn)
  type TEXT                type ASCII text
  expect KEY=VALUE ...     each KEY of the host's state command (METHOD) equals VALUE; KEY~TEXT: contains TEXT;
                           KEY!~TEXT: does not contain it

A label is found once some of it is visible (not wholly clipped by a scrolling list) and its bounds held still for a
frame (a list scrolls smoothly); a click lands in the middle of its visible part. Two click steps on one label are two clicks: the second waits out the double-click time, since
the host takes two clicks on one item within it as a double-click wherever the item moved. The first
failing step ends the run with FILE:LINE and exit 1; launch options are tools/devapi/launch.py's (the host gets the
arguments after --, and runs in its own directory: give it absolute paths).
"""
import argparse
import shlex
import sys
import time

from . import launch
from .client import DevApiClient

_KEYS = {"left": "ARROW_LEFT", "right": "ARROW_RIGHT", "up": "ARROW_UP", "down": "ARROW_DOWN", "enter": "ENTER", "esc": "ESCAPE",
         "backspace": "BACKSPACE", "home": "HOME", "end": "END", "pgdn": "PAGE_DOWN"}
_MODS = {"alt": "LALT", "ctrl": "LCTRL", "shift": "LSHIFT"}
_SETTLE = 120  # frames a label may take to show and stop moving
_DOUBLE_CLICK_S = 0.5  # the hosts' double-click time
_TEXT_CAP = 62  # ui.tree keeps 63 bytes of a label: a longer TEXT could match a cut label exactly


class _Runner:
    def __init__(self, client: DevApiClient, path: str, state: str) -> None:
        self.client = client
        self.path = path
        self.state = state
        self.line = 0
        self.last_click = (None, 0.0)  # (which label, when the host took it) of the last click step

    def fail(self, message: str) -> None:
        raise AssertionError(f"{self.path}:{self.line}: {message}")

    @staticmethod
    def match(nodes: list, text: str) -> list:
        """Labels that are TEXT; when none is, labels that start with TEXT and a space."""
        exact = [n for n in nodes if n["text"] == text]
        return exact or [n for n in nodes if n["text"].startswith(text + " ")]

    def visible(self) -> list:
        tree = self.client.ui_tree()
        if tree["truncated"]:  # a label below the cut would be absent and unclickable for no reason the scenario shows
            self.fail("ui.tree is cut at its depth limit")
        return [n for n in tree["nodes"] if n["visible"]]

    def pick(self, t: dict):
        """(the label's visible part, None) for this tree, or (None, why not, whether more than one matched)."""
        nodes = self.visible()
        scoped = nodes
        for axis, size, anchor in t["scope"]:
            anchors = self.match(nodes, anchor)
            if len(anchors) != 1:
                return None, f'{len(anchors)} labels "{anchor}" to align with, not one', len(anchors) > 1
            a = anchors[0]["bounds"]
            scoped = [n for n in scoped if n["bounds"][axis] < a[axis] + a[size] and a[axis] < n["bounds"][axis] + n["bounds"][size]]
        found = self.match(scoped, t["text"])
        if t["count"] and len(found) != (t["nth"] or 1):  # see: a count, and a list that still scrolls may change it
            return None, f'{len(found)} visible labels "{t["text"]}", not {t["nth"] or 1}', False
        if t["nth"] is None and len(found) > 1:
            return None, f'{len(found)} labels "{t["text"]}": pick one with N, row or col', True
        nth = t["nth"] or 1
        if len(found) < nth:
            return None, f'no visible label "{t["text"]}" (#{nth}): {len(found)} shown', False
        return found[nth - 1]["shown"], None, False

    def find(self, t: dict) -> dict:
        """The label's center once it shows and its bounds held still between two frames. Ambiguity that holds for
        two frames fails at once: waiting does not make a step name one label."""
        last, why, ambiguous = None, "", False
        for _ in range(_SETTLE):
            node, why_now, ambiguous_now = self.pick(t)
            if node is not None and node == last:
                return {"x": node["x"] + node["w"] / 2, "y": node["y"] + node["h"] / 2}
            if ambiguous_now and ambiguous and why_now == why:
                self.fail(why_now)
            last, why, ambiguous = node, why_now, ambiguous_now
            self.client.wait_frames(1)
        self.fail(why or f'label "{t["text"]}" still moves after {_SETTLE} frames')

    def move(self, at: dict) -> None:
        """The mouse to a point of ui.tree's space, with no button."""
        self.client.move(at["x"], at["y"])

    def aim(self, t: dict) -> dict:
        """Move the mouse onto the label, and its center once a frame later it is still there: a late resize of
        the window moves every label after it held still."""
        at = self.find(t)
        for _ in range(_SETTLE):
            self.move(at)
            self.client.wait_frames(1)
            again = self.find(t)
            if again == at:
                return at
            at = again
        self.fail(f'label "{t["text"]}" moves away from the mouse')

    def target(self, cmd: str, words: list, shift_ok: bool) -> dict:
        if not words:
            self.fail(f"{cmd} needs a text")
        self.text_fits(cmd, words[0])
        t = {"text": words[0], "nth": None, "shift": False, "scope": [], "count": cmd == "see"}
        rest = iter(words[1:])
        for word in rest:
            if shift_ok and word == "shift":
                t["shift"] = True
            elif word.isdigit() and int(word) >= 1:
                t["nth"] = int(word)
            elif word in ("row", "col"):
                anchor = next(rest, None)
                if anchor is None:
                    self.fail(f"{cmd} {t['text']}: {word} needs a text")
                t["scope"].append(("y", "h", anchor) if word == "row" else ("x", "w", anchor))
            else:
                self.fail(f"{cmd} {t['text']}: unexpected word {word}")
        return t

    def text_fits(self, cmd: str, text: str) -> None:
        if len(text.encode()) > _TEXT_CAP:
            self.fail(f"{cmd}: TEXT longer than {_TEXT_CAP} bytes; ui.tree cuts labels there")

    def click(self, t: dict, at: dict) -> None:
        """Clicks the label at `at`."""
        label = (t["text"], t["nth"], tuple(t["scope"]))
        last, when = self.last_click
        if last == label:  # a second click step on the label is a click, not the second half of a double-click
            time.sleep(max(0.0, when + _DOUBLE_CLICK_S + 0.05 - time.monotonic()))
        self.client.click(at["x"], at["y"])
        self.client.wait_frames(3)  # press, release, then a frame that shows what the click did
        self.last_click = (label, time.monotonic())  # once the host took it: the click lands a frame or two after the call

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
                self.fail(f"expect needs KEY=VALUE, KEY~TEXT or KEY!~TEXT, not {word}")
            negate = word[at] == "~" and word[at - 1:at] == "!"
            key, op, want = word[:at - 1 if negate else at], word[at - 1:at + 1] if negate else word[at], word[at + 1:]
            if key not in state:
                self.fail(f"unknown expect key {key}")
            actual = str(state[key])
            holds = want in actual if op == "~" else want not in actual if negate else actual == want
            if not holds:
                self.fail(f'expected {key}{op}{want}, got "{actual}"')

    def step(self, words: list) -> None:
        cmd, args = words[0], words[1:]
        if cmd == "expect":
            self.expect(args)
        elif cmd == "click":
            t = self.target(cmd, args, True)
            at = self.aim(t)
            if t["shift"]:  # held through the release, which is the click
                self.client.key("LSHIFT", down=True)
            self.click(t, at)
            if t["shift"]:
                self.client.key("LSHIFT", down=False)
                self.client.wait_frames(1)
        elif cmd == "dbl":
            t = self.target(cmd, args, False)
            at = self.aim(t)
            self.click(t, at)
            self.client.click(at["x"], at["y"])  # the host's clock judges the pair; the next expect shows what it made of it
            self.last_click = (None, 0.0)
            self.client.wait_frames(3)
        elif cmd == "hover":
            self.aim(self.target(cmd, args, False))
            self.client.wait_frames(1)  # the hovered item says its hint the frame after
        elif cmd == "see":
            self.find(self.target(cmd, args, False))
        elif cmd == "absent":
            if len(args) != 1:
                self.fail("absent needs one TEXT")
            self.text_fits(cmd, args[0])
            for _ in range(2):  # two frames: a list that still scrolls could hide it for one
                if self.match(self.visible(), args[0]):
                    self.fail(f'label "{args[0]}" is shown')
                self.client.wait_frames(1)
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
                try:
                    words = [] if text.lstrip().startswith("#") else shlex.split(text)
                except ValueError as exc:
                    self.fail(f"cannot split the line: {exc}")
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
