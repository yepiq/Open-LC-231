# Open LC-231

Open LC-231 is an independent project that makes monitoring data from the
Grundfos LC 231 level controller available over Bluetooth or a wired UART.

The project is working toward:

- documented GENIbus reads over BLE and the internal CIM connector;
- a reusable read-only Python client;
- an ESPHome integration for local monitoring;
- control support only if the protocol and safety behavior can be established with sufficient evidence.

This project is not affiliated with or endorsed by Grundfos.

## Current Status

Known today:

- The controller exchanges GENI frames over a vendor BLE characteristic and
  over its internal CIM connector at 9600 baud, 8N1.
- The frame structure, length field, addressing, and CRC are understood.
- Several read-only data objects have been identified for controller runtime,
  water level, pump counters, pump runtime, mains voltage, live and last-run
  electrical values, cumulative system and pump energy, controller time,
  configuration, and event history.
- Comparisons with Grundfos GO, an exported profile snapshot, official Modbus
  terminology, and natural controller operation provide semantic oracles for
  those fields.
- Natural cycles confirm both pumps' live voltage, current, power, power
  factor, and running bits. Last-hour, last-24-hour, daily, and lifetime
  counter behavior is also mapped.
- The current local control selection for each pump can be read as Auto, Off,
  or On. This is status monitoring only and does not provide a control
  operation.
- Active-alarm and active-warning objects are identified and return a confirmed
  empty state when Grundfos GO reports no current conditions; nonzero LC-231
  replies remain to be observed.
- The configured CIO, DI, DIO, and relay functions are mapped, together with
  the inactive logic-state representation and CIO1's 4-20 mA level input.
- Product metadata can be read through individual strings, a segmented
  identification object, and grouped unit-family/type/version data items.
- The ESPHome receiver publishes live status, counters, configuration and
  event history. It also exposes provisional readings for comparison.
- Initial BLE commissioning uses the controller's button-triggered advertising
  window, and bidirectional vendor traffic requires a paired connection.

Still unknown or incomplete:

- The mapped fields still need confirmation across additional controller
  states and installations; substantial portions of the payloads remain unnamed.
- The Python client provides a one-shot read-only dump; it is not a long-running
  monitor or control client.
- No write or pump-control operation is considered safe for implementation.

## Python Dump Client

The standalone Python client uses BLE. It discovers an LC 231,
requests pairing, enables notifications before sending requests, and performs
a serialized read-only dump of:

- product-identification strings and the segmented identification record;
- grouped metadata and clock values;
- confirmed status, counters, configuration, alarms, warnings, and event
  history;
- suspected and still-unknown objects, preserving their raw values.

