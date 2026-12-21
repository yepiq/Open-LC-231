# LC-231 GENIbus Read Protocol

This document describes the Bluetooth and UART transports, frame format, and known
read-only data objects of the Grundfos LC-231. It is intended to contain the
information needed to implement an independent read client.

No write or pump-control operation is documented or supported.

## Evidence Labels

Every semantic interpretation uses one of these labels:

| Label | Meaning |
| --- | --- |
| **Confirmed** | The byte layout and field meaning are established for the LC-231. |
| **Hypothesis** | The interpretation is plausible but not proven on the LC-231. The reason for the hypothesis is stated next to it. |
| **Unknown** | The bytes or object exist, but no semantic meaning is assigned. |

Structural facts such as lengths, endianness, and checksums can be confirmed
without knowing every field's meaning. Unknown fields must be retained as raw
bytes and must not be silently discarded or guessed.

## Byte and Value Conventions

- Offsets are zero-based and relative to the object's data bytes, after the
  Class `0x0A` response envelope.
- Multi-byte integers and IEEE-754 `float32` and `float64` values are big-endian.
- `u8`, `u16`, and `u32` mean unsigned integers of 1, 2, and 4 bytes.
- Object IDs are written as six hexadecimal digits. The first byte is the data
  ID and the final two bytes are the SubID.
- Hexadecimal values are shown without separators when they represent one
  field, for example `0201`.

## Protocol Terminology

GENIbus, short for Grundfos Electronics Network Intercommunications bus, is
Grundfos's pump-data communication protocol. The LC-231 carries GENI frames
over BLE characteristic writes and notifications and over a dedicated UART
on the internal CIM connector. Both use the same frame format and CRC.

Within a GENI frame, the application protocol data unit (APDU) is the
application-level payload after the destination and source addresses.

## BLE Transport

### Discovery, Pairing, and Reconnection

**Confirmed**

The controller must be advertising before a new client can discover it. Its
advertisement identifies Grundfos service UUID `0xFE5D` as a service-data UUID;
it was not present in the advertisement's service-UUID list. A paired, bonded
connection is required before bidirectional vendor-protocol traffic succeeds.

A client should use this discovery procedure:

1. scan for advertisements carrying service data under `0xFE5D`;
2. if exactly one is present, retain the scanner's device object or
   platform-specific identifier;
3. if several are present, require an exact configured name or explicit user
   selection rather than choosing the first Grundfos device;
4. if none is present, ask the user to press the controller's Bluetooth button
   and scan again;
5. connect and request pairing/bonding, then retain the bond for later
   reconnects.

The advertised name can be installation-specific and must not be assumed to be
the model name.

The controller accepts only one BLE-central connection at a time. Grundfos GO
or any other BLE client must disconnect before another client connects.

The LC 231 installation and operating instructions distinguish two button
actions. Holding the connect button for 15 seconds enables or disables
Bluetooth. With Bluetooth enabled, a short press starts the connection process,
and the blue LED flashes until a device connects. The instructions do not state
a separate advertising timeout.

An existing bond can be restored without another button press while the
controller is advertising. If reconnecting through a saved address or
platform identifier fails, scan for `0xFE5D` and connect using the device
object returned by the current scan. This is a BLE discovery recovery step,
unrelated to the LC-231 GENI address or object protocol.

### Endpoint

**Confirmed**

- Protocol traffic uses characteristic
  `859cffd1-036e-432a-aa28-1a0085b87ba9`.
- The client writes requests to this characteristic and receives replies as
  notifications from the same characteristic.
- The characteristic exposes `read`, `notify`, and
  `write-without-response` properties on that characteristic. Protocol reads
  use writes followed by notifications; the GATT `read` property does not
  replace that exchange.
- GATT handles are not stable protocol identifiers. Resolve the characteristic
  by UUID after service discovery on every connection.

The confirmed session order is:

1. discover and connect to the selected controller;
2. establish or restore the BLE bond;
3. discover GATT services and resolve the vendor characteristic by UUID;
4. enable notifications and wait for subscription completion;
5. send serialized protocol requests and receive notification replies;
6. disable notifications and disconnect cleanly.

Requests must not be sent before notification subscription is active, because
replies are delivered on that notification path.

No additional vendor initialization exchange is required for the mapped
Class `0x0A` status reads. The minimal path is:

```text
paired connection -> resolve characteristic -> enable notifications
                  -> send one Class 0x0A read -> receive its reply
```

Generic Access and Device Information Service reads are optional and
independent. The grouped discovery queries described later are also not a
prerequisite for Class `0x0A` reads, and the Grundfos GO clock updates are not
a communication handshake.

### Device Information

The BLE Device Information Service (`180A`) exposes five identity strings
independently of the GENIbus service. On the observed LC-231, the Model
Number (`2A24`) equals the first 20 ASCII characters of Class `07` string
`01`. The Software Revision (`2A28`) equals the `V` and dotted version
following eight decimal digits in string `3A` (BLE Software).

The UART receiver uses these formatting rules for display and preserves
the full GENIbus strings. Their applicability to other variants remains
a **Hypothesis**.

