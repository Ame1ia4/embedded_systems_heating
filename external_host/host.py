#!/usr/bin/env python3
"""Set one room's temperature threshold or heat control mode and wait for its
MQTT acknowledgement, or monitor live telemetry and node status, or tell a room's sensor or the display to install a newer
firmware image over the air (OTA)."""

import argparse
import math
import os
import secrets
import sys
import threading
import time
from decimal import Decimal, InvalidOperation
from urllib.parse import urlparse

if __package__:
    from .protocol import (decode_ack, decode_telemetry, encode_ota_check,
                           encode_set_mode, encode_set_threshold)
else:
    from protocol import (decode_ack, decode_telemetry, encode_ota_check,
                          encode_set_mode, encode_set_threshold)

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Missing dependency. Install with: python -m pip install -r "
          "external_host/requirements.txt", file=sys.stderr)
    raise SystemExit(2)


DEFAULT_BROKER = "mqtt://alderaan.software-engineering.ie:1883"
SETPOINT_MIN_C = Decimal("10.00")
SETPOINT_MAX_C = Decimal("35.00")
ACK_TIMEOUT_SECONDS = 10
# Download, reboot, reconnect and self-test of a ~0.5 MB image.
OTA_TIMEOUT_SECONDS = 120
MQTT_QOS = 1
KEEPALIVE_SECONDS = 60
RECONNECT_MIN_DELAY_SECONDS = 1
RECONNECT_MAX_DELAY_SECONDS = 30
NODE_STATUSES = (b"online", b"offline")


def parse_threshold(value):
    try:
        return Decimal(value)
    except InvalidOperation as error:
        raise argparse.ArgumentTypeError("threshold must be a decimal number") from error


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--team", default=os.environ.get("TEAM_NAME", "grp07heat"))
    parser.add_argument("--broker", default=os.environ.get("BROKER_URI", DEFAULT_BROKER))
    target = parser.add_mutually_exclusive_group()
    target.add_argument("--room", type=int, choices=range(1, 10),
                        help="Room to command; with --monitor, show only this room")
    target.add_argument("--display", action="store_true",
                        help="Target the display node (only with --ota)")
    command = parser.add_mutually_exclusive_group(required=True)
    command.add_argument("--value", type=parse_threshold,
                         help="Target temperature in Celsius (10.00 to 35.00)")
    command.add_argument("--mode", choices=("on", "off"),
                         help="Switch the room's heat control on or off")
    command.add_argument("--monitor", action="store_true",
                         help="Show live telemetry and node status until Ctrl+C")
    command.add_argument("--ota", action="store_true",
                         help="Tell the node to install a newer firmware image")
    parser.add_argument("--timeout", type=float,
                        help="Seconds to wait (default 10, or 120 with --ota)")
    args = parser.parse_args()

    if args.display and not args.ota:
        parser.error("--display can only be used with --ota")
    if args.timeout is None:
        args.timeout = OTA_TIMEOUT_SECONDS if args.ota else ACK_TIMEOUT_SECONDS

    if not args.team or any(char in args.team for char in "/+#"):
        parser.error("--team must be a non-empty MQTT topic segment")
    if not args.monitor and not args.display and args.room is None:
        parser.error("--room is required with --value, --mode or --ota")
    if args.value is not None:
        if not args.value.is_finite():
            parser.error("--value must be a finite number")
        if args.value < SETPOINT_MIN_C or args.value > SETPOINT_MAX_C:
            parser.error("--value must be between 10.00 and 35.00 C")
        if args.value * 100 != (args.value * 100).to_integral_value():
            parser.error("--value must have at most two decimal places")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def parse_broker(uri):
    """Return (hostname, port) for an mqtt:// or tcp:// URI, or None if invalid."""
    try:
        parsed_broker = urlparse(uri)
        hostname = parsed_broker.hostname
        port = parsed_broker.port or 1883
    except ValueError as error:
        print(f"Invalid broker URI: {error}", file=sys.stderr)
        return None
    if parsed_broker.scheme not in ("mqtt", "tcp") or not hostname:
        print("Broker URI must use mqtt:// or tcp:// and include a hostname.",
              file=sys.stderr)
        return None
    return hostname, port


def make_client():
    return mqtt.Client(
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"heating-host-{secrets.token_hex(6)}",
    )


def build_command(args, command_id):
    """Return the topic, payload, name and success text for the chosen command."""
    room_topic = f"{args.team}/room/{args.room}"
    if args.mode is not None:
        payload = encode_set_mode(command_id, args.mode == "on")
        return (f"{room_topic}/set_mode", payload, "set_mode",
                f"Room {args.room} heat control is {args.mode}.")
    payload = encode_set_threshold(command_id, int(args.value * 100))
    return (f"{room_topic}/set_threshold", payload, "set_threshold",
            f"Updated room {args.room} threshold to {args.value} C.")


def send_command(args, hostname, port):
    command_id = secrets.randbits(32)
