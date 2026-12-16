import io
import sys
import unittest
from contextlib import ExitStack, redirect_stdout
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

    def test_room_is_required_for_commands(self):
        argv = ["host.py", "--value", "20"]
        with patch.object(sys, "argv", argv), patch("sys.stderr"), \
                self.assertRaises(SystemExit):
            host.parse_args()

    def test_monitor_does_not_need_room(self):
        with patch.object(sys, "argv", ["host.py", "--monitor"]):
            args = host.parse_args()
        self.assertTrue(args.monitor)
        self.assertIsNone(args.room)

    def test_rejects_monitor_with_command(self):
        argv = ["host.py", "--room", "1", "--monitor", "--mode", "on"]
        with patch.object(sys, "argv", argv), patch("sys.stderr"), \
                self.assertRaises(SystemExit):
            host.parse_args()


class FakeMonitorClient:
    """Runs `session` inside loop_forever, then stops as Ctrl+C would."""

    def __init__(self, session):
        self.session = session
        self.calls = []

    def reconnect_delay_set(self, min_delay, max_delay):
        self.calls.append(("reconnect_delay_set", min_delay, max_delay))

    def connect_async(self, hostname, port, keepalive):
        self.calls.append(("connect_async", hostname, port, keepalive))

    def loop_forever(self, retry_first_connection):
        self.calls.append(("loop_forever", retry_first_connection))
        self.session(self)
        raise KeyboardInterrupt

    def subscribe(self, topic, qos):
        self.calls.append(("subscribe", topic, qos))
        return host.mqtt.MQTT_ERR_SUCCESS, 1

    def disconnect(self):
        self.calls.append(("disconnect",))

    def receive(self, topic, payload, dup=False):
        self.on_message(self, None, SimpleNamespace(
            topic=topic, payload=bytes.fromhex(payload) if isinstance(payload, str)
            else payload, dup=dup))


class MonitorTests(unittest.TestCase):
    def run_monitor(self, session, *arguments):
        client = FakeMonitorClient(session)
        argv = ["host.py", "--monitor", *arguments]
        output = io.StringIO()
        with patch.object(sys, "argv", argv), \
                patch.object(host.mqtt, "Client", return_value=client), \
                patch.object(host.time, "strftime", return_value="12:00:00"), \
                redirect_stdout(output):
            result = host.main()
        return result, client, output.getvalue().splitlines()

    def test_resubscribes_after_every_reconnect(self):
        def session(client):
            client.on_connect(client, None, {}, 0, None)
            client.on_disconnect(client, None, {}, 7, None)
            client.on_connect(client, None, {}, 0, None)

        result, client, lines = self.run_monitor(session)

        self.assertEqual(result, 0)
        subscribes = [call for call in client.calls if call[0] == "subscribe"]
        self.assertEqual(subscribes, [
            ("subscribe", "grp07heat/room/+/telemetry", 1),
            ("subscribe", "grp07heat/node/+/status", 1),
        ] * 2)
        self.assertIn(("loop_forever", True), client.calls)
        self.assertIn("12:00:00  disconnected; reconnecting...", lines)
        self.assertEqual(client.calls[-1], ("disconnect",))

    def test_room_option_filters_telemetry_topic(self):
        result, client, _ = self.run_monitor(
            lambda c: c.on_connect(c, None, {}, 0, None), "--room", "2")
        self.assertIn(("subscribe", "grp07heat/room/2/telemetry", 1), client.calls)

    def test_shows_telemetry_and_node_status(self):
        def session(client):
            client.receive("grp07heat/room/1/telemetry", "01 01 00 00 08 66 00")
            client.receive("grp07heat/room/2/telemetry", "01 02 00 00 07 d0 01")
            client.receive("grp07heat/room/1/telemetry", "01 01 00 00 08 66 00",
                           dup=True)
            client.receive("grp07heat/node/a0b1c2d3e4f5/status", b"offline")

        _, _, lines = self.run_monitor(session)

        self.assertEqual(lines[1:-1], [
            "12:00:00  room 1   21.50 C",
            "12:00:00  room 2   20.00 C  (buffered)",
            "12:00:00  room 1   21.50 C  (duplicate)",
            "12:00:00  node a0b1c2d3e4f5  offline",
        ])

    def test_ignores_invalid_messages(self):
        def session(client):
            client.receive("grp07heat/room/1/telemetry", b"bad")
            # Payload says room 2 but arrived on room 1's topic.
            client.receive("grp07heat/room/1/telemetry", "01 02 00 00 08 66 00")
            client.receive("grp07heat/node/a0b1c2d3e4f5/status", b"rebooting")

        _, _, lines = self.run_monitor(session)

        self.assertEqual(lines, [
            "12:00:00  monitoring grp07heat/room/+/telemetry and "
            "grp07heat/node/+/status (Ctrl+C to stop)",
            "12:00:00  stopped",
        ])



