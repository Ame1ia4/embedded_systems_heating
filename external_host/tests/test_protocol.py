import unittest

from external_host.protocol import (decode_ack, decode_telemetry, encode_ota_check,
                                    encode_set_mode, encode_set_threshold)


class ProtocolTests(unittest.TestCase):
    def test_set_threshold_is_big_endian_with_signed_centi_c(self):
        self.assertEqual(
            encode_set_threshold(0x12345678, 2250),
            bytes.fromhex("02 12 34 56 78 00 00 08 ca"),
        )
        self.assertEqual(
            encode_set_threshold(1, -125),
            bytes.fromhex("02 00 00 00 01 ff ff ff 83"),
        )

    def test_set_mode_is_type_command_id_and_mode_byte(self):
        self.assertEqual(encode_set_mode(0x12345678, True),
                         bytes.fromhex("04 12 34 56 78 01"))
        self.assertEqual(encode_set_mode(1, False),
                         bytes.fromhex("04 00 00 00 01 00"))

    def test_ota_check_is_one_type_byte(self):
        self.assertEqual(encode_ota_check(), bytes.fromhex("05"))

    def test_ack_requires_type_status_and_exact_length(self):
        self.assertEqual(
            decode_ack(bytes.fromhex("03 12 34 56 78 01")),
            (0x12345678, True),
        )
        self.assertEqual(
            decode_ack(bytes.fromhex("03 12 34 56 78 00")),
            (0x12345678, False),
        )
        self.assertIsNone(decode_ack(bytes.fromhex("02 12 34 56 78 01")))
        self.assertIsNone(decode_ack(bytes.fromhex("03 12 34 56 78 02")))
        self.assertIsNone(decode_ack(bytes.fromhex("03 12 34 56 78")))

    def test_telemetry_matches_protocol_document_example(self):
        self.assertEqual(decode_telemetry(bytes.fromhex("01 01 00 00 08 66 00")),
                         (1, 2150, False))
        self.assertEqual(decode_telemetry(bytes.fromhex("01 01 00 00 08 66 01")),
                         (1, 2150, True))

    def test_telemetry_temperature_is_signed(self):
        self.assertEqual(decode_telemetry(bytes.fromhex("01 09 ff ff ff 83 00")),
                         (9, -125, False))

    def test_telemetry_rejects_malformed_payloads(self):
        for payload in ("01 01 00 00 08 66",        # too short
                        "01 01 00 00 08 66 00 00",  # too long
                        "02 01 00 00 08 66 00",     # wrong message type
                        "01 00 00 00 08 66 00",     # room 0
                        "01 0a 00 00 08 66 00",     # room 10
                        "01 01 00 00 08 66 02"):    # reserved flag bit set
            with self.subTest(payload=payload):
                self.assertIsNone(decode_telemetry(bytes.fromhex(payload)))


if __name__ == "__main__":
    unittest.main()
