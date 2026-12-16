# External host

`host.py` publishes a binary `set_threshold` or `set_mode` message directly to the selected
room's MQTT topic and waits for the room sensor's matching binary
acknowledgement. With `--monitor` it instead displays live telemetry and node
status. The complete protocol is documented in
[`docs/protocol.md`](../docs/protocol.md).
Install the dependency and run it from the repository root:

```powershell
python -m pip install -r external_host\requirements.txt
python external_host\host.py --room 1 --value 22.0
python external_host\host.py --room 1 --mode on
```

Pass `--value`, `--mode on|off`, or `--ota`. With `--ota` the target can be
`--room N` or `--display`: the node checks for a newer firmware image and the
host prints its progress (see [`docs/protocol.md`](../docs/protocol.md#over-the-air-updates)):

```powershell
python external_host\host.py --room 1 --ota
python external_host\host.py --display --ota
```

Without `--ota`, pass either `--value` or `--mode on|off`. Heat control starts off at boot, so a
room heats only after both a target and `--mode on` have been sent.

To display live data, run the monitor. It prints each room's telemetry
(marked `buffered` or `duplicate` where relevant) and each node's
`online`/`offline` status until Ctrl+C. It reconnects and resubscribes by itself
if the connection drops. Add `--room <n>` to show one room only.

```powershell
python external_host\host.py --monitor
```

Thresholds must be between 10.00 and 35.00 °C with up to two decimal places.
`TEAM_NAME` and `BROKER_URI` may be set in the environment.