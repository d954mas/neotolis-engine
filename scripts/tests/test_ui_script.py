import os
import tempfile
import unittest
from unittest import mock

from tools.devapi.ui_script import _Runner


class FakeClient:
    """A host with labels stacked 20 units apart and a fixed state: what the runner reads, and the clicks it sends."""

    def __init__(self, labels, state=None):
        self.nodes = [{"text": t, "visible": True, "bounds": {"x": 0, "y": 20 * i, "w": 50, "h": 20}} for i, t in enumerate(labels)]
        for n in self.nodes:
            n["shown"] = dict(n["bounds"])
        self.truncated = False
        self.state = state or {}
        self.clicks = []
        self.frames = 0

    def ui_tree(self, ctx=None):
        return {"truncated": self.truncated, "nodes": self.nodes}

    def result(self, method, params=None):
        return self.state if method == "state" else {}

    def click(self, x, y):
        self.clicks.append({"x": x, "y": y})
        return {}

    def move(self, x, y):
        return {}

    def wait_frames(self, n):
        self.frames += n
        return {}

    def key(self, name, down=None, hold=None):
        return {}

    def text(self, s):
        return {}

    def set_player_enabled(self, enabled):
        return {}


class UiScriptTests(unittest.TestCase):
    def run_script(self, text, client):
        fd, path = tempfile.mkstemp(suffix=".txt")
        try:
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                f.write(text)
            _Runner(client, path, "state").run()
        finally:
            os.remove(path)

    def fails(self, text, client):
        with self.assertRaises(AssertionError) as cm:
            self.run_script(text, client)
        return str(cm.exception)

    def test_a_click_hits_the_label_center(self):
        client = FakeClient(["a", "b"])
        self.run_script("click b\n", client)
        self.assertEqual([{"x": 25, "y": 30}], client.clicks)

    def test_a_click_hits_the_middle_of_the_visible_part(self):
        # A row half under a list's edge: its center is past the edge, outside the list.
        client = FakeClient(["a", "b"])
        client.nodes[1]["shown"] = {"x": 0, "y": 20, "w": 50, "h": 6}
        self.run_script("click b\n", client)
        self.assertEqual([{"x": 25, "y": 23}], client.clicks)

    def test_a_cut_tree_fails(self):
        # A label below the cut is missing: absent would pass and click would fail for no reason the scenario shows.
        client = FakeClient(["a"])
        client.truncated = True
        self.assertIn(":1: ui.tree is cut", self.fails("absent b\n", client))

    def test_absent_text_past_the_cap_fails(self):
        # ui.tree cuts a label at 62 bytes: a longer TEXT matches nothing and absent would pass whatever shows.
        long = "x" * 63
        self.assertIn(":1: absent: TEXT longer than 62 bytes", self.fails(f"absent {long}\n", FakeClient([long[:62]])))

    def test_a_bad_word_fails_with_its_line(self):
        # N counts from 1: a 0 is a typo, not the first label.
        message = self.fails("# comment\nclick draws 0\n", FakeClient(["draws"]))
        self.assertTrue(message.endswith(":2: click draws: unexpected word 0"), message)

    def test_expect_is_equality_and_contains(self):
        client = FakeClient([], {"page": "commands"})
        self.run_script("expect page=commands page~comm page!~frames\n", client)
        self.assertIn(':1: expected page=command, got "commands"', self.fails("expect page=command\n", client))
        self.assertIn(":1: expected page!~comm", self.fails("expect page!~comm\n", client))
        self.assertIn(":1: unknown expect key nope", self.fails("expect nope=1\n", client))

    def test_absent_fails_while_the_label_shows(self):
        self.run_script("absent other\n", FakeClient(["draws"]))
        self.assertIn(':1: label "draws" is shown', self.fails("absent draws\n", FakeClient(["draws"])))

    def test_see_counts_exactly(self):
        client = FakeClient(["@204", "@204"])
        self.run_script("see @204 2\n", client)
        self.assertIn(':1: 2 visible labels "@204", not 1', self.fails("see @204\n", client))

    def test_a_click_two_labels_show_fails(self):
        client = FakeClient(["@204", "@204"])
        self.assertIn(':1: 2 labels "@204": pick one', self.fails("click @204\n", client))
        self.assertLess(client.frames, 10)  # at once: waiting does not make a step name one label
        self.run_script("click @204 2\n", client)
        self.assertEqual([{"x": 25, "y": 30}], client.clicks)

    def test_a_second_click_on_a_label_waits_out_the_double_click_time(self):
        # The host takes two clicks on one item as a double-click wherever it moved: the label moves after the click.
        client = FakeClient(["a", "b"])

        def click_and_swap(x, y):
            client.clicks.append({"x": x, "y": y})
            client.nodes[0]["text"], client.nodes[1]["text"] = client.nodes[1]["text"], client.nodes[0]["text"]
            return {}

        client.click = click_and_swap
        sleeps = []
        with mock.patch("tools.devapi.ui_script.time.sleep", lambda d: sleeps.append((len(client.clicks), d))):
            self.run_script("click b\nclick b\nclick a\n", client)
        self.assertEqual([{"x": 25, "y": 30}, {"x": 25, "y": 10}, {"x": 25, "y": 10}], client.clicks)
        self.assertEqual(1, len(sleeps))
        self.assertEqual(1, sleeps[0][0])  # before the second click on b, not before a's click where b was
        self.assertGreater(sleeps[0][1], 0.4)


if __name__ == "__main__":
    unittest.main()
