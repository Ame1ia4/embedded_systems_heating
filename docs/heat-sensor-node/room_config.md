# Room ID (room_config)

Code: [`config/room_config.c`](../../firmware/heat-sensor-node/main/config/room_config.c).

Every sensor board runs the same firmware image (`heat_sensor_node.bin`), so
one OTA file serves every room. The room number is not built in. Each board
stores it in its own `room_cfg` flash partition (NVS format, namespace `room`,
key `room_id`, a `u8` from 1 to 9).

- `room_config_load()` runs once in `app_main`, before any task that uses the
  ID starts. After that, `room_config_get_id()` only reads a value that never
  changes, so it needs no lock.
- If the ID is missing or out of range, the board logs an error and does not
  start MQTT. The sensor still reads, but no target can arrive, so the
  radiator stays off.
- `idf.py flash` and OTA updates never write `room_cfg`. Only
  `idf.py erase-flash` clears it, and then the board must be provisioned again.

## Provisioning a board (once, over USB)

Run this from `firmware/heat-sensor-node` in the ESP-IDF PowerShell, after
the board has been flashed with the OTA partition table. Use `room_2.csv` for
room 2, and your own COM port.

```powershell
python $env:IDF_PATH\components\nvs_flash\nvs_partition_generator\nvs_partition_gen.py generate provisioning\room_1.csv build\room_1_cfg.bin 0x3000
python $env:IDF_PATH\components\partition_table\parttool.py -p COM5 write_partition --partition-name room_cfg --input build\room_1_cfg.bin
```

The boot log then shows `room 1`. Label each board with its room number.
