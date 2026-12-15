import json
import unittest

from tools.devapi.client import DevApiClient
from tools.devapi.transport import PlaywrightTransport, Transport


class FakeTransport(Transport):
    def __init__(self, reply=None):
        self.reply = reply
        self.sent = []

    def exchange(self, line):
        self.sent.append(json.loads(line))
        if self.reply is not None:
            return self.reply
        return json.dumps({"request_id": self.sent[-1]["request_id"], "ok": True, "result": {}})

    def close(self):
        pass


class FakePage:
    def __init__(self):
        self.calls = []

    def evaluate(self, expression, *args):
        self.calls.append(expression)
        return ""


class PlaywrightTransportTests(unittest.TestCase):
    def test_construction_and_close_reset_the_bridge(self):
        page = FakePage()
        transport = PlaywrightTransport(page)
        self.assertEqual(["() => window.__devapi.reset()"], page.calls)  # takes over a killed client
        transport.close()
        transport.close()
        self.assertEqual(["() => window.__devapi.reset()"] * 2, page.calls)
        with self.assertRaises(ConnectionError):
            transport.exchange("{}")


class DevApiClientTests(unittest.TestCase):
    def test_reply_to_another_request_raises(self):
        client = DevApiClient(FakeTransport('{"request_id":7,"ok":true,"result":{}}'))
        with self.assertRaises(ConnectionError):
            client.request("ping")

    def test_gamepad_wrappers_preserve_falsy_zero_params(self):
        transport = FakeTransport()
        client = DevApiClient(transport)
        client.gamepad(0, True, vid=0, pid=0)
        client.gamepad(0, False)
        client.gamepad_button(0, "south", down=False)
        client.gamepad_button(0, "north", hold=0)
        client.gamepad_axis(0, "left_y", 0.0)
        client.state(gamepad=0, gamepads=True)
        self.assertEqual(
            [
                ("input.gamepad", {"slot": 0, "connected": True, "vid": 0, "pid": 0}),
                ("input.gamepad", {"slot": 0, "connected": False}),
                ("input.gamepad_button", {"slot": 0, "button": "south", "down": False}),
                ("input.gamepad_button", {"slot": 0, "button": "north", "hold": 0}),
                ("input.gamepad_axis", {"slot": 0, "axis": "left_y", "value": 0.0}),
                ("input.state", {"gamepad": 0, "gamepads": True}),
            ],
            [(m["method"], m["params"]) for m in transport.sent],
        )


if __name__ == "__main__":
    unittest.main()