On this controller, none of the 256 [Class 7 IDs](#class-0x07-string-reads)
returned an exact match for any of the five BLE values. String `0x13` was
empty. The only occurrence of the manufacturer's name was the literal
`grundfos no` in `0x06`. UART uses the constant `Grundfos Holding A/S`.
GENIbus equivalents for Manufacturer (`2A29`), Hardware Revision (`2A27`)
and Firmware Revision (`2A26`) remain **Unknown**.

### ATT Chunks and GENI Stream Reassembly

**Confirmed**

ATT writes and notifications are byte-stream fragments, not protocol-message
boundaries:

- one GENI frame can span several ATT chunks;
- one ATT notification can contain the end of one frame and the start or all
  of another frame;
- outbound GENI frames longer than the available ATT write payload can be sent
  as consecutive characteristic writes;
- `LEN` and CRC describe the complete GENI frame and must not be recalculated
  for individual ATT chunks.

Chunks belonging to one frame must remain contiguous and must not be
interleaved with another request.

A stream parser should retain incomplete bytes between callbacks, find a known
start byte, read `LEN`, wait for `LEN + 4` total bytes, emit that complete
frame, and continue parsing any remaining bytes. Length and CRC validation are
still mandatory after reassembly; finding a plausible start byte is not enough
to accept a frame.

## UART Transport

### Connector and signaling

**Confirmed on one LC-231.** The internal CIM slot carries a full-duplex
serial link at 9600 baud, 8 data bits, no parity and 1 stop bit. The diagram
shows the project numbering when looking into the controller connector
with the locating screw on the left.

```text
          10   8   6   4   2
           9   7   5   3   1
```

| LC pin | Function at the controller | ESP-07 Serial WiFi v1.0 carrier |
| --- | --- | --- |
| 5 | Receive | TX, UART0 GPIO1 |
| 7 | Transmit | RX, UART0 GPIO3 |
| 10 | Signal reference | GND |
| 2 | Approximately 5 V observed | Carrier supply input |

These are functional observations on the carrier. The bare ESP-07 has
different supply requirements. The electrical ratings, isolation, available
current and 5 V tolerance of the LC input are **Unknown**. The carrier TX
idled near 4.94 V and the unconnected LC input near 3.3 V. Successful reads
do not establish long-term electrical compatibility. The remaining pins
are unnecessary for the observed reads and their roles are **Unknown**.
The firmware disables serial logging, but the ESP8266 ROM can still send
boot bytes on TX.

### Discovery and direct reads

The UART client assumes one controller on a dedicated link. Use master
address `01`. After startup drain incoming bytes and send this connection
request to `fe`, including the two CRC bytes.

```text
27 0e fe 01 00 02 02 03 04 02 2e 2f 02 02 94 95 a2 aa
```

The [GENIbus specification, section 3.4, figure 7](https://cdck-file-uploads-us1.s3.dualstack.us-west-2.amazonaws.com/inductiveautomation/original/3X/6/d/6d6007fbb21331ffcea0c7d7c61949cf4fd30af4.pdf#page=9)
describes a 3–43 ms reply delay and suppression of discovery replies for
20 seconds after an individually addressed poll. The ESPHome client waits
2 seconds after setup and 100 ms of RX silence, allows 1 second for discovery
and retries after 21 seconds. These are client timings. The specification
does not define the electrical interface of the LC-231 slot.

Accept an 18-byte reply with a valid CRC and this shape. Each placeholder
occupies one byte except the two-byte CRC.

```text
24 0e 01 <unit> 00 02 <buffer> <mode> 04 02 <unit> <group> 02 02 30 02 <crc>
```

Both unit bytes must agree. The client accepts unit addresses `20`–`e7` and
requires family `30` (48 decimal) and type `02`. Only address `e7` is confirmed
on an LC-231. Send subsequent GETs to the discovered unit. Two confirmed
requests for unit `e7` are shown below.

```text
Product type             27 05 e7 01 07 01 01 3e 02
Water level, pump states 27 07 e7 01 0a 03 5a 00 03 39 c0
```

**Confirmed** on UART are discovery, direct product reads, level and pump
state, active conditions and a complete event history scan. Direct reads
also work while a BLE client polls the same controller. The UART receiver
uses the common object map and polling schedule. Field interpretations
and compatibility limits below apply to the observed controller. A successful
scan does not establish every field's meaning or behavior during faults.

## Shared GENI Frames

### Frame Format

**Confirmed**

```text
offset  size  field
0       1     start byte
1       1     LEN
2       1     destination address
3       1     source address
4       LEN-2 APDU
2+LEN   2     CRC, big-endian
```

`LEN` counts the destination, source, and APDU bytes. It does not count the
start byte, the `LEN` byte itself, or the two CRC bytes. A complete frame is
therefore `LEN + 4` bytes.

| Start byte | Status | Meaning |
| --- | --- | --- |
| `0x27` | **Confirmed** | Client request |
| `0x24` | **Confirmed** | Controller reply |
| `0x26` | **Unknown** | `christoph2/GENIBus` identifies it as a GENI message frame; its LC-231 use is not mapped |

Confirmed read-request addressing:

| Direction | Destination | Source | Status |
| --- | --- | --- | --- |
| BLE direct request | `0xE7` | `0xF8` | **Confirmed** |
| BLE broadcast request | `0xFF` | `0xF8` | **Confirmed** |
| BLE reply | `0xF8` | `0xE7` | **Confirmed** |
| UART discovery | `0xFE` | `0x01` | **Confirmed** |
| UART direct request | discovered unit | `0x01` | **Confirmed** for `0xE7` |
| UART reply | `0x01` | discovered unit | **Confirmed** for `0xE7` |

### CRC

**Confirmed**

```text
algorithm family: CRC-16/CCITT
polynomial:       0x1021
initial value:    0xFFFF
final XOR:        0xFFFF
reflected:        no
input bytes:      LEN through the final APDU byte
wire order:       high byte, then low byte
```

For a complete frame, the CRC input is `frame[1:-2]`.

## Request/Reply Transaction Rules

**Confirmed**

Keep one outstanding logical request per link.

1. discard or separately log complete, unassociated frames already waiting in
   the receive queue;
2. write one complete request, using consecutive ATT chunks if needed on BLE;
3. wait for a complete reply frame;
4. require reply start `0x24`, the destination and source for that link,
   a valid CRC and the expected APDU class and structural shape;
5. only after accepting the reply, issue the next request.

This serialization is required because ordinary Class `0x0A` replies do not
repeat the requested object ID, successful Class `0x07` replies omit the string
ID, and grouped replies do not repeat selector IDs. Timing alone is not a
sufficient association rule. Unexpected but valid frames should remain
unassociated rather than being decoded as the current request's response.

The ESPHome receiver allows two seconds for a reply and normally waits
50 ms after a successful exchange. Identification continuations take
priority with no added delay on BLE and 5 ms on UART. After three
unanswered requests it re-establishes the link. A recognized negative
acknowledgement counts as a reply.

### Minimal BLE Read-Client Algorithm

The following is sufficient for ordinary mapped object reads:

```text
device = scan for one selected FE5D advertiser
link = connect and establish or restore bond
characteristic = resolve 859cffd1-036e-432a-aa28-1a0085b87ba9
enable notifications on characteristic

for each object_id:
    apdu = 0a 03 + object_id
    request = frame(27, destination=e7, source=f8, apdu)
    write request, split into contiguous ATT chunks if required

    repeat until timeout:
        feed notification bytes into the LEN-based stream parser
        for each complete frame:
            validate length, CRC, 24/f8/e7 direction, and Class 0a
            accept only the expected response envelope or a known short response
            otherwise preserve the frame as unassociated

disable notifications and disconnect
```

For a normal response, validate the expected object type, version, and data
length before applying any object-specific decoder. On timeout or structural
mismatch, fail that read; do not reuse the last value as though it were a fresh
controller response.

## Class 0x0A Object Reads

### Request APDU

**Confirmed**

Read requests use this APDU:

```text
0a 03 <object_id:3>
```

| APDU field | Meaning |
| --- | --- |
| `0x0A` | Data-object class |
| `0x03` | GET with three data bytes |
| next 3 bytes | Object ID |

Complete request template:

```text
27 07 <destination> f8 0a 03 <object_id:3> <crc:2>
```

Known vectors:

```text
Pump 1 aggregate, destination e7: 27 07 e7 f8 0a 03 5d 00 01 45 4c
Pump 2 aggregate, destination e7: 27 07 e7 f8 0a 03 5d 00 02 75 2f
```

### Reply APDU and Object Envelope

**Confirmed**

A normal sequential read reply begins with Class `0x0A` followed by the Class
payload length:

```text
0a <payload_len> <payload...>
```

The low six bits following the class give the byte count. The upper two
bits select the operation on requests and carry the acknowledgement on
replies. For example, `0a 23` acknowledges success with 35 payload bytes.

The [GENIbus Class 10 description](https://github.com/83noit/grundfos-ble/blob/main/docs/protocol.md)
gives the following seven-byte envelope, consistent with the LC-231 frames.

```text
offset  size  field
0       1     Class 10 status, 0 for successful reads
1       2     object type
3       1     object version
4       3     big-endian data length (u24)
7       n     object data
```

For the supported single-frame objects, the top two size bytes are zero
and the class payload length is `7 + data_length`. The segmented product
bundle below declares its full size in the first reply.

The reply does not repeat the requested object ID. A client must therefore:

1. send only one object request at a time;
2. require the controller source and client destination for the active link;
3. validate frame length and CRC;
4. match the expected object type, version, and data length before decoding.

Some objects use a variable data length. Those objects are identified
explicitly below and must not be matched by timing alone.

### Non-success Responses

The two observed short replies match the acknowledgement model in the
[ALPHA HWR protocol findings](https://github.com/eman/alpha-hwr/blob/main/docs/protocol/bench_findings.md)
and [its APDU notes](https://github.com/eman/alpha-hwr/blob/main/CHANGELOG.md).

| Reply | Interpretation |
| --- | --- |
| `0a 81 4d` | Unknown data item. The low six bits give length 1 and `4d` identifies the unsupported data ID. |
| `0a 01 04` | Acknowledged request with object status 4, operation failed. |

The related protocol also uses `0a 01 02` for a busy device. That status
remains a **Hypothesis** on the LC-231.

The receiver distinguishes these replies from timeouts. Neither a negative
reply nor an incomplete response can establish a clear alarm state.

## Class 0x07 String Reads

Class `0x07` provides individual product-information strings. These reads are
structurally separate from Class `0x0A` objects.

### Request and Reply

**Confirmed**

The string GET uses this request APDU

```text
07 01 <string_id>
```

The successful string reply APDU is

```text
07 <encoded_length> <utf8_bytes> 00
```

`encoded_length` counts bytes including the terminating NUL. The frame CRC
and stream-reassembly rules are the same as for Class `0x0A` reads.

| Reply APDU | Meaning |
| --- | --- |
| `07 01 00` | Successful read of an empty string |
| `07 81 <string_id>` | Unknown data item. The low six bits of `81` give length 1. Check the echoed ID against the request. |

Successful replies omit the ID. Keep one string request outstanding.
After a timeout, a late reply can be mistaken for the next string.
Reconnecting before continuing a string survey avoids this ambiguity.

The BLE clients in this project use broadcast destination `0xFF`. Direct BLE
reads to `0xE7` also returned byte-identical replies for IDs `01`, `08`, `09`,
`11`, `32`, `34` and `3A`. UART uses the discovered unit address. Direct UART
reads are confirmed for IDs `01`, `08`, `0A` and `32`.

Confirmed BLE request vectors for string ID `0x01`

```text
broadcast   27 05 ff f8 07 01 01 54 4f
direct      27 05 e7 f8 07 01 01 52 38
```

### String ID coverage

**Confirmed** on one LC-231 over BLE using broadcast GETs. Of the 256
one-byte IDs, `0x00` through `0x67` returned 21 populated strings and 83
empty strings. All IDs from `0x68` through `0xFF` returned the unknown-item
reply. The table lists every populated ID. The clients normally request
only a subset. Support on other firmware versions is **Unknown**.

| String ID | Purpose | Status |
| ---: | --- | --- |
| `0x01` | Product type | **Confirmed** |
| `0x02` | Board name | **Confirmed** on BLE as `RX651 Board`. Board revision **Unknown**. |
| `0x03` | Operating system description | **Confirmed**. Identifies GF RTOS running under ThreadX. |
| `0x04` | Date in `Mon DD YYYY` format | **Unknown** what the date represents |
| `0x05` | GENIpro version | **Confirmed** by the `GENIpro V` prefix |
| `0x06` | Literal `grundfos no` | **Unknown** |
| `0x07` | Literal `extra info` | **Unknown** |
| `0x08` | Product number | **Confirmed** |
| `0x09` | Serial number | **Confirmed** |
| `0x0A` | Production code | **Confirmed** |
| `0x11` | Installation/system name | **Confirmed** |
| `0x14` | GSC version identifier | Identifier **Confirmed**. Exact version scope **Unknown**. |
| `0x15` | GSC identifier | **Confirmed** prefix `48_2_GSC_` matches the unit family and type. File naming rules **Unknown**. |
| `0x32` | Application software version | **Confirmed** |
| `0x34` | Motor-control software version | **Confirmed** |
| `0x3A` | BLE software version | **Confirmed** |
| `0x3C` | GBP version | **Confirmed** prefix `GBP_V`. Scope **Unknown**. |
| `0x3D` | GENI profile version | **Confirmed** prefix `GeniProfileV` |
| `0x62`, `0x63` | Two 39-byte identifiers | **Confirmed** embedded product and serial numbers. Treat as private. |
| `0x64` | 33-byte identifier | **Confirmed** match to product bundle field 4. Treat as private. |

In both `0x62` and `0x63`, bytes 0–7 match the product number, bytes 17–20
match the production code and bytes 23–30 match the serial number. Offsets
are zero-based and inclusive. The two values differ only within bytes 10–14
on the observed unit. Their respective purposes remain **Unknown**.

Grundfos uses GSC for a Standard Configuration data file. The `GSC_V...`
shape identifies string `0x14` with that configuration system, but it is
**Unknown** whether the version describes the file format, the applied
configuration schema, or another GSC layer.

## Segmented Product-Identification Object

Object `59000f` is a Type `0x0105`, version 3 product-information bundle with a
declared data length of 123 bytes. It uses this three-request sequence:

```text
59000f  head, including the declared total length and first data chunk
590010  first continuation chunk
590011  second continuation chunk
```

The confirmed BLE request vectors follow. UART addresses all three requests
to the discovered unit and recalculates the CRC with source `01`.

```text
head, broadcast destination:       27 07 ff f8 0a 03 59 00 0f dc 94
continuation 1, service address:   27 07 e7 f8 0a 03 59 00 10 9b 9c
continuation 2, service address:   27 07 e7 f8 0a 03 59 00 11 8b bd
```

The corresponding reply APDUs are:

```text
0a 35 00 0105 03 00007b <46 data bytes>
0a 35 00 <52 data bytes>
0a 1a 00 <25 data bytes>
```

The first reply retains the ordinary object-envelope fields, but its `0x7b`
data-length value declares the complete 123-byte object rather than the 46
bytes present in that reply. Each continuation begins with a single `00`
marker instead of another object envelope. The chunks reassemble as
`46 + 52 + 25 = 123` bytes. The continuation requests must be made as one
sequence after the head.

The client-side state machine is:

```text
send 59000f -> accept head -> send 590010 -> accept chunk 1
             -> send 590011 -> accept chunk 2 -> validate 123-byte total
```

No ordinary inter-request pause or unrelated query is inserted inside this
sequence. The continuation replies do not carry their requested object IDs, so
they must be accepted only in this state. After a timeout, validation failure,
or disconnect, discard all partial data and restart from `59000f` on a new
sequence.

The dependency of `590010` and `590011` on the preceding `59000f` head is
confirmed. Whether `59000f` itself can be the first application request on a
new connection is **Unknown**. Ordinary Class `0x0A` status reads require no
application-level preamble.

**Confirmed structural layout after reassembly:**

```text
offset  size      meaning
0       1         GENI unit address
1       1         production year within century
2       1         production week
3       1         unit family
4       1         unit type
5       1         unit version
6       4         serial number, u32
10      variable  six big-endian u16-length-prefixed, NUL-terminated strings
end     1         unidentified trailing byte; value 00
```

The header is **Confirmed** for the observed product. Byte 0 matches the
service address and Class `0x04` selector `0x2E`. Format bytes 1 and 2 as two
decimal digits each to reproduce Class `0x07` string `0x0A`. Consumers assume
the 2000s for the four-digit year. Bytes 3–5 reproduce Class `0x02` selectors
`0x94`–`0x96`. Render the serial as eight decimal digits including leading
zeros to match string `0x09`.

The length of each string includes its terminating NUL. Treat the bundle
as private. The following byte matches are **Confirmed** on one controller.
Offsets exclude the NUL and start at zero. The meanings of fields 4–6
remain **Unknown**.

| Field | Matching Class `0x07` value |
| ---: | --- |
| 1 | `0x01` product type |
| 2 | `0x32` application software version |
| 3 | `0x08` product number |
| 4 | Entire `0x64` string |
| 5 | `0x62` bytes 10–14 |
| 6 | `0x62` and `0x63` bytes 36–38, including a leading space |

## Grouped Data-Item Reads

Packed data-item reads use Classes `0x02`, `0x04`, `0x05`, `0x0B`, `0x0E`,
and `0x0F`. These exchanges are structurally different from Class `0x0A`
objects.

**Confirmed request-group structure:**

```text
<class> <control_and_count> <selector_id:count>
```

The low six bits of `control_and_count` give the number of one-byte selector
IDs. The high two bits select GET (`0x00`) or INFO (`0xC0`) in the observed
requests. A single APDU can concatenate groups from several classes.

INFO returns descriptors. For example, `0e c1 1e` returns `83 6c 00 00`.
The unit index `0x6C` (108) agrees with the Unix-time index in section 9.7
of the LC Modbus profile. Only a GET for this selector yields a clock value.
The Modbus scaling feature itself is restricted to the LC 2X2.

**Confirmed reply-group structure:**

```text
<class> <data_byte_length> <packed_data:data_byte_length>
```

Reply groups occur in the same class order as their request groups. In the
mapped exchanges, each item in a group has a fixed width, so the raw value for
a selector can be recovered by dividing the returned byte length by the
requested selector count. Signedness, scaling, and units remain unknown unless
identified separately.

For example, the regular aggregate query contains these groups:

| Class | Selectors | Bytes per item | Identified meaning |
| ---: | --- | ---: | --- |
| `0x05` | `39` | 1 | **Unknown** |
| `0x0E` | `1e` | 4 | Controller local clock seconds, **Confirmed** |
| `0x02` | `94 95 96` | 1 | Unit family, unit type, unit version, **Confirmed** |
| `0x0B` | `41 5f` | 2 | **Unknown** |
| `0x0F` | `05 14 16 17` | 4 | **Unknown** |

Its complete 27-byte GENI request is:

```text
27 17 ff f8 05 01 39 0e 01 1e 02 03 94 95 96
               0b 02 41 5f 0f 04 05 14 16 17 18 bb
```

The matching reply APDU has the following structural template:

```text
05 01 <1 byte>
0e 04 <4 bytes>
02 03 <3 bytes>
0b 04 <4 bytes>
0f 10 <16 bytes>
```

To associate such a reply, require the same number and order of class groups as
the request. For each group, require that `data_byte_length` divides evenly by
the requested selector count before pairing fixed-width values with selectors.
If either condition fails, preserve the reply as raw data instead of guessing
its layout.

Class `0x02` selectors `0x94`-`0x96` carry unit-family, unit-type, and
unit-version metadata respectively.

Class `0x0E` selector `0x1E` encodes the controller's local wall-clock time as
seconds using the Unix epoch calendar. The scalar is already local time; a
client must use timezone-neutral calendar conversion rather than apply the
host's timezone offset. Behavior across timezone or daylight-saving changes is
**Unknown**.

Object `5e0065` provides the corresponding extended standard/calendar
representation; its layout is documented under Clock Objects.

These classes are not required for the mapped Class `0x0A` status reads. A
client must preserve still-unknown selectors numerically rather than expose
them under guessed names.

## Object Index

The type and version columns describe the confirmed response-envelope
signature.

| Object | Type | Version | Data bytes | Coverage | Purpose |
| --- | ---: | ---: | ---: | --- | --- |
| `560000` | `0x00E4` | 1 | 6 | **Confirmed** | Current Pump 1 and Pump 2 control selections |
| `580000` | `0x023A` | 1 | 2 in normal state | Empty state **Confirmed**; nonzero layout **Hypothesis** | Active alarms |
| `58000b` | `0x023A` | 1 | 2 in normal state | Empty state **Confirmed**; nonzero layout **Hypothesis** | Active warnings |
| `520c00` | `0x00F5` | 2 | 21 | Two measurements **Confirmed**; remainder **Unknown** | CIO1 analog level-input status |
| `520c01`-`520c07` | `0x00D3` | 1 | 1 | Zero/inactive state **Confirmed** | Other terminal logic states |
| `5a0003` | `0x0109` | 1 | 13 | Some fields **Confirmed**; remainder **Unknown** | Water level and pump state |
| `5d0000` | `0x00F7` | 1 | 12 | **Confirmed** | Controller power-ups and runtime |
| `5d0001` | `0x00F8` | 2 | 28 | **Confirmed** | Pump 1 aggregate counters |
| `5d0002` | `0x00F8` | 2 | 28 | **Confirmed** | Pump 2 aggregate counters |
| `5d0051` | `0x0160` | 1 | 12 | **Confirmed** | Pump 1 today/yesterday counters |
| `5d0052` | `0x0160` | 1 | 12 | **Confirmed** | Pump 2 today/yesterday counters |
| `5d0093` | `0x0114` | 3 | 13 | **Confirmed** for mains code 3 | Mains-voltage status |
| `5d00d3` | `0x0111` | 3 | 12 | **Confirmed** | Pump 1 last-run electrical values |
| `5d00d4` | `0x0111` | 3 | 12 | **Confirmed** | Pump 2 last-run electrical values |
| `570001` | `0x00E8` | 1 | 38 | Power and energy **Confirmed**, pump count **Hypothesis** | System and pump power and cumulative energy |
| `570045` | `0x0100` | 2 | 41 | Some fields **Confirmed**; remainder **Unknown** | Pump 1 live electrical values |
| `570047` | `0x0268` | 1 | 8 | One field **Confirmed**; remainder **Unknown** | Pump 1 live power factor |
| `570085` | `0x0100` | 2 | 41 | Some fields **Confirmed**; remainder **Unknown** | Pump 2 live electrical values |
| `570087` | `0x0268` | 1 | 8 | One field **Confirmed**; remainder **Unknown** | Pump 2 live power factor |

## Controller Status Objects

### `560000`: Current Pump Control Selections

```text
offset  size  type   meaning                    status
0       2     bytes  unidentified header        Unknown
2       2     bytes  Pump 1 control selection   Confirmed
4       2     bytes  Pump 2 control selection   Confirmed
```

Confirmed selection values for either pump:

| Value | Meaning |
| --- | --- |
| `0000` | Auto |
| `0201` | Off |
| `0205` | On |

The two slots are independent. This object reports the controller's current
selection; it does not define or imply a BLE control operation.

### `5a0003`: Water Level and Pump State

```text
offset  size  type     meaning                         status
0       4     float32  water level, metres             Confirmed
4       6     bytes    unidentified                    Unknown
10      1     u8       level status                    Partially Confirmed
11      1     bits     pump running flags              Partially Confirmed
12      1     u8       unidentified                    Unknown
```

The receiver's **Raw 5A0003 Level Status Flags** contains bytes 4–12.
Offsets 10 and 11 are the seventh and eighth bytes of that diagnostic.

| Offset 10 | Observed condition | Water Above Stop Level |
| --- | --- | --- |
| `00` | Water no longer above the stop level | False |
| `01` | Water above the stop level | True |
| `05` | Transient near startup of either pump | Unknown |

The meanings of `00` and `01` are **Confirmed**. Both clients preserve the
raw value and report an unknown above-stop state for other values. At startup,
offsets 10 and 11 have appeared as `05 00` before the Pump 2 running flag
and as `05 20` with the Pump 1 running flag already set.
Interpreting bit `0x01` as the above-stop condition in `05` remains a
**Hypothesis**.
The meaning of the extra bit `0x04` is **Unknown**. Decode the running
flags independently.

Confirmed flags at offset 11:

| Mask | Meaning | Status |
| ---: | --- | --- |
| `0x20` | Pump 1 running | **Confirmed** |
| `0x40` | Pump 2 running | **Confirmed** |
| all other bits | unidentified status flags | **Unknown** |

The two running bits are independent and may be set simultaneously.

### `520c00`: CIO1 Analog Level Input

This record reports the CIO1 analog-input status:

```text
offset  size  type     meaning                         status
0       4     bytes    assignment or unit codes        Unknown
4       4     float32  configured minimum, metres      Hypothesis
8       4     float32  configured maximum, metres      Hypothesis
12      4     float32  measured level, metres          Confirmed
16      4     float32  analog input current, mA        Confirmed
20      1     u8       unidentified                    Unknown
```

Bytes 0–11 match bytes 2–13 of `520800`, including the configured range.
This supports the two range interpretations. An input with a different scale,
especially a nonzero minimum, would help distinguish them from constants.

With a 4–20 mA input scaled to 0–5 m, the expected level in metres is
`(mA − 4) × 5 / 16`. The measured level here and in `5a0003` changes in
3.125 mm steps, equivalent to 0.01 mA. The readings are sequential and
can differ while the level changes. Other ranges may have different steps.

### `520c01`-`520c07`: Terminal Logic States

The remaining terminal-status objects are one-byte logic states:

| Object | Terminal |
| --- | --- |
| `520c01` | CIO2 |
| `520c02` | DI1 |
| `520c03` | DI2 |
| `520c04` | Relay 1 |
| `520c05` | Relay 2 |
| `520c06` | DIO1 |
| `520c07` | DIO2 |

The value `00` means inactive. The nonzero encoding is **Unknown**, so clients
must retain the raw byte in addition to any Boolean view.

### `520400`–`520407`: Possible Terminal Descriptors

The eight records have type `0x00D1`, version 1 and 45 data bytes each.
The `u16` at offset 0 and `u8` at offset 4 both match the final byte of
the requested object ID. Bytes 5 and 6 form pairs in the same order as
the `5208xx` assignments and `520cxx` status records.

| Objects | Byte 5 | Byte 6 | Candidate terminals |
| --- | --- | --- | --- |
| `520400`, `520401` | 0 | 0, 1 | CIO1, CIO2 |
| `520402`, `520403` | 2 | 0, 1 | DI1, DI2 |
| `520404`, `520405` | 5 | 0, 1 | Relay 1, Relay 2 |
| `520406`, `520407` | 4 | 0, 1 | DIO1, DIO2 |

**Hypothesis** — byte 5 identifies the terminal type and byte 6 numbers
channels within that type from zero. The Python client checks both indices
and both candidate fields before labeling a terminal. Bytes 2–3 and 7–44
remain **Unknown**.

### `5d0000`: Controller Runtime Counters

```text
offset  size  type  meaning                                      status
0       4     u32   controller power-ups                         Confirmed
4       4     u32   controller total-on time, seconds             Confirmed
8       4     u32   time with at least one pump running, seconds  Confirmed
```

Offset 0 advanced by one across a verified controller power interruption
while the receiver stayed powered. It stayed constant through separate
starts of both pumps. Whether a software reset also increments the count
is **Unknown**. A change alone cannot establish the cause of a restart.

Both pump records repeat the count at offset 20. The [ALPHA2 GO profile](https://github.com/83noit/grundfos-ble/blob/main/docs/protocol.md)
and [SCALA1 notes](https://github.com/tatutsa888/gofree/blob/main/docs/protocol.md)
also identify this field as power-ups. The three objects are read
sequentially, so a change between reads could produce a transient difference.

The total-on time at offset 4 can decrease across a power interruption.
The persistence interval is **Unknown**.

Offset 8 counts elapsed wall-clock time during which one or both pumps run. It
does not sum overlapping Pump 1 and Pump 2 runtimes.

### `5d0093`: Mains Voltage

```text
offset  size  type     meaning                         status
0       4     float32  phase-to-neutral voltage, V     Confirmed
4       4     float32  phase-to-phase voltage, V       Confirmed
8       4     float32  copy of phase-to-phase value     Confirmed for code 3
12      1     u8       mains-connection code            Confirmed for code 3
```

Code `3` means three phase with neutral. Other codes remain **Unknown**.
For code `3` both fields at offsets 4 and 8 equal
`float32(phase_to_neutral × float32(√3))` exactly across varying voltages.
The equality is **Confirmed**. The controller appears to derive a single
line-to-line estimate and repeat it. The two values cannot establish phase
balance. The calculation inside the controller and the role of offset 8
under other mains configurations remain **Unknown**.

### `580000` and `58000b`: Active Conditions

| Object | Confirmed role |
| --- | --- |
| `580000` | Active alarms in the normal, empty state |
| `58000b` | Active warnings in the normal, empty state |

Both return type `0x023A`, version 1. With no active condition, each returned
two data bytes `0000`.

**Hypothesis:** a nonzero response is a variable-length array of big-endian
`u16` condition codes. ALPHA HWR maps these same Object 88 SubIDs and type as
condition-code arrays, but the LC-231 nonzero encoding remains **Unknown**.
Until it is confirmed, condition codes must remain numeric.

The receiver treats any nonzero byte in a valid reply as a potential active
condition. Only `0000` clears it. An unrecognized all-zero length, timeout
or disconnect leaves the state unknown.

## Pump Counter Objects

### `5d0001` and `5d0002`: Aggregate Pump Counters

`5d0001` is Pump 1 and `5d0002` is Pump 2. Both use the same layout:

```text
offset  size  type  meaning                               status
0       4     u32   lifetime starts                       Confirmed
4       2     u16   starts in latest hour                 Confirmed
6       2     u16   starts in latest 24 hours             Confirmed
8       4     u32   lifetime runtime, seconds              Confirmed
12      4     u32   runtime in latest 24 hours, seconds    Confirmed
16      4     u32   latest runtime, seconds                Confirmed
20      4     u32   controller power-ups                   Confirmed, matches 5d0000 offset 0
24      4     u32   controller total-on time, seconds      Confirmed
```

### `5d0051` and `5d0052`: Today and Yesterday

`5d0051` is Pump 1 and `5d0052` is Pump 2. Both use the same confirmed layout:

```text
offset  size  type  meaning
0       2     u16   starts today
2       2     u16   starts yesterday
4       4     u32   runtime today, seconds
8       4     u32   runtime yesterday, seconds
```

## Pump Electrical Objects

### `570045` and `570085`: Live Voltage, Current, and Power

`570045` is Pump 1 and `570085` is Pump 2. Both use the same 41-byte layout:

```text
offset  size  type     meaning                   status
0       4     float32  live AC voltage, V         Confirmed
4       4     float32  unidentified               Unknown
8       4     float32  live motor current, A      Confirmed
12      4     float32  live active power, W       Confirmed
16      20    bytes    unidentified float slots   Unknown
36      5     bytes    unidentified trailing data Unknown
```

Current and power become zero when the corresponding pump is stopped.
Voltage can remain present. Each pump's `!` Electrical Extras diagnostic
concatenates bytes 4–7 and 16–40 in that order. In 1,587 valid electrical
records including 119 with nonzero motor power, all six unidentified
float slots contained `ffc00000` (IEEE-754 NaN) and the last five bytes
were `0200000000`. Preserve these bytes. Their meanings remain **Unknown**.

### `570047` and `570087`: Live Power Factor

`570047` is Pump 1 and `570087` is Pump 2:

```text
offset  size  type     meaning            status
0       4     float32  live power factor  Confirmed
4       4     bytes    unidentified       Unknown
```

The trailing bytes were `7fffffff` in all 1,291 sampled records,
including 100 with nonzero power factor.
Their meaning is **Unknown**. With the observed three-phase connection,
93 of 97 nonzero power-factor samples taken within 0.5 seconds of the
electrical reading give `3 × V_LN × I × power_factor` within 2% of reported
watts. The records are read separately. Use the reported power directly.

### `5d00d3` and `5d00d4`: Last-Run Electrical Values

`5d00d3` is Pump 1 and `5d00d4` is Pump 2. Both use the same confirmed layout:

```text
offset  size  type     meaning
0       4     float32  last-run motor current, A
4       4     float32  last-run power factor
8       4     float32  last-run active power, W
```

These values can change while a pump is running and again when it stops.
The retained power can be lower than both the peak live reading and
the value reported here during the run. The controller's precise sampling
or aggregation method is **Unknown**. Use `570045` and `570085` for live watts.

### `570001`: Power and Cumulative Energy

The receiver calls this the **Energy Record**. A single read of data ID
`0x57`, SubID `0x0001` returns the controller's active power and
cumulative energy for the system and each pump. The receiver also
calculates **System Power** from separate, more frequent motor reads.

```text
offset  size  type     meaning                            status
0       8     float64  system energy, joules              Confirmed
8       4     float32  system power, W                    Confirmed
12      2     u16      pump count                         Hypothesis
14      4     float32  Pump 1 power, W                    Confirmed
18      8     float64  Pump 1 energy, joules              Confirmed
26      4     float32  Pump 2 power, W                    Confirmed
30      8     float64  Pump 2 energy, joules              Confirmed
```

The three power fields read zero at idle. In 27 samples with Pump 1 running
alone and 18 with Pump 2 running alone, system watts equaled the running
pump's watts exactly and the idle pump read zero. Each reading was within
17.5 W of the preceding motor reading at `570045` or `570085` offset 12.
The reads were less than one second apart. Simultaneous operation of both
pumps remains unverified for this record.

Read all eight bytes of each counter. The pump fields are unaligned.
Divide by 3,600,000 for kWh. System energy agrees with Grundfos GO to
three decimal places and equals the sum of the two pump readings. In
each single-pump run, system and running pump joules increased equally
while the idle pump counter stayed constant. Trapezoidal integration of
live motor watts sampled about every two seconds agreed with the counter
increase to within 0.3% for Pump 1 and 0.8% for Pump 2. These differences
apply to the two measured runs. On this installation the motor
powers fall on 4.375 W steps and the energy readings on 4.375 J steps.
The internal accumulation interval is unknown.

The pump count remains a **Hypothesis**. The `u16` at offset 12 stayed at 2
both at idle and with either pump running alone on a two-pump installation.
The [single-pump ALPHA HWR example](https://github.com/eman/esphome-alpha-hwr/blob/main/tests/test_telemetry_service.cpp)
has the same type and version, a count of one and twelve fewer bytes.
The [related decoder](https://github.com/eman/esphome-alpha-hwr/blob/main/components/alpha_hwr/telemetry_decoder.cpp)
places system watts at offset 8.

Both clients check that all three counters are finite, nonnegative and
representable as `float32` kWh. They compare the sum in binary64 joules,
allowing an absolute difference up to `1e-6 + 1e-12 × system_joules`.
On failure they retain the raw data for inspection and withhold the kWh
update. The receiver keeps its last accepted readings. Counter reset and
rollover behavior are **Unknown**.

## Configuration Objects

Only read responses are documented. A decoded setting does not establish its
write encoding or all consequences of changing it.

| Object | Type | Version | Bytes | Purpose | Coverage |
| --- | ---: | ---: | ---: | --- | --- |
| `5a0000` | `0x00ED` | 5 | 37 | Level-control settings | Some fields **Confirmed**; remainder **Unknown** |
| `560001` | `0x00E3` | 1 | 4 | Manual-start return settings | Confirmed |
| `560002` | `0x00E5` | 2 | 7 | Anti-seizing timing | Two fields **Confirmed**; one byte **Unknown** |
| `5b0001` | `0x0103` | 1 | 3 | Multi-pump settings | Some fields **Confirmed**; one field **Unknown** |
| `5b0002` | `0x017C` | 1 | 9 | Run-and-pause settings | Some fields **Confirmed**; one field **Unknown** |
| `570005` | `0x00E6` | 1 | 3 | Automatic-restart limit | Confirmed |
| `570004` | `0x00FB` | 1 | 11 | Automatic alarm reset | One field **Confirmed**; remainder **Unknown** |
| `570007` | `0x0113` | 1 | 25 | Mains connection | One field **Confirmed**; remainder **Unknown** |
| `570008` | `0x0259` | 1 | 5 | Starts-per-hour limits | Confirmed |
| `5700d2` | `0x015E` | 1 | 1 | Blocked-pump restart limit | Confirmed |
| `570074` / `5700b4` | `0x0107` | 1 | 15 | Pump 1 / Pump 2 motor protection | Some fields **Confirmed**; remainder **Unknown** |
| `570075` / `5700b5` | `0x0115` | 1 | 16 | Parallel motor-protection record | Some fields **Confirmed**; remainder **Unknown** |
| `5801cc` | `0x0361` | 3 | 19 | Under-voltage detection | Confirmed |
| `5801cd` | `0x0362` | 3 | 19 | Over-voltage detection | Confirmed |
| `560067` / `560068` | `0x01A0` | 2 | 22 | Limit 1 / Limit 2 configuration | Disabled state **Confirmed**; remainder **Unknown** |
| `520800` | `0x00EE` | 1 | 16 | CIO1 analog-input assignment | Some fields **Confirmed**; remainder **Unknown** |
| `520801`-`520803`, `520806`-`520807` | `0x00F0` | 1 | 4 | Digital-input assignments | **Confirmed** for known codes |
| `520804`-`520805` | `0x00F1` | 1 | 4 | Relay-output assignments | **Confirmed** for known codes |

### I/O Terminal Assignments

`520800` describes the configured CIO1 analog input:

```text
offset  size  type     meaning                    status
0       1     u8       enabled                    Confirmed as boolean
1       5     bytes    assignment/unit codes      Unknown
6       4     float32  configured minimum, metres Confirmed
10      4     float32  configured maximum, metres Confirmed
14      2     bytes    assignment/signal code     Unknown
```

The remaining assignment codes are **Unknown**.

The seven other assignment records use this compact layout:

```text
offset  size  type  meaning
0       1     u8    enabled
1       1     u8    assignment-kind code
2       2     u16   function code
```

Confirmed assignment-kind values are `0x1E` for a normally-open digital input
and `0x40` for a relay output. Confirmed function codes:

| Code | Function |
| ---: | --- |
| `0x0007` | All alarms and warnings |
| `0x000A` | Dry running |
| `0x003C` | High level |
| `0x003D` | Stop Pump 1 |
| `0x003E` | Start Pump 1 |
| `0x003F` | Start Pump 2 |
| `0x0180` | High-level alarm |

Other assignment-kind and function codes remain **Unknown**.

### `5a0000`: Level Control

```text
offset  size  type     meaning                          status
0       9     bytes    unidentified                     Unknown
9       4     float32  dry-running level, metres        Confirmed
13      4     float32  Pump 1 stop level, metres        Confirmed
17      4     float32  Pump 1 start level, metres       Confirmed
21      4     float32  Pump 2 start level, metres       Confirmed
25      4     float32  high level, metres               Confirmed
29      2     u16      high-level after-run, seconds    Confirmed
31      2     u16      stop delay, seconds              Confirmed
33      4     float32  Pump 2 stop level, metres        Hypothesis
```

Offset 33 has been zero with a zero Pump 2 stop setting. The separate Pump 1
stop field makes a second stop field plausible. Zero alone cannot establish
the type or meaning. A nonzero setting on another installation would help.

Signal-detection time is a documented LC-231 level-control setting, but its
BLE object and field offset are **Unknown**.

### `560001`: Manual-Start Return

```text
offset  size  type  meaning                         status
0       1     u8    automatic return enabled        Confirmed as boolean
1       2     u16   forced-start duration, seconds  Confirmed
3       1     u8    return selection                Confirmed
```

Confirmed return-selection values:

| Value | Meaning |
| ---: | --- |
| 0 | Auto |
| 1 | Off |

The record describes configured behavior. Runtime behavior for other value
combinations is **Unknown**.

### `560002`: Anti-Seizing Timing

```text
offset  size  type  meaning                    status
0       1     u8    unidentified               Unknown
1       4     u32   anti-seizing interval, s   Confirmed
5       2     u16   anti-seizing run time, s   Confirmed
```

The leading byte has no confirmed enable/disable meaning.

### `5b0001`: Multi-Pump Configuration

```text
offset  size  type  meaning                         status
0       1     u8    unidentified                    Unknown
1       1     u8    inter-pump delay, seconds       Confirmed
2       1     u8    maximum simultaneously running  Confirmed
```

### `5b0002`: Run and Pause

```text
offset  size  type  meaning                    status
0       1     u8    enabled                    Confirmed as boolean
1       4     u32   maximum run time, seconds  Confirmed
5       2     u16   unidentified               Unknown
7       2     u16   pump pause time, seconds   Confirmed
```

### Restart and Starts-Per-Hour Limits

`570005`:

```text
offset  size  type  meaning
0       1     u8    automatic-restart limit enabled
1       1     u8    allowed restarts
2       1     u8    interval, hours
```

`570008`:

```text
offset  size  type  meaning
0       1     u8    starts-per-hour limits enabled
1       2     u16   warning limit
3       2     u16   alarm limit
```

`5700d2` contains one confirmed `u8`: allowed blocked-pump restarts.

### Automatic Alarm Reset and Mains Connection

`570004` byte 0 is the automatic-alarm-reset selection. Confirmed values are:

| Value | Selection |
| ---: | --- |
| 0 | No automatic reset |
| 1 | All except pump critical |
| 2 | All alarms |

Bytes 1-10 remain unknown.

`570007` byte 0 is the mains-connection code. Code `3` means three phase with
neutral. The same code appears at `5d0093` byte 12. The remaining 24 bytes
contain six finite `float32` values with **Unknown** meanings.

### Limit Monitoring

`560067` and `560068` are the Limit 1 and Limit 2 configuration records. An
all-zero 22-byte record represents the disabled state. The nonzero encoding
and remaining field layout are **Unknown**.

The adjacent `560069` and `56006a` status records have type `0x00D9`,
version 1 and 19 bytes each. Their pairing with Limit 1 and Limit 2 is a
**Hypothesis** based on object adjacency and parallel structure.

```text
offset  size  type     meaning                            status
0       1     u8       unidentified                       Unknown
1       4     bytes    possible CIO1 assignment codes      Unknown
5       4     float32  configured minimum, metres         Hypothesis
9       4     float32  configured maximum, metres         Hypothesis
13      4     float32  measured level, metres             Hypothesis
17      2     bytes    unidentified                       Unknown
```

Bytes 1–12 of both match `520800` bytes 2–13, even with both limits disabled.
Offset 13 tracks measured water level. The checks compare only the shared
configuration bytes because separate reads can sample different levels.

### Motor Protection

`570074` is Pump 1 and `5700b4` is Pump 2:

```text
offset  size  type     meaning                    status
0       3     bytes    unidentified               Unknown
3       4     float32  nominal current, A         Confirmed
7       1     u8       IEC trip class             Confirmed
8       1     u8       overheat-protection code   Confirmed numeric value; code meanings incomplete
9       6     bytes    unidentified               Unknown
```

In `570075` and `5700b5`, bytes 1–15 match the corresponding 15-byte base
record in full. The three confirmed fields occur at offsets 4, 8 and 9.
The extra byte at offset 0 and the purpose of the second pair are **Unknown**.

### Under- and Over-Voltage Detection

`5801cc` is under-voltage detection and `5801cd` is over-voltage detection.
Both use this confirmed layout:

```text
offset  size  type     meaning
0       1     u8       enabled
1       4     float32  phase-to-neutral warning threshold, V
5       4     float32  phase-to-neutral alarm threshold, V
9       2     u16      detection time, seconds
11      4     float32  phase-to-phase warning threshold, V
15      4     float32  phase-to-phase alarm threshold, V
```

## Clock Objects

Grundfos GO can configure the controller clock in automatic or manual mode.
Automatic clock configuration uses the `5e0064`, `5e0066`, and `5e0067` object
group. That functional role is **Confirmed**. Object `5e0064` also records a
manual clock-setting transaction. Its date/time fields and the daylight-saving
schedule are decoded below, while the UTC-offset record is only partially
usable.

The [official LC Modbus functional profile](https://www.grundfos-eica.com/fileadmin/public/Redaktion/Dokumente/PDF/Functional_profiles/99406791_0223_Modbus_LC_level_controller_Functional_Profile_GB_online.pdf)
exposes the same RTC in two forms: a Unix-time scalar and separate
human-readable second, minute, hour, day, month, and year registers. The same
semantic split is visible in the observed GENIbus data model: Class `0x0E`
selector `0x1E` is the scalar representation, and Object `5e0065` is the
extended standard/calendar representation. The Modbus evidence supports this
interpretation but does not define the GENIbus field order or widths.

### `5e0065`: Controller Local Time

Type `0x0142`, version 1, 12 data bytes:

```text
offset  size  type  meaning                         status
0       2     u16   year                            Confirmed
2       1     u8    month                           Confirmed
3       1     u8    day                             Confirmed
4       1     u8    hour                            Confirmed
5       1     u8    minute                          Confirmed
6       1     u8    second                          Confirmed
7       1     u8    hundredths of a second          Confirmed
8       1     u8    unidentified; observed as 0     Unknown
9       1     u8    ISO weekday, Monday = 1         Confirmed
10      1     u8    Monday–Friday flag              Hypothesis
11      1     u8    daylight-saving state           Hypothesis
```

Byte 10 is consistent with `1` on Monday through Friday and `0` on Saturday
and Sunday. Observations include Wednesday through Sunday and a change
from `1` to `0` at Friday midnight. Monday and Tuesday remain unverified.
Compute the weekday independently from bytes 0–3 to test both bytes 9
and 10. Holiday handling is unknown.

The [ALPHA HWR findings](https://github.com/eman/alpha-hwr/blob/e5549f140eda049b4f459bbd8d2eebdbaff8b7e3/docs/protocol/bench_findings.md#L478-L492)
also associate type 322 with daylight-saving status.
Byte 11 can be `2` while `5e0064` byte 0 is `1`. Use `5e0064` for the
automatic/manual mode. The following candidate meanings agree with the
observed schedule and date combinations.

| Byte 11 | Predicted by `5e0066` and the local calendar date |
| --- | --- |
| `0` | Schedule disabled |
| `1` | Schedule enabled, inside the daylight-saving interval |
| `2` | Schedule enabled, outside the daylight-saving interval |

The clients skip this comparison on both transition dates and when the
enabled schedule is ambiguous or invalid. A change across a transition
with clock mode held constant would test the interpretation. More examples
with clock mode and schedule enabled independently would help separate
their effects.

### `5e0064`: Clock Configuration

Type `0x0141`, version 1, 10 data bytes:

```text
offset  size  type  meaning                              status
0       1     u8    time-setting mode: 0 manual, 1 auto   Confirmed
1       2     u16   year                                 Confirmed
3       1     u8    month                                Confirmed
4       1     u8    day                                  Confirmed
5       1     u8    hour                                 Confirmed
6       1     u8    minute                               Confirmed
7       1     u8    second                               Confirmed
8       1     u8    hundredths of a second               Hypothesis
9       1     u8    unidentified; observed as 0          Unknown
```

The date/time fields are the timestamp included in the last clock-configuration
transaction, whether the selected mode is automatic or manual. Byte 8 varies
within the range 0–99 at the same relative position as the hundredths in
`5e0065`. The clients retain it separately from the whole-second timestamp.

### `5e0066`: Daylight-Saving Schedule

Type `0x0143`, version 1, 10 data bytes:

```text
offset  size  type  meaning                                      status
0       1     u8    daylight-saving schedule enabled             Confirmed
1       1     u8    start month                                  Confirmed
2       1     u8    start ISO weekday; Monday = 1                Confirmed
3       1     u8    start week selector; 1-4, 5 = last           Confirmed
4       1     u8    start transition hour                        Confirmed
5       1     u8    end month                                    Confirmed
6       1     u8    end ISO weekday; Monday = 1                  Confirmed
7       1     u8    end week selector; 1-4, 5 = last             Confirmed
8       1     u8    end transition hour                          Confirmed
9       1     u8    daylight-saving adjustment, minutes          Confirmed
```

When byte 0 is zero, the remaining bytes may also be zero. When enabled, the
transition fields define the recurring start and end rules and byte 9 defines
the clock adjustment applied during that interval.

### `5e0067`: Standard UTC Offset

`5e0067` is Type `0x024D`, version 1, with two data bytes:

```text
offset  size  type  meaning                         status
0       1     u8    non-negative UTC-offset hours   Confirmed for non-negative offsets
1       1     u8    UTC-offset minutes              Confirmed for non-negative offsets
```

For example, `0200` represents UTC+02:00 and `051e` represents UTC+05:30.

The record is not reliable for negative UTC offsets. After an automatic clock
sync from a negative-offset timezone, the controller can store `0000` while
setting its local wall clock correctly. Distinct negative-offset timezones can
therefore have the same `5e0067` value. Consumers cannot determine from
`0000` alone whether it represents UTC+00:00 or an unrepresented negative
offset.

### `5e0000`–`5e0004`: Settings and Panel Access

| Object | Type | Version | Data bytes |
| --- | --- | --- | --- |
| `5e0000` | `0x0108` | 1 | 2 |
| `5e0001` | `0x010B` | 1 | 2 |
| `5e0002` | `0x010D` | 1 | 3 |
| `5e0003` | `0x010D` | 1 | 7 |
| `5e0004` | `0x0117` | 1 | 1 |

The table gives observed lengths. Objects `5e0000`, `5e0001` and `5e0004`
remain **Unknown**. All five have stayed constant across different clock
settings and seasons.

**Hypothesis** — `5e0002` holds panel lock settings and `5e0003` holds PIN
settings. Both have a mode byte at offset 0, a big-endian `u16` length at
offset 1 and that many bytes starting at offset 3. Check the length before
interpreting the mode. The [ALPHA HWR decoder](https://github.com/eman/esphome-alpha-hwr/blob/a2c1b323d8eaeaab26a7972dd75d357f56804305/components/alpha_hwr/control_service.cpp#L678-L702)
supports interpreting panel mode 0 as unlocked and 1 or 2 as locked.
Other modes and the PIN mode enumeration are unknown on the LC-231.
Treat the variable data and raw diagnostics as private.

## Event Log

Object 88 provides a 40-slot alarm/warning history ring.

| Object range | Type | Version | Bytes | Meaning | Status |
| --- | ---: | ---: | ---: | --- | --- |
| `5827d7` | `0x00F3` | 1 | 7 | Ring metadata | Some fields **Confirmed**; one field **Unknown** |
| `5827d8`-`5827ff` | `0x00F4` | 2 | 13 | Forty ring slots | Confirmed |

### Metadata Record

```text
offset  size  type  meaning             status
0       2     u16   latest event ID      Confirmed
2       2     u16   available entries    Confirmed
4       2     u16   ring capacity        Confirmed
6       1     u8    unidentified         Unknown
```

### Event Record

```text
offset  size  type  meaning                    status
0       2     u16   event ID                   Confirmed
2       2     u16   Grundfos event code        Confirmed numeric value
4       1     u8    event source               Confirmed for known values
5       1     u8    related device number      Confirmed for known values
6       1     u8    event condition            Confirmed for known values
7       4     u32   controller-local time scalar Confirmed
11      2     u16   event-specific detail       Confirmed numeric value
```

The event time uses the same Unix-epoch calendar encoding as Class `0x0E`
selector `0x1E`: it is already expressed as the controller's local wall clock
and must be rendered without applying the client's timezone offset. Converting
it to an absolute timestamp using `5e0067` inherits that object's limitation
for negative UTC offsets.

Known source values:

| Value | Meaning |
| ---: | --- |
| 0 | System |
| 6 | Pump |

Known device values are 0 for no related pump, 1 for Pump 1, and 2 for Pump 2.

Known condition values:

| Value | Meaning |
| ---: | --- |
| 0 | None |
| 1 | Alarm appeared |
| 2 | Alarm disappeared |
| 3 | Warning appeared |
| 4 | Warning disappeared |

Confirmed code/detail meanings:

| Field | Value | Meaning |
| --- | ---: | --- |
| event code | 9 | Phase sequence reversal |
| event code | 25 | Setup conflict |
| detail for code 25 | 1005 | Level control settings wrong |

For 52 distinct event IDs the slot was `0x5827d8 + ((id − 1) mod 40)`.
Slot reuse is confirmed. Behavior at the 16-bit ID rollover is unknown.
To avoid relying on physical order, read metadata, scan the 40 slots and
reread metadata. Require unchanged head, count and capacity and one record
for every age from zero through count minus one. Compute age as
`(latest − id) mod 65536`. Ignore empty slots and older entries. Retry an
incomplete or changing scan without advancing the last accepted ID.

With a previous head, process new records oldest first. A forward distance
larger than the available count means some records may have been lost. The
receiver reports a gap and processes the surviving tail. A modular distance
of 32768 or more is ambiguous and causes a new baseline with a gap. A reset
to the same ID or an entire cycle of IDs cannot be detected from IDs alone.

## Unknown and Candidate Objects

These object IDs are not part of the confirmed decoded surface.

| Object | Structure | Status |
| --- | --- | --- |
| `560003` | Type `0x0102`, version 1, two bytes | **Unknown.** |
| `580019` | Type `0x010A`, version 2, ten bytes, five `u16` fields | **Hypothesis** — fault summary. |
| `5d0096` | Type `0x03B0`, version 1, 24 bytes, six float-shaped fields | **Unknown.** All 600 samples contained only zeros, including 81 within one second of a nonzero motor power reading. |
| `570043`, `570083` | Type `0x00FC`, version 1, five bytes; includes an unavailable-float candidate | **Unknown.** |
| `5d0041`, `5d0044` | Types `0x00F9` and `0x00FA`, version 1, 7 and 18 bytes | **Hypothesis** — per-pump service intervals as described below. |
| `5d0091` | Type `0x018F`, version 1, four bytes `7fffffff` | **Unknown/unavailable.** |
| `524e21`, `524e61` | Type `0x01A8`, version 1, `u16` count followed by that many pairs of `u16` values | Counts 5 and 11 fit the 22- and 46-byte lengths. Pair meanings **Unknown**. |
| `4d0000`, `4d0001`, `4d0002` | Short `0a814d` negative response; no object envelope | **Unsupported:** not an LC-231 energy source. |

### `580019`: Possible Fault Summary

The shorter [SCALA1 record](https://github.com/tatutsa888/gofree/blob/92518f71d2a9931d99d9b2c5cbc2a1c066340f89/docs/protocol.md)
suggests warning, alarm and highest-priority code at offsets 0, 2 and 4.
Offsets 6 and 8 are **Unknown**. All five values were zero with no active
conditions. Compare future nonzero samples with `580000`, `58000b` and
the event log before assigning meanings or using this record for alerts.

### `5d0041` and `5d0044`: Possible Service Intervals

The official LC Modbus functional profile describes time to service. The
two records are consistent with a configured interval of 1,000 hours and a
corresponding 60,000 minutes per pump. All service meanings are **Hypotheses**.

| Object | Offset | Type | Interpretation |
| --- | --- | --- | --- |
| `5d0041` | 0 | `u8` | Possible enable flag |
| `5d0041` | 1 | `u8` | Unknown |
| `5d0041` | 2 | `u8` | Possible pump count, observed 2 |
| `5d0041` | 3, 5 | `u16` | Possible intervals in hours |
| `5d0044` | 0 | `u16` | Record count, observed 2 |
| `5d0044` | 2, 10 | `u32` | Possible service times in minutes |
| `5d0044` | 6, 14 | `u32` | Unknown, observed zero |

For two records, compare each hours value times 60 to the corresponding
minutes value. The comparison tests a numerical relationship. Equal settings
for both pumps leave their ordering uncertain. A decrease during normal
operation could indicate a countdown when service tracking is enabled.

## Comparison with Modbus

The [LC 2x1 / LC 2x2 functional profile](https://www.grundfos-eica.com/fileadmin/public/Redaktion/Dokumente/PDF/Functional_profiles/99406791_0223_Modbus_LC_level_controller_Functional_Profile_GB_online.pdf)
describes comparable measurements in sections 9.8, 9.11 and 9.12
(pp. 25, 29–30). Addresses below are printed register numbers. BLE uses its
own field sizes, units and offsets. Similar names alone cannot confirm a
BLE interpretation.

| Modbus register(s) | Measurement | BLE object and byte offset |
| --- | --- | --- |
| 00301 | System water level | `5a0003` +0 |
| 00308–09 | System power | `570001` +8, watts |
| 00310–11 | System energy | `570001` +0, joules |
| 00313 | System energy today | Unmapped |
| 00329–30 | Power-on time | `5d0000` +4, seconds |
| 00406–07 / 00456–57 | Time to next service | `5d0044` +2 / +10, minutes candidate |
| 00418 / 00468 | Current | `570045` / `570085` +8 |
| 00419 / 00469 | Latest current | `5d00d3` / `5d00d4` +0 |
| 00420 / 00470 | Voltage | `570045` / `570085` +0 |
| 00431–32 / 00481–82 | Pump power | `570045` / `570085` +12, also `570001` +14 / +26 |
| 00433–34 / 00483–84 | Pump energy | `570001` +18 / +30, joules |
| 00435 / 00485 | Power factor | `570047` / `570087` +0 |

The profile limits overflow records 00323–28 and the Modbus scaling
function in section 9.7 to LC 2x2. Its unit index 108 for seconds is a
useful comparison for grouped clock metadata, with no implication that
the LC-231 implements that Modbus function.

## Compatibility and Failure Boundaries

- These layouts are confirmed for one LC-231 installation. Compatibility with
  other controller variants and firmware versions is **Unknown**.
- A client must fail closed when type, version, length, CRC, or addressing does
  not match the expected record.
- Unknown enum values and flag bits must be surfaced numerically, not coerced
  into the nearest known meaning.

## References

Official Grundfos material provides product behavior and a semantic vocabulary
for comparison. It does not document the BLE object IDs or prove that Modbus
register layouts apply to this protocol:

- [LC 231 installation and operating instructions](https://api.grundfos.com/literature/Grundfosliterature-6142502.pdf)
- [Grundfos controller instructions defining GSC configuration data files](https://api.grundfos.com/literature/Grundfosliterature-6908979.pdf)
- [LC 231 EICA integration page](https://www.grundfos-eica.com/lc-231/modbus-tcp.html)
- [LC 2x1 / LC 2x2 Modbus functional profile](https://www.grundfos-eica.com/fileadmin/public/Redaktion/Dokumente/PDF/Functional_profiles/99406791_0223_Modbus_LC_level_controller_Functional_Profile_GB_online.pdf)
- [Grundfos CIM module Modbus register workbook](https://www.grundfos-eica.com/fileadmin/public/Redaktion/Dokumente/PDF/Functional_profiles/Grundfos_CIM_module_Modbus_profiles.xlsx)

Independent research on related GENI and Grundfos BLE transports helps explain
frame-layer structure. Product-specific object maps are not copied unless the
same behavior is independently confirmed on the LC-231:

- [`christoph2/GENIBus` protocol notes](https://github.com/christoph2/GENIBus/blob/master/docs/protocol.md)
- [ALPHA HWR GENI-over-BLE architecture](https://eman.github.io/alpha-hwr/protocol/ble_architecture/)
- [ALPHA HWR wire format](https://eman.github.io/alpha-hwr/protocol/wire_format/)
