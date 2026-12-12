#!/usr/bin/env python3
"""Send one room setpoint command and wait for its correlated MQTT ack."""

import argparse
import json
import math
import os
import secrets
import sys
import threading
import uuid
from decimal import Decimal, InvalidOperation
from pathlib import Path
from urllib.parse import urlparse

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("Missing dependency. Install with: python -m pip install -r "
          "external_host/requirements.txt", file=sys.stderr)
    raise SystemExit(2)


ROOT = Path(__file__).resolve().parent
STATE_FILE = ROOT / ".host_state.json"
DEFAULT_BROKER = "mqtt://alderaan.software-engineering.ie:1883"
SETPOINT_MIN_C = Decimal("5.00")
SETPOINT_MAX_C = Decimal("35.00")
ACK_TIMEOUT_SECONDS = 10


def parse_threshold(value):
    try:
        return Decimal(value)
    except InvalidOperation as error:
        raise argparse.ArgumentTypeError("threshold must be a decimal number") from error


def next_sequence():
    if STATE_FILE.exists():
        previous = json.loads(STATE_FILE.read_text(encoding="utf-8"))["seq"]
        if (not isinstance(previous, int) or isinstance(previous, bool) or
                not 0 <= previous < (1 << 32)):
            raise ValueError("host sequence state file has an invalid seq")
        sequence = (previous + 1) & 0xFFFFFFFF
    else:
        sequence = secrets.randbelow(1 << 32)

    temporary = STATE_FILE.with_suffix(".json.tmp")
    temporary.write_text(json.dumps({"seq": sequence}), encoding="utf-8")
    temporary.replace(STATE_FILE)
    return sequence


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--team", default=os.environ.get("TEAM_NAME", "grp07heat"))
    parser.add_argument("--broker", default=os.environ.get("BROKER_URI", DEFAULT_BROKER))
    parser.add_argument("--room", type=int, required=True, choices=range(1, 10))
    parser.add_argument("--threshold", required=True, type=parse_threshold,
                        help="Setpoint in Celsius (5.00 to 35.00)")
    parser.add_argument("--enabled", action=argparse.BooleanOptionalAction,
                        default=True, help="Enable/disable heating (default: enabled)")
    parser.add_argument("--timeout", type=float, default=ACK_TIMEOUT_SECONDS)
    parser.add_argument("--direct", action="store_true",
                        help="Publish a retained setpoint directly (phase-1 fallback)")
    args = parser.parse_args()

    if not args.team or any(char in args.team for char in "/+#"):
        parser.error("--team must be a non-empty MQTT topic segment")
    if not args.threshold.is_finite():
        parser.error("--threshold must be a finite number")
    if args.threshold < SETPOINT_MIN_C or args.threshold > SETPOINT_MAX_C:
        parser.error("--threshold must be between 5.00 and 35.00 C")
    if args.threshold * 100 != (args.threshold * 100).to_integral_value():
        parser.error("--threshold must have at most two decimal places")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def main():
    args = parse_args()
    sequence = None
    if not args.direct:
        try:
            sequence = next_sequence()
        except (OSError, ValueError, KeyError, TypeError,
                json.JSONDecodeError) as error:
            print(f"Could not update host sequence state: {error}",
                  file=sys.stderr)
            return 1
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
    command_topic = f"{args.team}/cmd"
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
        if args.direct:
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
        ack_sequence = acknowledgement.get("seq")
        if (sequence is None or not isinstance(ack_sequence, int) or
                isinstance(ack_sequence, bool) or ack_sequence != sequence or
                not isinstance(acknowledgement.get("ok"), bool)):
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

        if args.direct:
            topic = f"{args.team}/room/{args.room}/setpoint"
            payload = json.dumps({
                "threshold": float(args.threshold),
                "enabled": args.enabled,
            }, separators=(",", ":"))
            info = client.publish(topic, payload, qos=1, retain=True)
            if info.rc != mqtt.MQTT_ERR_SUCCESS:
                print("Could not publish direct setpoint.", file=sys.stderr)
                return 1
            info.wait_for_publish(args.timeout)
            if not info.is_published():
                print("Timed out waiting for broker acknowledgement.",
                      file=sys.stderr)
                return 1
            print(f"Published direct setpoint to room {args.room}.")
            return 0

        payload = json.dumps({
            "seq": sequence,
            "room": args.room,
            "threshold": float(args.threshold),
            "enabled": args.enabled,
        }, separators=(",", ":"))
        info = client.publish(command_topic, payload, qos=1, retain=False)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            print("Could not publish command.", file=sys.stderr)
            return 1
        if not ack_received.wait(args.timeout):
            print(f"No ack received for command seq={sequence}.",
                  file=sys.stderr)
            return 1
        if not ack_result.get("ok", False):
            print(f"Command rejected: {ack_result.get('err', 'unknown')}",
                  file=sys.stderr)
            return 1

        print(f"Applied command seq={sequence} to room {args.room}.")
        return 0
    except (OSError, ValueError, InvalidOperation) as error:
        print(f"MQTT command failed: {error}", file=sys.stderr)
        return 1
    finally:
        if loop_started:
            client.disconnect()
            client.loop_stop()


if __name__ == "__main__":
    raise SystemExit(main())
