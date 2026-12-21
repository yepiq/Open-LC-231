import io
import json
import runpy
import struct
import tempfile
import unittest
from contextlib import redirect_stdout
from datetime import datetime
from pathlib import Path


client = runpy.run_path(str(Path(__file__).resolve().parents[1] / "open-lc-231.py"))
decode = client["decode_object_data"]
evidence = client["collect_evidence"]
season = client["seasonal_code"]


def energy(total=5_400_000, one=1_800_000, two=3_600_000):
    return struct.pack(">d10sd4sd", total, b"a" * 10, one, b"b" * 4, two)


def rtc(day=1, weekday=1, flag=1, code=2):
    # 1 January 2024 was a Monday.
    return struct.pack(">H10B", 2024, 1, day, 12, 0, 0, 25, 0, weekday, flag, code)


def exchange(payload, version=1):
    envelope = bytes([0, 0, 0xE8, version, 0, 0, len(payload)]) + payload
    body = bytes([client["CLIENT_ADDRESS"], client["SERVICE_ADDRESS"], 10, len(envelope)]) + envelope
    frame = bytes([client["REPLY_START"], len(body)]) + body
    reply = frame + client["crc16_ccitt"](frame[1:]).to_bytes(2, "big")
    return {
        "request_raw_hex": client["build_object_read"]("570001").hex(),
        "response_raw_hex": reply.hex(),
    }