def ota_node(args):
    """Return the node's topic prefix and a name to print."""
    if args.display:
        return f"{args.team}/display", "display"
    return f"{args.team}/room/{args.room}", f"room {args.room}"


def run_ota(args, hostname, port):
    """Send an OTA check and print progress until the node finishes."""
    node_topic, node_name = ota_node(args)
    status_topic = f"{node_topic}/ota_status"
    version_topic = f"{node_topic}/version"
    subscribed = threading.Event()
    finished = threading.Event()
    state = {"subscriptions_left": 2, "rebooting_to": None,
             "result": None, "error": None}

    client = make_client()

    def finish(result):
        state["result"] = result
        finished.set()

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code != 0:
            state["error"] = f"MQTT connection rejected: {reason_code}"
            subscribed.set()
            return
        for topic in (version_topic, status_topic):
            result, _ = client.subscribe(topic, qos=MQTT_QOS)
            if result != mqtt.MQTT_ERR_SUCCESS:
                state["error"] = "Could not subscribe to OTA topics"
                subscribed.set()
                return

    def on_subscribe(client, userdata, mid, reason_code_list, properties):
        if any(reason.is_failure for reason in reason_code_list):
            state["error"] = "Broker rejected OTA subscription"
            subscribed.set()
            return
        state["subscriptions_left"] -= 1
        if state["subscriptions_left"] == 0:
            subscribed.set()

    def on_version(text):
        print(f"{node_name} is running {text}")
        # After "rebooting X", any other version means the new image was rolled back.
        rebooting_to = state["rebooting_to"]
        if rebooting_to is not None and text != rebooting_to:
            print(f"{node_name} rolled back from {rebooting_to}.", file=sys.stderr)
            finish(1)

    def on_status(text):
        print(f"{node_name}: {text}")
        # "valid" comes only after the new image passed its self-test.
        if text == "up_to_date" or text.startswith("valid "):
            finish(0)
        elif text.startswith("failed"):
            finish(1)
        elif text == "busy":
            print(f"{node_name} is busy with another OTA check or self-test; "
                  "try again later.", file=sys.stderr)
            finish(1)
        elif text.startswith("rebooting "):
            state["rebooting_to"] = text.split(" ", 1)[1]

    def on_message(client, userdata, message):
        text = message.payload.decode("ascii", errors="replace")
        if message.topic == version_topic:
            on_version(text)
        elif message.topic == status_topic:
            on_status(text)

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_message = on_message

    loop_started = False
    try:
        deadline = time.monotonic() + args.timeout
        client.connect(hostname, port, keepalive=KEEPALIVE_SECONDS)
        client.loop_start()
        loop_started = True
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not subscribed.wait(remaining):
            print("Timed out connecting/subscribing to the OTA topics.",
                  file=sys.stderr)
            return 1
        if state["error"] is not None:
            print(state["error"], file=sys.stderr)
            return 1

        # Not retained: a retained check would re-run after every reconnect.
        info = client.publish(f"{node_topic}/ota", encode_ota_check(),
                              qos=MQTT_QOS, retain=False)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            print("Could not publish the OTA check.", file=sys.stderr)
            return 1
        print(f"Asked {node_name} to check for an update.")
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not finished.wait(remaining):
            print(f"No OTA result from {node_name} within {args.timeout:g} s.",
                  file=sys.stderr)
            return 1
        return state["result"]
    except (OSError, ValueError) as error:
        print(f"MQTT OTA check failed: {error}", file=sys.stderr)
        return 1
    finally:
        if loop_started:
            client.disconnect()
            client.loop_stop()


def main():
    args = parse_args()
    command_id = secrets.randbits(32)
    try:
        parsed_broker = urlparse(args.broker)
        hostname = parsed_broker.hostname
        port = parsed_broker.port or 1883
    except ValueError as error:
        print(f"Invalid broker URI: {error}", file=sys.stderr)
        return 2
    if parsed_broker.scheme not in ("mqtt", "tcp") or not hostname:
        print("Broker URI must use mqtt:// or tcp:// and include a hostname.",
              file=sys.stderr)
        return 2
    if args.ota:
        return run_ota(args, hostname, port)

