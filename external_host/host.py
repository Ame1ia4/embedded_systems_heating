#!/usr/bin/env python3
"""Set one room's temperature threshold and wait for its MQTT acknowledgement."""

import argparse
import json
import math
import os
import sys
import threading
import uuid
from decimal import Decimal, InvalidOperation
from urllib.parse import urlparse

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Missing dependency. Install with: python -m pip install -r "
          "external_host/requirements.txt", file=sys.stderr)
    raise SystemExit(2)


DEFAULT_BROKER = "mqtt://alderaan.software-engineering.ie:1883"
SETPOINT_MIN_C = Decimal("5.00")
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
    parser.add_argument("--value", required=True, type=parse_threshold,
                        help="Target temperature in Celsius (5.00 to 35.00)")
    parser.add_argument("--timeout", type=float, default=ACK_TIMEOUT_SECONDS)
    args = parser.parse_args()

    if not args.team or any(char in args.team for char in "/+#"):
        parser.error("--team must be a non-empty MQTT topic segment")
    if not args.value.is_finite():
        parser.error("--value must be a finite number")
    if args.value < SETPOINT_MIN_C or args.value > SETPOINT_MAX_C:
        parser.error("--value must be between 5.00 and 35.00 C")
    if args.value * 100 != (args.value * 100).to_integral_value():
        parser.error("--value must have at most two decimal places")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def main():
    args = parse_args()
    request_id = uuid.uuid4().hex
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
    set_threshold_topic = f"{args.team}/set_threshold"
    ack_topic = f"{args.team}/ack"

    client = mqtt.Client(
        callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"heating-host-{uuid.uuid4().hex[:12]}",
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
        try:
            acknowledgement = json.loads(message.payload.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            return
        if not isinstance(acknowledgement, dict):
            return
        if (acknowledgement.get("type") != "ack" or
                acknowledgement.get("request_id") != request_id or
                not isinstance(acknowledgement.get("status"), str)):
            return
        ack_result.update(acknowledgement)
        ack_received.set()

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_message = on_message

    loop_started = False
    try:
        client.connect(hostname, port, keepalive=60)
        client.loop_start()
        loop_started = True
        if not subscribed.wait(args.timeout):
            print("Timed out connecting/subscribing to the ack topic.",
                  file=sys.stderr)
            return 1
        if "error" in ack_result:
            print(ack_result["error"], file=sys.stderr)
            return 1

        payload = json.dumps({
            "type": "set_threshold",
            "room_id": args.room,
            "value": float(args.value),
            "request_id": request_id,
        }, separators=(",", ":"))
        info = client.publish(set_threshold_topic, payload, qos=1, retain=False)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            print("Could not publish set_threshold.", file=sys.stderr)
            return 1
        if not ack_received.wait(args.timeout):
            print(f"No ack received for request_id={request_id}.",
                  file=sys.stderr)
            return 1
        if ack_result.get("status") != "success":
            print(f"Threshold update failed: {ack_result.get('status')}",
                  file=sys.stderr)
            return 1

        print(f"Updated room {args.room} threshold to {args.value} C.")
        return 0
    except (OSError, ValueError, InvalidOperation) as error:
        print(f"MQTT set_threshold failed: {error}", file=sys.stderr)
        return 1
    finally:
        if loop_started:
            client.disconnect()
            client.loop_stop()


if __name__ == "__main__":
    raise SystemExit(main())
