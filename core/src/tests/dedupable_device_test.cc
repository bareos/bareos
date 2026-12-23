/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2026-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation and included
   in the file LICENSE.

   This program is distributed in the hope that it will be useful, but
   WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
   Affero General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/

#include "gtest/gtest.h"
#include "include/bareos.h"
#include "stored/backends/dedupable_device.h"

#include <atomic>
#include <filesystem>
#include <thread>
#include <vector>
#include <unistd.h>

using namespace storagedaemon;

/* A reader must never observe a volume that is being closed.  The device
 * checks for an open volume and uses it in separate steps, so closing the
 * volume in between used to hand the reader a destroyed volume. */
TEST(DedupDevice, ReadWhileVolumeIsClosedAndReopened)
{
  auto dir = std::filesystem::temp_directory_path()
             / ("dedup-device-test-" + std::to_string(getpid()));
  std::filesystem::create_directories(dir);
  auto volume_path = (dir / "volume").string();
  dedup::volume::create_new(0750, volume_path.c_str(), 16 * 1024);

  dedup_device dev;
  dev.open_mode = DeviceMode::OPEN_READ_WRITE;
  int fd = dev.d_open(volume_path.c_str(), 0, 0750);
  ASSERT_GE(fd, 0);

  std::atomic<bool> done{false};
  std::thread closer([&] {
    for (int i = 0; i < 300000 && !done; ++i) {
      dev.d_close(fd);
      dev.d_open(volume_path.c_str(), 0, 0750);
    }
    done = true;
  });

  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      char buffer[4096];
      while (!done) { dev.d_read(fd, buffer, sizeof(buffer)); }
    });
  }
  closer.join();
  for (auto& reader : readers) { reader.join(); }

  std::filesystem::remove_all(dir);
}