def send_command(args, hostname, port):
    command_id = secrets.randbits(32)
    ack_received = threading.Event()
    subscribed = threading.Event()
    ack_result = {}
    command_topic, payload, command_name, success_text = build_command(
        args, command_id)
    ack_topic = f"{args.team}/ack"

    client = make_client()

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code != 0:
            ack_result["error"] = f"MQTT connection rejected: {reason_code}"
            subscribed.set()
            return
        result, _ = client.subscribe(ack_topic, qos=MQTT_QOS)
        if result != mqtt.MQTT_ERR_SUCCESS:
            ack_result["error"] = "Could not subscribe to ack topic"
            subscribed.set()

    def on_subscribe(client, userdata, mid, reason_code_list, properties):
        if any(reason.is_failure for reason in reason_code_list):
            ack_result["error"] = "Broker rejected ack subscription"
        subscribed.set()

    def on_message(client, userdata, message):
        if message.topic != ack_topic:
            return
        acknowledgement = decode_ack(message.payload)
        if acknowledgement is None or acknowledgement[0] != command_id:
            return
        ack_result["success"] = acknowledgement[1]
        ack_received.set()

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_message = on_message

    loop_started = False
    try:
        deadline = time.monotonic() + args.timeout
        client.connect(hostname, port, keepalive=KEEPALIVE_SECONDS)
        client.loop_start()
        loop_started = True
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not subscribed.wait(remaining):
            print("Timed out connecting/subscribing to the ack topic.",
                  file=sys.stderr)
            return 1
        if "error" in ack_result:
            print(ack_result["error"], file=sys.stderr)
            return 1

        info = client.publish(command_topic, payload, qos=MQTT_QOS, retain=True)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            print(f"Could not publish {command_name}.", file=sys.stderr)
            return 1
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not ack_received.wait(remaining):
            print(f"No ack received for command_id=0x{command_id:08x}.",
                  file=sys.stderr)
            return 1
        if not ack_result["success"]:
            print(f"{command_name} failed: sensor reported failure.",
                  file=sys.stderr)
            return 1

        print(success_text)
        return 0
    except (OSError, ValueError, InvalidOperation) as error:
        print(f"MQTT {command_name} failed: {error}", file=sys.stderr)
        return 1
    finally:
        if loop_started:
            client.disconnect()
            client.loop_stop()


def format_telemetry(topic, payload, duplicate):
    """Return a display line for a telemetry message, or None if it is invalid."""
    reading = decode_telemetry(payload)
    topic_parts = topic.split("/")
    if reading is None or len(topic_parts) != 4:
        return None
    room_id, temperature_centi_c, buffered = reading
    # Like the display node, reject a payload whose room differs from its topic.
    if topic_parts[1:] != ["room", str(room_id), "telemetry"]:
        return None
    line = f"room {room_id}  {temperature_centi_c / 100:6.2f} C"
    if buffered:
        line += "  (buffered)"
    if duplicate:
        line += "  (duplicate)"
    return line


def format_node_status(topic, payload):
    """Return a display line for a node-status message, or None if it is invalid."""
    topic_parts = topic.split("/")
    if (len(topic_parts) != 4 or topic_parts[1] != "node" or
            topic_parts[3] != "status" or payload not in NODE_STATUSES):
        return None
    return f"node {topic_parts[2]}  {payload.decode('ascii')}"


def show(line):
    print(f"{time.strftime('%H:%M:%S')}  {line}", flush=True)


def monitor(args, hostname, port):
    room = args.room if args.room is not None else "+"
    telemetry_topic = f"{args.team}/room/{room}/telemetry"
    status_topic = f"{args.team}/node/+/status"

    client = make_client()

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code != 0:
            show(f"MQTT connection rejected: {reason_code}")
            return
        show(f"connected to {hostname}:{port}")
        # Subscribe on every connection: a clean session forgets subscriptions.
        for topic in (telemetry_topic, status_topic):
            result, _ = client.subscribe(topic, qos=MQTT_QOS)
            if result != mqtt.MQTT_ERR_SUCCESS:
                show(f"could not subscribe to {topic}")

    def on_subscribe(client, userdata, mid, reason_code_list, properties):
        if any(reason.is_failure for reason in reason_code_list):
            show("broker rejected a subscription")

    def on_disconnect(client, userdata, flags, reason_code, properties):
        show("disconnected; reconnecting...")

    def on_connect_fail(client, userdata):
        show("cannot reach broker; retrying...")

    def on_message(client, userdata, message):
        if message.topic.endswith("/telemetry"):
            line = format_telemetry(message.topic, message.payload, message.dup)
        else:
            line = format_node_status(message.topic, message.payload)
        if line is not None:
            show(line)

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_disconnect = on_disconnect
    client.on_connect_fail = on_connect_fail
    client.on_message = on_message
    client.reconnect_delay_set(min_delay=RECONNECT_MIN_DELAY_SECONDS,
                               max_delay=RECONNECT_MAX_DELAY_SECONDS)

    show(f"monitoring {telemetry_topic} and {status_topic} (Ctrl+C to stop)")
    try:
        client.connect_async(hostname, port, keepalive=KEEPALIVE_SECONDS)
        client.loop_forever(retry_first_connection=True)
    except KeyboardInterrupt:
        show("stopped")
    finally:
        client.disconnect()
    return 0


def main():
    args = parse_args()
    broker = parse_broker(args.broker)
    if broker is None:
        return 2
    hostname, port = broker
    if args.monitor:
        return monitor(args, hostname, port)
    if args.ota:
        return run_ota(args, hostname, port)
    return send_command(args, hostname, port)


if __name__ == "__main__":
    raise SystemExit(main())