class ObservationTests(unittest.TestCase):
    def test_controller_diagnostic_strings(self):
        labels = {key: label for key, label, _ in client["STRING_IDS"]}
        self.assertEqual(len(labels), len(client["STRING_IDS"]))
        for key, label in {
            0x02: "board_name",
            0x03: "operating_system",
            0x05: "genipro_version",
            0x15: "gsc_identifier",
            0x3C: "gbp_version",
            0x3D: "geni_profile_version",
        }.items():
            with self.subTest(key=key):
                self.assertEqual(labels[key], label)
                raw = client["build_string_read"](key, destination=client["BROADCAST_ADDRESS"])
                self.assertEqual(client["inspect_frame"](raw).apdu, bytes([7, 1, key]))

    def test_string_acknowledgements(self):
        def decode_reply(payload):
            body = bytes([0xF8, 0xE7, 7]) + payload
            raw = bytes([0x24, len(body)]) + body
            frame = client["inspect_frame"](raw + client["crc16_ccitt"](raw[1:]).to_bytes(2, "big"))
            return client["decode_string_reply"](frame)

        self.assertEqual(decode_reply(b"\x03OK\x00"), "OK")
        self.assertEqual(decode_reply(b"\x01\x00"), "")
        self.assertIsNone(decode_reply(b"\x81\x68"))
        self.assertIsNone(decode_reply(b"\x02OK"))

    def test_identification_header(self):
        header = struct.pack(">6BI", 231, 21, 33, 40, 4, 1, 1234567)
        bundle = header + struct.pack(">H100x", 100) + bytes(11)
        values = client["decode_identification_bundle"](bundle)
        self.assertEqual(values["unit_address"], 231)
        self.assertEqual(values["production_year"], 2021)
        self.assertEqual(values["production_week"], 33)
        self.assertEqual(values["serial_number"], "01234567")
        self.assertEqual([values["unit_" + k] for k in ("family", "type", "version")], [40, 4, 1])
        self.assertIsNone(client["decode_identification_bundle"](bundle[:-1]))
        self.assertIsNone(client["decode_identification_bundle"](bundle[:-1] + b"x"))

    def test_get_and_info_are_different(self):
        groups = [
            {"class": "0e", "control_flags": flag, "items": [{"selector": 30, "value_hex": value}]}
            for flag, value in [(192, "836c0000"), (0, "00000001")]
        ]
        client["enrich_grouped_values"](groups)
        self.assertNotIn("controller_local_time", groups[0]["items"][0])
        self.assertEqual(groups[0]["items"][0]["unit_index"], 108)
        self.assertEqual(groups[1]["items"][0]["controller_local_time"], "1970-01-01T00:00:01")

    def test_short_responses(self):
        parse = client["decode_class_0a"]
        missing = parse(bytes.fromhex("0a814d"))
        self.assertTrue(missing["length_valid"])
        self.assertEqual(missing["unknown_data_id"], 77)
        self.assertEqual(missing["response_kind"], "unknown_data_item")
        self.assertEqual(parse(bytes.fromhex("0a0104"))["response_kind"], "operation_failed")
        self.assertEqual(parse(bytes.fromhex("0a0102"))["response_kind"], "busy")
        self.assertFalse(parse(bytes.fromhex("0a810405"))["length_valid"])

    def test_panel_and_fault_candidates(self):
        self.assertTrue(decode("5e0002", bytes([1, 0, 0]))["panel_locked_candidate"])
        self.assertIsNone(decode("5e0003", bytes([0, 0, 4])))
        self.assertIsNone(decode("5e0002", bytes([9, 0, 0]))["panel_locked_candidate"])
        fault = decode("580019", struct.pack(">5H", 1, 2, 3, 4, 5))
        self.assertEqual(fault["fields_u16"], [1, 2, 3, 4, 5])
        self.assertEqual(fault["highest_priority_candidate"], 3)

    def test_controller_power_ups_in_all_three_records(self):
        count = 0x01020304
        records = {
            "5d0000": struct.pack(">III", count, 600, 60),
            "5d0001": struct.pack(">I16xII", 7, count, 600),
            "5d0002": struct.pack(">I16xII", 9, count, 600),
        }
        for key, data in records.items():
            with self.subTest(key=key):
                values = decode(key, data)
                self.assertEqual(values["controller_power_ups"], count)
                self.assertEqual(values["shared_controller_counter"], count)
                self.assertEqual(values["controller_power_ups_candidate"], count)
        report = evidence(records)
        for pump in (1, 2):
            self.assertTrue(report["checks"][f"counter{pump}"])
            metrics = report["lifetime"][f"pump_{pump}"]
            self.assertEqual(metrics["controller_power_ups"], count)
            self.assertEqual(metrics["controller_power_ups_candidate"], count)

    def test_lifetime_metrics_and_voltage(self):
        records = {
            "570001": energy(),
            "5d0001": struct.pack(">I4xI16x", 10, 1800),
            "5d0002": bytes(28),
            "5d0093": struct.pack(">fffB", 230, 400, 400, 3),
        }
        report = evidence(records)
        pump = report["lifetime"]["pump_1"]
        self.assertEqual(pump["mean_running_power_w"], 1000)
        self.assertEqual(pump["mean_run_duration_s"], 180)
        self.assertEqual(pump["energy_per_start_wh"], 50)
        self.assertIsNone(report["lifetime"]["pump_2"]["mean_running_power_w"])
        self.assertEqual(report["runtime_difference_minutes"], 30)
        self.assertFalse(report["checks"]["voltage"])
        records["5d0093"] = struct.pack(">fffB", 1, 3**0.5, 3**0.5, 3)
        self.assertTrue(evidence(records)["checks"]["voltage"])

    def test_energy_units_and_gaps(self):
        values = decode("570001", energy())
        self.assertEqual(values["system_energy_kwh"], 1.5)
        self.assertEqual(values["pump_1_energy_kwh"], 0.5)
        self.assertEqual(values["pump_2_energy_kwh"], 1)
        self.assertEqual(values["field_08_17_hex"], "61" * 10)
        self.assertEqual(values["field_26_29_hex"], "62" * 4)
        self.assertEqual(decode("570001", bytes(38))["system_energy_kwh"], 0)
        self.assertIsNone(decode("570001", energy()[:-1]))

    def test_bad_energy_withholds_all_three_readings(self):
        for value in (1, -1, float("inf"), float("nan"), 1e300):
            with self.subTest(value=value):
                result = evidence({"570001": energy(two=value)})
                self.assertEqual(result["counterexamples"], ["energy"])
                for key in ("system", "pump_1", "pump_2"):
                    self.assertIsNone(result["energy"][key + "_energy_kwh"])
                json.dumps(result, allow_nan=False)

    def test_power_channels_and_energy_are_independent(self):
        for one, two in ((0, 0), (1050, 0), (0, 1225), (1050, 1225)):
            with self.subTest(one=one, two=two):
                data = struct.pack(">dfHfdfd", 300, one + two, 2, one, 100, two, 200)
                values = decode("570001", data)
                self.assertEqual(values["system_power_watts"], one + two)
                self.assertEqual(values["pump_1_power_watts"], one)
                self.assertEqual(values["pump_2_power_watts"], two)
                self.assertEqual(values["power_watts_candidate"], [one + two, one, two])
                self.assertEqual(values["energy_joules"], [300, 100, 200])
                self.assertEqual(values["pump_count_candidate"], 2)

        data = struct.pack(">dfHfdfd", 0, 1050, 2, 1050, 100, float("nan"), 200)
        values = decode("570001", data)
        self.assertIsNone(values["system_energy_kwh"])
        self.assertEqual(values["pump_1_power_watts"], 1050)
        self.assertIsNone(values["pump_2_power_watts"])
        json.dumps(values, allow_nan=False)

    def test_level_status_preserves_independent_running_flags(self):
        cases = ((0, 0x40, False), (1, 0x40, True), (5, 0, None), (5, 0x20, None))
        for status, flags, above in cases:
            with self.subTest(status=status, flags=flags):
                data = struct.pack(">f6xBBx", 0.1, status, flags)
                values = decode("5a0003", data)
                self.assertEqual(values["field_10_u8"], status)
                self.assertIs(values["water_above_stop_level"], above)
                self.assertEqual(values["pump_1_running"], bool(flags & 0x20))
                self.assertEqual(values["pump_2_running"], bool(flags & 0x40))

    def test_independent_weekday_and_season_checks(self):
        data = {
            "5e0064": bytes([1]) + bytes(9),
            "5e0065": rtc(day=6, weekday=6, flag=0),
            "5e0066": bytes([1, 3, 7, 5, 3, 10, 7, 5, 4, 60]),
        }
        result = evidence(data)
        self.assertEqual(result["checks"], {"clock": True, "weekday": True, "season": True})
        self.assertEqual(result["rtc_setting_mode"], 1)
        self.assertEqual(result["predicted_season_code"], 2)
        data["5e0065"] = rtc(weekday=7)
        self.assertEqual(evidence(data)["counterexamples"], ["clock"])
        data["5e0065"] = rtc(flag=9, code=7)
        result = evidence(data)
        self.assertIsNone(result["rtc"]["weekday_flag_candidate"])
        self.assertIsNone(result["rtc"]["season_candidate"])
        self.assertCountEqual(result["counterexamples"], ["weekday", "season"])
        data["5e0065"] = rtc(day=32)
        self.assertEqual(evidence(data)["checks"], {"clock": False})

    def test_season_skips_ambiguous_dates(self):
        north = bytes([1, 3, 7, 5, 3, 10, 7, 5, 4, 60])
        south = bytes([1, 10, 7, 1, 2, 4, 7, 1, 3, 60])
        self.assertIsNone(season(datetime(2024, 3, 31), north))
        self.assertIsNone(season(datetime(2024, 10, 27), north))
        self.assertIsNone(season(datetime(2024, 1, 1), north[:-1]))
        self.assertEqual(season(datetime(2024, 7, 1), north), 1)
        self.assertEqual(season(datetime(2024, 1, 1), south), 1)
        self.assertEqual(season(datetime(2024, 7, 1), south), 2)
        self.assertEqual(season(datetime(2024, 1, 1), bytes(10)), 0)

    def test_missing_and_conflicting_records(self):
        self.assertEqual(evidence({"5d0001": bytes(28)})["checks"], {})
        prefix = bytes(range(12))
        records = {
            "520800": bytes(2) + prefix + bytes(2),
            "520c00": prefix + bytes(9),
            "560069": bytes(1) + prefix + bytes(6),
            "56006a": bytes(19),
            "570074": bytes(range(15)),
            "570075": b"a" + bytes(range(15)),
            "5700b4": bytes(15),
            "5700b5": bytes(range(16)),
            "5d0000": prefix,
            "5d0001": bytes(20) + prefix[:4] + bytes(4),
            "5d0002": bytes(28),
            "5d0093": struct.pack(">fffB", 1, 2, 3, 3),
            "5d0041": struct.pack(">BBBHH", 0, 0, 2, 100, 200),
            "5d0044": struct.pack(">HIIII", 2, 6000, 5, 12000, 7),
        }
        result = evidence(records)
        self.assertCountEqual(
            result["checks"],
            ["CIO1", "limit1", "limit2", "motor1", "motor2", "counter1", "counter2", "voltage", "service"],
        )
        self.assertCountEqual(result["counterexamples"], ["limit2", "motor2", "counter2", "voltage"])
        records["5d0044"] = struct.pack(">HIIII", 2, 6000, 5, 11999, 7)
        self.assertFalse(evidence(records)["checks"]["service"])
        records["5d0044"] = bytes(18)
        self.assertNotIn("service", evidence(records)["checks"])

    def test_unknown_terminal_values_remain_numeric(self):
        self.assertIs(decode("520c01", bytes(1))["active"], False)
        state = decode("520c01", bytes([9]))
        self.assertIsNone(state["active"])
        self.assertEqual(state["state_raw"], 9)

    def test_terminal_candidates_require_consistent_index_and_channel(self):
        for index, kind in enumerate([0, 0, 2, 2, 5, 5, 4, 4]):
            key = f"5204{index:02x}"
            data = struct.pack(">HHBBB38x", index, 0, index, kind, index % 2)
            self.assertEqual(decode(key, data)["terminal_candidate"], client["IO_TERMINAL_NAMES"][index])
            self.assertTrue(evidence({key: data})["checks"][key])
            for offset in (1, 4, 5, 6):
                bad = bytearray(data)
                bad[offset] ^= 1
                self.assertIsNone(decode(key, bad)["terminal_candidate"])
                self.assertEqual(evidence({key: bad})["counterexamples"], [key])

    def test_replay_checks_original_exchange(self):
        pair = exchange(energy())
        row = {"object_id": "570001", "exchange": pair, "data_hex": bytes(38).hex()}
        document = {"objects": [row]}
        read = client["dump_payloads"]
        self.assertEqual(read(document), {"570001": energy()})
        raw = bytearray.fromhex(pair["response_raw_hex"])
        raw[-1] ^= 1
        pair["response_raw_hex"] = raw.hex()
        self.assertEqual(read(document), {})
        row["exchange"] = exchange(energy(), version=2)
        self.assertEqual(read(document), {})
        row["exchange"] = exchange(energy())
        row["exchange"]["request_raw_hex"] = client["build_object_read"]("5e0065").hex()
        self.assertEqual(read(document), {})

    def test_offline_cli_keeps_sources_separate(self):
        with tempfile.TemporaryDirectory() as directory:
            dump = Path(directory) / "dump.json"
            snapshot = Path(directory) / "snapshot.gfpss"
            dump.write_text(json.dumps({"objects": [
                {"object_id": "570001", "exchange": exchange(energy())}
            ]}))
            snapshot.write_text(json.dumps({"class10": [{
                "dataId": 0x57, "subId": 1, "objectType": 0xE8, "objectVersion": 1,
                "objectLength": 38, "rawbytes": energy(total=1).hex(),
            }]}))
            output = io.StringIO()
            with redirect_stdout(output):
                client["main"](["--evidence", str(dump), str(snapshot)])
            first, second = json.loads(output.getvalue())
            self.assertTrue(first["checks"]["energy"])
            self.assertEqual(second["counterexamples"], ["energy"])
