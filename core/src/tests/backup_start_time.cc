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

#include "dird/job.h"

using directordaemon::GetBackupStartTime;
using directordaemon::SetLastBackupEndTime;

namespace {
time_t StartOfNextSecond()
{
  const time_t before = time(nullptr);
  time_t now = before;
  while (now == before) {
    Bmicrosleep(0, 1000);
    now = time(nullptr);
  }
  return now;
}

// Retried, as a delayed test can miss the second.
bool StartsInTheSameSecond(const std::string& end_client,
                           time_t end_time_offset,
                           const std::string& start_client)
{
  for (int i = 0; i < 5; ++i) {
    const time_t now = StartOfNextSecond();
    SetLastBackupEndTime(end_client, now + end_time_offset);
    if (GetBackupStartTime(start_client) == now) { return true; }
  }
  return false;
}
}  // namespace

TEST(BackupStartTime, IsAfterTheSecondInWhichTheLastBackupEnded)
{
  for (int i = 0; i < 3; ++i) {
    const time_t end_time = time(nullptr);
    SetLastBackupEndTime("same-second", end_time);
    EXPECT_GT(GetBackupStartTime("same-second"), end_time);
  }
}

TEST(BackupStartTime, DoesNotWaitWhenTheLastBackupEndedEarlier)
{
  EXPECT_TRUE(StartsInTheSameSecond("earlier", -1, "earlier"));
}

TEST(BackupStartTime, DoesNotWaitForTheBackupOfAnotherClient)
{
  EXPECT_TRUE(StartsInTheSameSecond("client", 0, "other-client"));
}

// The clock was set back after the last backup ended.
TEST(BackupStartTime, DoesNotWaitForAnEndTimeInTheFuture)
{
  EXPECT_TRUE(StartsInTheSameSecond("future", 3600, "future"));
}

TEST(BackupStartTime, KeepsTheLatestEndTime)
{
  const time_t end_time = time(nullptr);
  SetLastBackupEndTime("latest", end_time);
  SetLastBackupEndTime("latest", end_time - 1);
  EXPECT_GT(GetBackupStartTime("latest"), end_time);
}

TEST(BackupStartTime, ReplacesAnEndTimeInTheFuture)
{
  const time_t end_time = time(nullptr);
  SetLastBackupEndTime("replaced", end_time + 3600);
  SetLastBackupEndTime("replaced", end_time);
  EXPECT_GT(GetBackupStartTime("replaced"), end_time);
}
