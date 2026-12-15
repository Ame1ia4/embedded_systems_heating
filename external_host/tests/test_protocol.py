import unittest

from external_host.protocol import decode_ack, encode_set_mode, encode_set_threshold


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


if __name__ == "__main__":
    unittest.main()