Python 3.10 or newer and [Bleak](https://github.com/hbldh/bleak) are required.
From the repository root:

```sh
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -e .
./open-lc-231.py
```

With no target option, the client requires one unique Grundfos `0xFE5D`
advertisement. Use `--scan-name` or `--address` when explicit selection is
needed. Press the controller's connect button before discovery if it is not
advertising.

An exported Grundfos GO profile snapshot can be supplied to include populated
objects outside the built-in catalogue:

```sh
./open-lc-231.py --snapshot PumpProfileSnapshot.gfpss
```

The terminal shows decoded and raw values while the complete JSON dump is
written under the ignored `.local/dumps/` directory by default. The dump can
contain controller- and installation-specific identifiers and should be
reviewed before sharing.

Each dump includes an `evidence` section. To apply the current checks to
saved dumps and GO snapshots offline, run

```sh
./open-lc-231.py --evidence .local/dumps/*.json PumpProfileSnapshot.gfpss
```

This prints one report per file in input order without opening Bluetooth.
It checks the original request and reply frames or the snapshot's object
metadata. A missing comparison means the evidence was insufficient.
`counterexamples` lists the comparisons that failed. In addition to the
receiver checks below, the Python client compares the eight possible
terminal descriptors (`520400` through `520407`) with their expected order.

## ESPHome

Choose the configuration for your receiver. Both use the same read-only
[GENIbus component](components/grundfos_lc231) and share the polling intervals
and controller entities in [`lc231-common.yaml`](lc231-common.yaml).

| Configuration | Receiver | Controller link | Required secrets |
| --- | --- | --- | --- |
| [`open-lc-231-ble.yaml`](open-lc-231-ble.yaml) | M5Stack PoESP32, Ethernet | Bluetooth LE | `grundfos_mac_address` |
| [`open-lc-231-uart.yaml`](open-lc-231-uart.yaml) | ESP-07, Wi-Fi | Internal CIM UART | `wifi_ssid`, `wifi_password` |

Both require ESPHome 2026.12.0 or newer for the variable-length GENI
frame reader. If you use Home Assistant,
[upgrade to 2026.9.0 or newer](https://esphome.io/blog/2026/12/16/esphome-2026-12/)
before updating the receiver to preserve entity associations.

### Home Assistant ESPHome Device Builder

Copy the matching stub into the device's YAML editor and add the required
keys from the table above to the dashboard's `secrets.yaml`. Use a separate
dashboard file for each receiver.

- [M5Stack PoESP32 BLE stub](dashboard/open-lc-231-ble.yaml) keeps the node
  name `open-lc-231`. For an existing M5, edit its entry in place.
- [ESP-07 UART stub](dashboard/open-lc-231-uart.yaml) uses the node name
  `open-lc-231-uart`.

Both stubs use [remote packages](https://esphome.io/components/packages/#remotegit-packages)
with `ref: main` and `refresh: 0d`. Device Builder checks GitHub for updates
on each validation or build. Choose **Validate** to check the configuration
and **Install** when you want to update the receiver.

### Build from a local checkout

Create `secrets.yaml` from [the example](secrets.example.yaml) if needed,
fill in the relevant keys and run the matching command from the repository root.

```sh
esphome compile open-lc-231-ble.yaml
esphome compile open-lc-231-uart.yaml
```

The BLE receiver keeps the node name `open-lc-231`. The UART receiver uses
`open-lc-231-uart`. UART0 is dedicated to GENIbus. The UART build disables
serial logging and provides no TCP serial bridge. See the [connector and
signaling notes](docs/protocol.md#uart-transport) for pin orientation and
electrical limitations.

### Devices and readings

The receiver exposes two devices through one ESPHome integration.

- **Open LC-231** or **Open LC-231 UART** contains the receiver's network,
  firmware and protocol diagnostics. Its optional diagnostic entities include
  reconnections since boot, reply timeouts and the age of the last successful
  water-level and pump-state poll. It reports that age every 10 seconds
  while polling and every five minutes during a prolonged disconnect.
- **Grundfos LC-231** is the physical controller reached via the receiver.
  It contains both pumps, water level, electrical measurements, alarms,
  settings, event history and product information.

The M5 also exposes BLE RSSI and its Bluetooth switch. The two receivers
use different sources for the [device information diagnostics](#product-and-pump-readings).

The receiver sends one request at a time. Adjust the polling intervals using
the substitutions in `lc231-common.yaml`.

| Default interval | GETs per batch | Readings |
| --- | ---: | --- |
| 2 seconds | 5 | Water level, pump states and live electrical measurements |
| 30 seconds | 25 | Active conditions, pump modes and counters, energy, controller time, electrical readings, CIO1, terminal states and limit records |
| 5 minutes | 7 | Panel and other settings, possible service times and history metadata |
| Once per connection | 33 | Identification including two continuation reads, clock settings, input configuration, motor protection and other static settings |

These are scheduling targets. Each receiver polls independently, averaging
about 3.36 GENIbus requests per second between history scans while the pumps
are idle. After connection and when the latest event ID or count changes,
the receiver reads all 40 history slots and rechecks the metadata. Live
polling continues between history reads.

A timed-out request clears
the affected live readings. A disconnect clears all live readings, including
operating modes, active alarm and warning codes and controller local time.
Counters, settings and previously read event history remain available.
Energy counters start unknown after a reboot and wait for a valid reading.
The five BLE Device Information texts retain the last nonempty value
across disconnects and suppress repeated values.

The example filters water level and live motor voltages after polling.
Level changes greater than 10 mm and voltage changes greater than 1 V pass immediately.
For smaller changes, the example also passes a level sample every 30
seconds and a voltage sample per pump every 60 seconds. Missing values
and the first fresh samples after recovery pass immediately. The filters
do not apply to pump running flags, power, energy or alarm states.

### UART discovery and recovery

The ESP-07 waits two seconds after setup and requires 100 ms of receive
silence before discovery. It allows one second for a valid LC-231 reply.
After a missed discovery or three consecutive unanswered polls it waits
21 seconds before trying discovery again. A negative acknowledgement
counts as an answer. The receiver resumes polling at the discovered address.

### Bluetooth recovery

The receiver can reconnect on the next advertisement after a healthy
connection drops. Failed connections and incomplete setup attempts hold
off further attempts for 5, 10, 20, 40, 80, 160 and then 300 seconds.
Three consecutive unanswered requests also cause a disconnect. A negative
protocol reply counts as an answer. Fresh level, alarm and warning readings
reset the retry delay.

After three consecutive failures the receiver restarts Bluetooth once the
client is idle. Further automatic restarts are limited to one every 30
minutes. This affects the whole BLE interface, including any other BLE
clients. The receiver preserves its bond and stays on Ethernet. Manually
turning the BLE switch off cancels the retry and keeps Bluetooth off.

**LC-231 Protocol Status** retains the failure during retries, including
the BLE reason code on authentication failure. Error and timeout counters
accumulate locally and report changes at most once per minute.

### Monitoring and alarm recovery

**LC-231 Monitoring Available** on the receiver requires fresh water level,
alarm and warning readings. A connection alone cannot establish
this. A failed read or disconnect invalidates the affected readings.
If polling stalls, each reading expires after twice its polling interval
plus five seconds (9 seconds for level and 65 seconds for conditions by
default). An unknown alarm state provides no assurance that the alarm cleared.

Use the [Home Assistant State changed trigger](https://www.home-assistant.io/triggers/state/)
with `to: "on"` and no `from` for **Alarm** and **Warning**. This includes
recovery from `unknown` or `unavailable`. A condition can arrive before
the other readings make monitoring available. Track loss of monitoring
separately.

An alarm can appear and clear entirely between polls. The receiver checks
the controller's history for these events. It accepts a scan only when
all expected IDs are present and the metadata is stable. The first valid
scan establishes a baseline without announcing old events.

- **Alarm Occurrences** and **Warning Occurrences** count new appearances
  since that baseline. Clearances do not increment the counters.
- **Controller Event** publishes one new record per second in chronological
  order after Home Assistant completes its initial API synchronization. It
  has no value before the first new record. The format is
  `id,condition,code,source,device,local_epoch_seconds,detail`. Conditions
  1/2 mean alarm appeared/cleared and 3/4 mean warning appeared/cleared.
  The [event log](docs/protocol.md#event-log) explains the local clock.
- **Latest Controller Event ID**, **Last Alarm** and **Last Warning** describe
  the last complete scan. Optional **Event History Page 1** through **8**
  provide up to five records each, newest first, separated by `|`.
- **Event History Status** shows scan progress. An incomplete scan is
  retried after 30 seconds by default. **Event History Gaps** increases
  when the 40-slot ring cannot cover the backlog or an ID jump looks
  like a reset. Missing events cannot be reconstructed.

The receiver saves counters and read and publication positions in ESPHome
preferences keyed by BLE address on the M5 or GENIbus unit address on
the ESP-07. Two controllers can share a GENIbus address, so a replacement
at the same address can inherit the previous history checkpoint.
Writes are buffered and the API does
not acknowledge automation delivery. Deduplicate by controller, event ID
and timestamp, and reconcile counts after outages. History can describe
an earlier incident even when the live state is clear.

### Product and pump readings

Both receivers retain the full **Product Type**, **Product Number**,
**Application Software**, **Motor Control Software** and **BLE Software**
strings from GENIbus.

Both receivers also read **Board Name**, **Operating System**, **GENIpro
Version**, **GSC Identifier**, **GBP Version** and **GENI Profile Version**
once per connection. These diagnostics are enabled by default on the
Grundfos LC-231 device. The Python dump includes the same six
[Class 7 strings](docs/protocol.md#string-id-coverage).

The following five diagnostics depend on the receiver.

| Diagnostic | M5 BLE source | ESP-07 UART source |
| --- | --- | --- |
| Manufacturer | Device Information `2A29` | Fixed `Grundfos Holding A/S` after discovery |
| Model Number | Device Information `2A24` | First 20 ASCII characters of Product Type |
| Software Revision | Device Information `2A28` | Version after the eight-digit part number in BLE Software |
| Hardware Revision | Device Information `2A27` | Unavailable |
| Firmware Revision | Device Information `2A26` | Unavailable |

The five M5 diagnostics in the table are disabled by default. The three UART
diagnostics in the table reuse discovery and existing reads. They are
enabled by default. The two derived values
match one controller's [BLE identity strings](docs/protocol.md#device-information).

The product header gives the GENI unit address, family, type and version,
production year and week, and serial number. The serial number stays in
the existing text entity to preserve every digit.

**Controller Power Ups** counts controller power-ups. It advanced once
across a verified power interruption and stayed unchanged when either pump
started. Whether other reset types also increment it is unknown.

**System Power** sums the two live motor readings. **Pump Runtime Difference**
is Pump 1 lifetime minutes minus Pump 2 lifetime minutes. A small difference
is consistent with runtime balancing, but the alternation rule is unknown.
Each pump exposes three lifetime averages when the denominator is nonzero.

| Reading | Calculation |
| --- | --- |
| Mean Run Duration | Runtime in seconds / starts |
| Mean Running Power | Energy in joules / runtime in seconds |
| Energy per Start | Energy in watt-hours / starts |

**Mains Phase-to-Phase Voltage Copy** repeats the line-to-line estimate
on the observed three-phase connection with neutral. Both fields equal
the phase-to-neutral value multiplied by √3. They cannot show imbalance
between phases.

### Reading the diagnostic names

| Prefix | Meaning | Example |
| --- | --- | --- |
| `?` | A proposed interpretation that still needs confirmation | `? Pump 2 Stop Level` |
| `!` | A field or fragment whose meaning is unknown | `! RTC Byte 8` |
| `Raw` | Hexadecimal bytes for comparison with decoded readings | `Raw 570001 Energy` |

The six-digit numbers identify objects in the [protocol reference](docs/protocol.md).
`Raw` describes how the receiver displays the bytes. For example,
**Raw 570001 Energy** contains three energy counters, three power readings
and a possible pump count. **Raw 5A0003 Level Status Flags** contains
bytes 4–12, including the level status and both pump running flags.
During startup, the level status can read `05`, which makes **Water Above
Stop Level** temporarily unknown. The pump running flags remain available.
Keep provisional readings out of control decisions.

The receiver exposes the clock's weekday and season interpretations by
default. The corresponding numeric codes (bytes 10 and 11) are optional
diagnostics. The two enabled `Raw` records, `5E0002` and `5E0003`, may
contain panel access codes. Keep these records and their exports private.

### Energy and evidence checks

**System Energy**, **Pump 1 Energy** and **Pump 2 Energy** are cumulative
kWh readings. For a combined total, use System Energy alone or sum the
two pumps. Adding all three would count the same energy twice. These are
new entities so that old temperature statistics stay separate. The three
former temperature readings came from partial reads of these energy counters.

**System Power (Energy Record)**, **Pump 1 Power (Energy Record)** and
**Pump 2 Power (Energy Record)** report active power in watts. The controller
returns all three in one read of `570001` alongside the cumulative energy
counters. For faster updates use **System Power**, **Pump 1 Live Power**
and **Pump 2 Live Power**.
While live power is positive, the receiver requests an extra `570001`
sample at most once every ten seconds. **Run Power Evidence** retains
the latest comparison even after the pumps stop. Sequential reads can
differ slightly as the load changes.

The receiver tests the relationships described in the
[protocol reference](docs/protocol.md) using normal read-only polling.

- Inside **LC-231 Evidence Checks**, the symbols report test results.
  `?` means untested, `+` means agreement so far and `!` marks a
  disagreement since boot.
- **LC-231 Last Counterexample** shows the object ID, check and hex payload
  for the most recent check to fail for the first time. It has no initial value.
- **RTC Weekday Evidence** tracks byte 10 by weekday, Monday through Sunday.
  `-` means unseen, `0` or `1` is the observed value and `!` marks conflicting
  or unexpected values. The predicted pattern is `1111100`.

| Checks | Comparison |
| --- | --- |
| `energy` | Valid counters and system energy equal to both pumps combined |
| `clock` | Valid calendar and ISO weekday, expected zero bytes and clock-setting fraction in range when available |
| `weekday`, `season` | RTC bytes 10 and 11 against the calendar and configured daylight-saving schedule |
| `voltage` | Both phase-to-phase fields agree, with a √3 check for mains code 3 |
| `CIO1`, `limit1`, `limit2` | Reported input configuration bytes against the configured CIO1 range and codes |
| `motor1`, `motor2` | Each motor protection record against its longer counterpart |
| `counter1`, `counter2` | Controller Power Ups against its copy in each pump record |
| `service` | Both possible service intervals in hours against the corresponding values in minutes |

Agreement supports a relationship without proving what the fields mean.
The summaries survive link reconnects and reset when the receiver reboots.
Enable the relevant raw diagnostics in Home Assistant if you want to retain
their history. Retention depends on your recorder settings.

### Using Grundfos GO

The UART receiver leaves Bluetooth available. The controller accepts one BLE
connection at a time. On the M5, turn **LC-231 BLE Client**
off and wait for **LC-231 Connected** to turn off before opening Grundfos GO.
Disconnect the app, then turn the switch on. The receiver reconnects when it
sees the controller advertising. If needed, briefly press the controller's
Bluetooth button. **LC-231 Protocol Status** shows `Ready` when polling resumes.
The switch starts enabled after a receiver reboot. It controls the receiver's
entire Bluetooth interface, including any other BLE clients added to the same
configuration. Ethernet stays connected. The switch cannot change pump operation.

### Optional boot diagnostics

Boot log replay is off by default. To enable it, set
`lc231_boot_log_replay: true` under `substitutions` in the
[BLE dashboard stub](dashboard/open-lc-231-ble.yaml) or the local BLE configuration.

The `esphome-lib` boot log module reserves 2 KiB of RAM. Open the network logs
and press **Replay Boot Logs** to see saved warnings and errors. The first
press stops capture. The saved messages remain available until reboot. Keep
logs private because they can contain device identifiers.

### Offline tests

The [frame reader test](tests/geni_frame_test.cpp) checks BLE and UART
addressing, discovery timing, CRC and stream reassembly using synthetic
packets. The [polling test](tests/geni_poll_test.cpp) checks
request ordering, interrupted history scans and timer wraparound. The
[observation tests](tests/observations_test.cpp) cover energy, calendar
calculations and evidence retention. The [history tests](tests/history_test.cpp)
cover baselines, missing and duplicate records, overflow, replay and ID
rollover. The [link recovery test](tests/link_recovery_test.cpp) checks
retry limits, repeated disconnect callbacks, manual cancellation and
timer rollover. Run from the repository root with a
C++20 compiler and ESPHome installed in the active Python environment.

```sh
esphome_include=$(python -c 'from pathlib import Path; import esphome; print(Path(esphome.__file__).resolve().parent.parent)')
test_dir=$(mktemp -d)
for test in geni_frame geni_poll observations history link_recovery; do
  c++ -std=c++20 -I. -isystem "$esphome_include" "tests/${test}_test.cpp" -o "$test_dir/$test" &&
    "$test_dir/$test" || exit 1
done
python -m unittest discover -s tests -v
```

## Documentation

- [Protocol reference](docs/protocol.md) covers BLE and UART, frame format, CRC,
  discovery and pairing, transaction sequencing, object layouts, evidence
  labels, and source material.

## Safety

The current public scope is read-only. An LC 231 can control pumps and alarms in wastewater or tank applications; guessed writes or replayed commands can have physical consequences. Protocol similarity alone is not sufficient evidence for control behavior.

Product names are used only to identify compatibility and source material.

## License

Original project code and documentation use the [MIT License](LICENSE).
The grant applies to rights held by the copyright holder, where copyright applies;
it does not claim third-party rights or guarantee that every AI-assisted
fragment is independently copyrightable. Third-party material and dependencies
retain their own licenses.
