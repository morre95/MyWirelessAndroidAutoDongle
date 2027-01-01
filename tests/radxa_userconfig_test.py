# SPDX-License-Identifier: MIT
"""Run the built D80 driver's parser and capture its TX power request on the host."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from radxa_wireless_driver_test import DRIVER
from radxa_wireless_firmware_test import FIRMWARE_DIR

FDRV = DRIVER / "aic8800_fdrv"
CONFIG = FIRMWARE_DIR / "aic_userconfig_8800d80.txt"


def host_source():
    """Compile the pinned source with the chip ID fixed and firmware transport stubbed."""
    header = (FDRV / "lmac_msg.h").read_text()
    platform = (FDRV / "rwnx_platform.c").read_text()
    tx = (FDRV / "rwnx_msg_tx.c").read_text()

    def function(source, name):
        # All selected definitions in the pinned SDK start and end at column zero.
        match = re.search(rf"^(?:static )?\w+\s+{name}\(.*?^}}", source, re.M | re.S)
        if not match:
            raise ValueError(f"Missing driver function {name}")
        return match.group()

    return "\n".join([
        """
        #include <errno.h>
        #include <stdbool.h>
        #include <stdint.h>
        #include <stdio.h>
        #include <string.h>
        typedef int8_t s8_l;
        typedef uint8_t u8_l;
        #define AICWFDBG(...)
        #define RWNX_DBG(...)
        #define printk(...)
        enum { PRODUCT_ID_AIC8800D80, PRODUCT_ID_AIC8800D80X2,
               PRODUCT_ID_AIC8800DC, PRODUCT_ID_AIC8800DW };
        struct rwnx_hw { int chipid; } chip = { PRODUCT_ID_AIC8800D80 };
        struct rwnx_plat { struct rwnx_hw *sdiodev; } board = { &chip };
        """,
        header[header.rindex("typedef struct", 0, header.index("} txpwr_lvl_conf_t;")):
               header.index("struct mm_set_txpwr_ofst_req")],
        platform[platform.index("//Parser state"):platform.index("#ifdef CONFIG_POWER_LIMIT")],
        function(platform, "rwnx_atoi"),
        function(platform, "rwnx_plat_nvram_set_value_v3"),
        function(platform, "rwnx_plat_userconfig_parsing3"),
        function(platform, "get_userconfig_txpwr_loss"),
        function(platform, "get_userconfig_txpwr_lvl_v3_in_fdrv"),
        function(platform, "get_txpwr_max"),
        """
        static struct mm_set_txpwr_lvl_req request;
        #define rwnx_msg_zalloc(...) (&request)
        #define rwnx_msg_free(...)
        #define rwnx_send_msg(...) 0
        """,
        function(tx, "rwnx_send_txpwr_lvl_v3_req"),
        """
        int main(void) {
            char data[8192];
            int size = fread(data, 1, sizeof(data), stdin);
            g_rwnx_plat = &board;
            if (rwnx_plat_userconfig_parsing3(data, size))
                return 1;
            if (rwnx_send_txpwr_lvl_v3_req(&chip))
                return 2;
            fwrite(&request.txpwr_lvl_v3, sizeof(request.txpwr_lvl_v3), 1, stdout);
            putchar(get_txpwr_max(0));
            return 0;
        }
        """,
    ])


class UserconfigTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.program = Path(tmp.name) / "d80-config"
        subprocess.run(["cc", "-Werror", "-x", "c", "-", "-o", cls.program],
                       text=True, input=host_source(), check=True)
        cls.config = CONFIG.read_bytes()

    def parse(self, config):
        return subprocess.run([self.program], input=config, capture_output=True, timeout=5)

    def test_power_request_uses_unset_column_and_per_band_loss(self):
        rates = []
        for line in self.config.splitlines():
            if line.startswith(b"lvl_11"):
                name, fields = line.split(b"=")
                columns = list(map(int, fields.split()))
                self.assertEqual(len(columns), 5, name)
                self.assertEqual(columns[-1], min(columns), name)
                rates.append(columns[-1] - (2 if name.endswith(b"_2g4") else 5))
        self.assertEqual(len(rates), 64)
        result = self.parse(self.config)
        self.assertEqual(result.returncode, 0, result.stderr)
        # V3 wire order follows the file, with four unused 11a slots before 6 Mbps.
        expected = bytes([1, *rates[:34]]) + b"\x80" * 4 + bytes(rates[34:])
        self.assertEqual(result.stdout[:-1], expected)
        self.assertEqual(result.stdout[-1], 13)

    def test_incomplete_or_invalid_power_row_rejects_the_config(self):
        row = next(line for line in self.config.splitlines() if line.startswith(b"lvl_11"))
        for replacement in (b"", row.split(b"=")[0] + b"=18", row.rsplit(None, 1)[0],
                            row + b" 15", row[:-2] + b"xx", row[:-2] + b"999"):
            with self.subTest(row=replacement):
                result = self.parse(self.config.replace(row, replacement))
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, b"")

    def test_incomplete_table_cannot_leave_default_power_levels(self):
        for config in (b"", self.config.split(b"# txpwr_loss")[0],
                       self.config.replace(b"lvl_11a_6m_5g=", b"lvl_11a_9m_5g="),
                       self.config.replace(b"loss_enable_5g=1", b"loss_value_5g=1")):
            with self.subTest(size=len(config)):
                self.assertEqual(self.parse(config).returncode, 1)


if __name__ == "__main__":
    unittest.main()
