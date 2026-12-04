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
   along with this program; if not, write to the Free Software Foundation,
   Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
*/

#include "include/bareos.h"

#include "gtest/gtest.h"
#include <cerrno>
#include <fcntl.h>
#include <type_traits>
#include <utility>
#include "lib/raii_fd.h"

static_assert(!std::is_copy_constructible_v<raii_fd>);
static_assert(!std::is_copy_assignable_v<raii_fd>);
static_assert(std::is_nothrow_move_constructible_v<raii_fd>);
static_assert(std::is_nothrow_move_assignable_v<raii_fd>);

TEST(RaiiFdTest, TransfersAndClosesDescriptors)
{
  int descriptors[2];
  ASSERT_EQ(pipe(descriptors), 0);
  {
    raii_fd reader{descriptors[0]};
    raii_fd writer{descriptors[1]};
    {
      raii_fd moved{std::move(reader)};
      EXPECT_FALSE(reader);
      EXPECT_EQ(moved.fileno(), descriptors[0]);
      moved = std::move(writer);
      EXPECT_EQ(moved.fileno(), descriptors[1]);
      EXPECT_EQ(writer.fileno(), descriptors[0]);
    }
    EXPECT_EQ(fcntl(descriptors[1], F_GETFD), -1);
    EXPECT_EQ(errno, EBADF);
    EXPECT_NE(fcntl(descriptors[0], F_GETFD), -1);
  }
  EXPECT_EQ(fcntl(descriptors[0], F_GETFD), -1);
  EXPECT_EQ(errno, EBADF);
}

TEST(RaiiFdTest, ReleaseTransfersOwnershipToCaller)
{
  int descriptors[2];
  ASSERT_EQ(pipe(descriptors), 0);
  int released;
  {
    raii_fd reader{descriptors[0]};
    raii_fd writer{descriptors[1]};
    released = reader.release();
    EXPECT_FALSE(reader);
    EXPECT_EQ(released, descriptors[0]);
  }
  EXPECT_NE(fcntl(released, F_GETFD), -1);
  EXPECT_EQ(close(released), 0);
}
