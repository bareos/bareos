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
  std::atomic<int> fd{dev.d_open(volume_path.c_str(), 0, 0750)};
  ASSERT_GE(fd.load(), 0);

  std::atomic<bool> done{false};
  std::atomic<bool> close_failed{false};
  std::atomic<bool> reopen_failed{false};
  std::atomic<bool> reader_started{false};
  bool reader_succeeded = false;
  std::thread closer([&] {
    while (!reader_started && !done) { std::this_thread::yield(); }
    for (int i = 0; i < 10000 && !done; ++i) {
      if (dev.d_close(fd.load()) != 0) {
        close_failed = true;
        break;
      }

      int reopened_fd = dev.d_open(volume_path.c_str(), 0, 0750);
      if (reopened_fd < 0) {
        reopen_failed = true;
        break;
      }
      fd = reopened_fd;
    }
    done = true;
  });

  std::thread reader([&] {
    char buffer[4096];
    if (dev.d_read(fd.load(), buffer, sizeof(buffer)) < 0) {
      done = true;
      return;
    }
    reader_succeeded = true;
    reader_started = true;
    while (!done) { dev.d_read(fd.load(), buffer, sizeof(buffer)); }
  });
  closer.join();
  reader.join();

  EXPECT_FALSE(close_failed) << "Closing the current volume failed";
  EXPECT_FALSE(reopen_failed) << "Reopening the volume failed";
  EXPECT_TRUE(reader_succeeded) << "No reads succeeded";
  std::filesystem::remove_all(dir);
}
