# Telemetry buffer and publisher

Code: [`telemetry_buffer.c`](../../firmware/heat-sensor-node/main/comms/telemetry_buffer.c) and [`telemetry_publish.c`](../../firmware/heat-sensor-node/main/comms/telemetry_publish.c). Message format: [protocol](../protocol.md).

## Flow

1. The sensor task calls `telemetry_buffer_submit()` when a valid reading
   changes, or every 5 s (`TELEMETRY_HEARTBEAT_MS`). The call is a
   0-timeout `xQueueSend` to a 16-entry input queue, so the sensor task never
   blocks.
2. The `mqtt_publish` task is the only task that touches the ring buffer. It
   drains the input queue into a 300-reading ring
   (`TELEMETRY_BUFFER_CAPACITY`). When the ring is full, the oldest reading is
   dropped.
3. It publishes the oldest entry with QoS 1. The entry leaves the ring only
   after `telemetry_publish_on_complete()` reports the broker's
   acknowledgement. If no acknowledgement arrives in time, the entry is
   marked buffered and sent again.
4. Readings older than 2 s when published (`TELEMETRY_LIVE_MAX_AGE_MS`), and
   any readings still waiting after a disconnect, carry the **buffered** flag,
   so the display does not count them as live.

`telemetry_buffer_dropped_count()` reports readings lost to a full queue or a full ring.
