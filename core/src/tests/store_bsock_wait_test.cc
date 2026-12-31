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

#include "include/jcr.h"
#include "lib/bsock_tcp.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace {

static void TestFreeJcr(JobControlRecord*) {}

class StoreBsockWaitTest : public ::testing::Test {
 protected:
  void SetUp() override
  {
    jcr = std::make_shared<JobControlRecord>();
    InitJcr(jcr, TestFreeJcr);
  }

  void TearDown() override { jcr.reset(); }

  std::shared_ptr<JobControlRecord> jcr;
};

// The polling wait has to return the socket as soon as another thread publishes
// it via PublishStoreBsock(), without waiting for the full timeout.
TEST_F(StoreBsockWaitTest, ReturnsSocketWhenSetWithinTimeout)
{
  auto socket = std::make_unique<BareosSocketTCP>();
  BareosSocket* sd = socket.get();

  std::thread setter([jcr = jcr, sd] {
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    jcr->PublishStoreBsock(sd);
  });

  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(jcr->WaitForStoreBsock(5), sd);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);

  setter.join();
  EXPECT_LT(elapsed.count(), 1000);
}

// If the socket never appears, the wait has to give up after the timeout.
TEST_F(StoreBsockWaitTest, ReturnsNullOnTimeout)
{
  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(jcr->WaitForStoreBsock(1), nullptr);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);

  EXPECT_GE(elapsed.count(), 800);
}

// A canceled job has to bail out of the wait immediately.
TEST_F(StoreBsockWaitTest, ReturnsNullWhenCanceled)
{
  jcr->setJobStatus(JS_Canceled);

  const auto start = std::chrono::steady_clock::now();
  EXPECT_EQ(jcr->WaitForStoreBsock(60), nullptr);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start);

  EXPECT_LT(elapsed.count(), 500);
}

// Cancellation must flag an already published socket as timed out and
// terminated, so any in-flight I/O on it stops.
TEST_F(StoreBsockWaitTest, CancelStoreBsockMarksSocketTimedOutAndTerminated)
{
  auto socket = std::make_unique<BareosSocketTCP>();
  BareosSocket* sd = socket.get();

  jcr->PublishStoreBsock(sd);
  EXPECT_FALSE(sd->IsTimedOut());
  EXPECT_FALSE(sd->IsTerminated());

  jcr->CancelStoreBsock();

  EXPECT_TRUE(sd->IsTimedOut());
  EXPECT_TRUE(sd->IsTerminated());
}

}  // namespace
