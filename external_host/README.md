# External host

`host.py` publishes a setpoint command to the central display node and waits
for the matching acknowledgement. Install the dependency and run it from the
repository root:

```powershell
python -m pip install -r external_host\requirements.txt
python external_host\host.py --room 1 --threshold 21.0 --enabled
```

Use `--no-enabled` to disable the room. For the staged bring-up, add
`--direct` to publish a retained setpoint to the sensor topic before enabling
the command relay. `TEAM_NAME` and `BROKER_URI` may be set in the environment.
Normal commands are non-retained; the display's setpoint relay is retained.
The host sequence counter is stored locally in the gitignored
`.host_state.json`.