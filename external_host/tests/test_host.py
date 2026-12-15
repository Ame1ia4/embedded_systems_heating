import sys
import unittest
from contextlib import ExitStack
from types import SimpleNamespace
from unittest.mock import patch

from external_host import host


class FakeReasonCode:
    is_failure = False


class FakeClient:
    def __init__(self, *, publish_result=0, publish_callback=None):
        self.publish_result = publish_result
        self.publish_callback = publish_callback
        self.calls = []

    def connect(self, hostname, port, keepalive):
        self.calls.append(("connect", hostname, port, keepalive))

    def loop_start(self):
        self.on_connect(self, None, {}, 0, None)

    def subscribe(self, topic, qos):
        self.calls.append(("subscribe", topic, qos))
        self.on_subscribe(self, None, 1, [FakeReasonCode()], None)
        return host.mqtt.MQTT_ERR_SUCCESS, 1

    def publish(self, topic, payload, qos, retain):
        self.calls.append(("publish", topic, payload, qos, retain))
        if self.publish_callback is not None:
            self.publish_callback(self)
        return SimpleNamespace(rc=self.publish_result)

    def disconnect(self):
        self.calls.append(("disconnect",))

    def loop_stop(self):
        self.calls.append(("loop_stop",))


class HostTests(unittest.TestCase):
    def run_host(self, client, *arguments, monotonic=None,
                 command=("--value", "22.5")):
        argv = ["host.py", "--room", "4", *command, *arguments]
        with ExitStack() as stack:
            stack.enter_context(patch.object(sys, "argv", argv))
            stack.enter_context(patch.object(host.mqtt, "Client",
                                             return_value=client))
            if monotonic is not None:
                stack.enter_context(patch.object(host.time, "monotonic",
                                                 side_effect=monotonic))
            return host.main()

    def test_subscribes_before_retained_qos_one_publish(self):
        client = FakeClient(
            publish_callback=lambda active_client: active_client.on_message(
                active_client, None,
                SimpleNamespace(topic="grp07heat/ack",
                                payload=bytes.fromhex("03 00 00 00 01 01")),
            )
        )

        with patch.object(host.secrets, "randbits", return_value=1), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            result = self.run_host(client)

        self.assertEqual(result, 0)
        subscribe_index = next(
            i for i, call in enumerate(client.calls) if call[0] == "subscribe"
        )
        publish_index = next(
            i for i, call in enumerate(client.calls) if call[0] == "publish"
        )
        self.assertLess(subscribe_index, publish_index)
        self.assertEqual(client.calls[subscribe_index], ("subscribe", "grp07heat/ack", 1))
        publish = client.calls[publish_index]
        self.assertEqual(publish[1], "grp07heat/room/4/set_threshold")
        self.assertEqual(publish[3:], (1, True))
        self.assertEqual(publish[2], bytes.fromhex("02 00 00 00 01 00 00 08 ca"))

    def test_set_mode_off_publishes_retained_qos_one(self):
        client = FakeClient(
            publish_callback=lambda active_client: active_client.on_message(
                active_client, None,
                SimpleNamespace(topic="grp07heat/ack",
                                payload=bytes.fromhex("03 00 00 00 01 01")),
            )
        )
        with patch.object(host.secrets, "randbits", return_value=1), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            result = self.run_host(client, command=("--mode", "off"))

        self.assertEqual(result, 0)
        publish = next(call for call in client.calls if call[0] == "publish")
        self.assertEqual(publish[1:], ("grp07heat/room/4/set_mode",
                                       bytes.fromhex("04 00 00 00 01 00"),
                                       1, True))

    def test_rejects_value_and_mode_together(self):
        argv = ["host.py", "--room", "1", "--value", "20", "--mode", "on"]
        with patch.object(sys, "argv", argv), patch("sys.stderr"), \
                self.assertRaises(SystemExit):
            host.parse_args()

    def test_ignores_malformed_and_mismatched_acknowledgements(self):
        def acknowledge(client):
            for payload in (b"bad", bytes.fromhex("03 00 00 00 02 01")):
                client.on_message(
                    client, None,
                    SimpleNamespace(topic="grp07heat/ack", payload=payload),
                )
            client.on_message(
                client, None,
                SimpleNamespace(topic="grp07heat/ack",
                                payload=bytes.fromhex("03 00 00 00 01 01")),
            )

        client = FakeClient(publish_callback=acknowledge)
        with patch.object(host.secrets, "randbits", return_value=1), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            self.assertEqual(self.run_host(client), 0)

    def test_negative_acknowledgement_returns_failure(self):
        client = FakeClient(
            publish_callback=lambda active_client: active_client.on_message(
                active_client, None,
                SimpleNamespace(topic="grp07heat/ack",
                                payload=bytes.fromhex("03 00 00 00 01 00")),
            )
        )
        with patch.object(host.secrets, "randbits", return_value=1), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            self.assertEqual(self.run_host(client), 1)

    def parse_value(self, value):
        argv = ["host.py", "--room", "1", "--value", value]
        with patch.object(sys, "argv", argv):
            return host.parse_args().value

    def test_accepts_setpoint_limits(self):
        self.assertEqual(self.parse_value("10.00"), host.SETPOINT_MIN_C)
        self.assertEqual(self.parse_value("35.00"), host.SETPOINT_MAX_C)

    def test_rejects_setpoint_outside_limits(self):
        for value in ("9.99", "35.01"):
            with self.subTest(value=value), \
                    patch("sys.stderr"), \
                    self.assertRaises(SystemExit):
                self.parse_value(value)

    def test_publish_error_returns_failure(self):
        client = FakeClient(publish_result=host.mqtt.MQTT_ERR_NO_CONN)
        with patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            self.assertEqual(self.run_host(client), 1)

    def test_ack_wait_uses_time_left_in_overall_deadline(self):
        now = [0.0]
        monotonic = lambda: now[0]

        class TimedEvent:
            def __init__(self, result, elapsed=0):
                self.result = result
                self.elapsed = elapsed
                self.wait_timeouts = []

            def set(self):
                pass

            def wait(self, timeout):
                self.wait_timeouts.append(timeout)
                now[0] += self.elapsed
                return self.result

        subscribed = TimedEvent(True, elapsed=0.6)
        acknowledged = TimedEvent(False)
        client = FakeClient()

        with patch.object(host.threading, "Event",
                          side_effect=[acknowledged, subscribed]), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"):
            result = self.run_host(client, "--timeout", "1",
                                   monotonic=monotonic)

        self.assertEqual(result, 1)
        self.assertAlmostEqual(subscribed.wait_timeouts[0], 1.0)
        self.assertAlmostEqual(acknowledged.wait_timeouts[0], 0.4)


if __name__ == "__main__":
    unittest.main()