def device_messages(*messages):
    """Return a publish callback that delivers (topic, text) pairs to the host."""
    def deliver(client):
        for topic, text in messages:
            client.on_message(client, None, SimpleNamespace(
                topic=topic, payload=text.encode("ascii")))
    return deliver


class OtaTests(unittest.TestCase):
    def run_ota(self, client, *target):
        argv = ["host.py", *target, "--ota"]
        with patch.object(sys, "argv", argv), \
                patch.object(host.mqtt, "Client", return_value=client), \
                patch.object(host.secrets, "token_hex", return_value="abcdef123456"), \
                patch("sys.stdout"):
            return host.main()

    def run_ota_until_timeout(self, client):
        """Run --ota with a 1 s timeout that expires at once if nothing finishes."""
        now = [0.0]
        argv = ["host.py", "--room", "1", "--ota", "--timeout", "1"]

        class NoWaitEvent(host.threading.Event):
            def wait(self, timeout=None):
                if self.is_set():
                    return True
                now[0] += timeout
                return False

        with patch.object(sys, "argv", argv), \
                patch.object(host.mqtt, "Client", return_value=client), \
                patch.object(host.threading, "Event", NoWaitEvent), \
                patch.object(host.time, "monotonic", lambda: now[0]), \
                patch("sys.stdout"), patch("sys.stderr"):
            return host.main()

    def test_room_update_succeeds_when_self_test_passes(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/version", "1.0.0"),
            ("grp07heat/room/1/ota_status", "checking"),
            ("grp07heat/room/1/ota_status", "rebooting 1.0.1"),
            ("grp07heat/room/1/version", "1.0.1"),
            ("grp07heat/room/1/ota_status", "valid 1.0.1"),
        ))
        self.assertEqual(self.run_ota(client, "--room", "1"), 0)
        subscribes = [call[1] for call in client.calls if call[0] == "subscribe"]
        self.assertEqual(subscribes, ["grp07heat/room/1/version",
                                      "grp07heat/room/1/ota_status"])
        publish = next(call for call in client.calls if call[0] == "publish")
        self.assertEqual(publish[1:], ("grp07heat/room/1/ota",
                                       bytes.fromhex("05"), 1, False))

    def test_up_to_date_is_success(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/display/ota_status", "up_to_date"),
        ))
        self.assertEqual(self.run_ota(client, "--display"), 0)
        publish = next(call for call in client.calls if call[0] == "publish")
        self.assertEqual(publish[1], "grp07heat/display/ota")

    def test_failed_status_is_failure(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/2/ota_status", "failed ESP_FAIL"),
        ))
        self.assertEqual(self.run_ota(client, "--room", "2"), 1)

    def test_busy_status_is_failure(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/ota_status", "busy"),
        ))
        self.assertEqual(self.run_ota(client, "--room", "1"), 1)

    def test_retained_old_version_alone_is_not_success(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/version", "1.0.0"),
        ))
        self.assertEqual(self.run_ota_until_timeout(client), 1)

    def test_new_version_without_self_test_is_not_success(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/version", "1.0.0"),
            ("grp07heat/room/1/ota_status", "rebooting 1.0.1"),
            ("grp07heat/room/1/version", "1.0.1"),
        ))
        self.assertEqual(self.run_ota_until_timeout(client), 1)

    def test_rollback_after_reboot_is_failure(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/version", "1.0.0"),
            ("grp07heat/room/1/ota_status", "rebooting 1.0.1"),
            ("grp07heat/room/1/version", "1.0.0"),
        ))
        with patch("sys.stderr"):
            self.assertEqual(self.run_ota(client, "--room", "1"), 1)

    def test_failed_self_test_is_failure(self):
        client = FakeClient(publish_callback=device_messages(
            ("grp07heat/room/1/ota_status", "rebooting 1.0.1"),
            ("grp07heat/room/1/version", "1.0.1"),
            ("grp07heat/room/1/ota_status", "failed self-test 1.0.1, rolling back"),
        ))
        self.assertEqual(self.run_ota(client, "--room", "1"), 1)

    def test_display_requires_ota(self):
        argv = ["host.py", "--display", "--mode", "on"]
        with patch.object(sys, "argv", argv), patch("sys.stderr"), \
                self.assertRaises(SystemExit):
            host.parse_args()

    def test_ota_default_timeout_is_longer(self):
        with patch.object(sys, "argv", ["host.py", "--room", "1", "--ota"]):
            self.assertEqual(host.parse_args().timeout, host.OTA_TIMEOUT_SECONDS)
        with patch.object(sys, "argv", ["host.py", "--room", "1", "--mode", "on"]):
            self.assertEqual(host.parse_args().timeout, host.ACK_TIMEOUT_SECONDS)


if __name__ == "__main__":
    unittest.main()
