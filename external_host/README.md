# External host

`host.py` publishes a binary `set_threshold` message directly to the selected
room's MQTT topic and waits for the room sensor's matching binary
acknowledgement. The complete protocol is documented in
[`docs/transfer_protocol.md`](../docs/transfer_protocol.md).
Install the dependency and run it from the repository root:

```powershell
python -m pip install -r external_host\requirements.txt
python external_host\host.py --room 1 --value 22.0
```

Thresholds must be between 10.00 and 35.00 °C with up to two decimal places.
`TEAM_NAME` and `BROKER_URI` may be set in the environment.