#!/usr/bin/env python3
#   BAREOS® - Backup Archiving REcovery Open Sourced
#
#   Copyright (C) 2026-2026 Bareos GmbH & Co. KG
#
#   This program is Free Software; you can redistribute it and/or
#   modify it under the terms of version three of the GNU Affero General Public
#   License as published by the Free Software Foundation and included
#   in the file LICENSE.
#
#   This program is distributed in the hope that it will be useful, but
#   WITHOUT ANY WARRANTY; without even the implied warranty of
#   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
#   Affero General Public License for more details.
#
#   You should have received a copy of the GNU Affero General Public License
#   along with this program; if not, write to the Free Software
#   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
#   02110-1301, USA.

import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = pathlib.Path(__file__).resolve().parents[1] / "embed_assets.py"
sys.path.insert(0, str(SCRIPT.parent))
import embed_assets


class EmbedAssetsTest(unittest.TestCase):
    def test_known_types_are_embedded(self):
        with tempfile.TemporaryDirectory() as temp:
            root = pathlib.Path(temp)
            dist = root / "dist"
            (dist / "assets").mkdir(parents=True)
            (dist / "assets" / "index-1_~.HTML").write_text("hello")
            output = root / "assets.cc"
            result = subprocess.run(
                [sys.executable, SCRIPT, dist, output], capture_output=True, text=True
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('"text/html; charset=utf-8"', output.read_text())
            self.assertIn('"/assets/index-1_~.HTML"', output.read_text())

    def test_unknown_types_fail_without_overwriting_output(self):
        for name in ("font.unknown", "no-extension"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temp:
                root = pathlib.Path(temp)
                dist = root / "dist"
                dist.mkdir()
                (dist / name).write_text("data")
                output = root / "assets.cc"
                output.write_text("unchanged")
                result = subprocess.run(
                    [sys.executable, SCRIPT, dist, output],
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(name, result.stderr)
                self.assertEqual(output.read_text(), "unchanged")

    def test_invalid_paths_fail_even_with_optimization(self):
        for name in (
            'quote".html',
            "space name.html",
            "hash#.html",
            "back\\slash.html",
            "percent%20.html",
            "é.html",
        ):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as temp:
                root = pathlib.Path(temp)
                dist = root / "dist"
                dist.mkdir()
                (dist / name).write_text("data")
                output = root / "assets.cc"
                result = subprocess.run(
                    [sys.executable, "-O", SCRIPT, dist, output],
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("Invalid asset path:", result.stderr)
                self.assertFalse(output.exists())

    def test_invalid_mime_type_fails(self):
        with patch.dict(embed_assets.MIME_MAP, {".html": 'text/"html'}):
            with self.assertRaisesRegex(SystemExit, "Invalid MIME type"):
                embed_assets.mime_for("index.html")


if __name__ == "__main__":
    unittest.main()
