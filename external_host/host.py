#!/usr/bin/env python3
"""Set one room's temperature threshold or heat control mode and wait for its MQTT acknowledgement."""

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
    from .protocol import decode_ack, encode_set_mode, encode_set_threshold
else:
    from protocol import decode_ack, encode_set_mode, encode_set_threshold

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


def parse_threshold(value):
    try:
        return Decimal(value)
    except InvalidOperation as error:
        raise argparse.ArgumentTypeError("threshold must be a decimal number") from error


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--team", default=os.environ.get("TEAM_NAME", "grp07heat"))
    parser.add_argument("--broker", default=os.environ.get("BROKER_URI", DEFAULT_BROKER))
    parser.add_argument("--room", type=int, required=True, choices=range(1, 10))
    command = parser.add_mutually_exclusive_group(required=True)
    command.add_argument("--value", type=parse_threshold,
                         help="Target temperature in Celsius (10.00 to 35.00)")
    command.add_argument("--mode", choices=("on", "off"),
                         help="Switch the room's heat control on or off")
    parser.add_argument("--timeout", type=float, default=ACK_TIMEOUT_SECONDS)
    args = parser.parse_args()

    if not args.team or any(char in args.team for char in "/+#"):
        parser.error("--team must be a non-empty MQTT topic segment")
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

    ack_received = threading.Event()
    subscribed = threading.Event()
    ack_result = {}
    command_topic, payload, command_name, success_text = build_command(
        args, command_id)
    ack_topic = f"{args.team}/ack"

    client = mqtt.Client(
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"heating-host-{secrets.token_hex(6)}",
    )

    def on_connect(client, userdata, flags, reason_code, properties):
        if reason_code != 0:
            ack_result["error"] = f"MQTT connection rejected: {reason_code}"
            subscribed.set()
            return
        result, _ = client.subscribe(ack_topic, qos=1)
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
        client.connect(hostname, port, keepalive=60)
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

        info = client.publish(command_topic, payload, qos=1, retain=True)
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


if __name__ == "__main__":
    raise SystemExit(main())
