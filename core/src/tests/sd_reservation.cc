/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2007-2011 Free Software Foundation Europe e.V.
   Copyright (C) 2011-2012 Planets Communications B.V.
   Copyright (C) 2013-2026 Bareos GmbH & Co. KG

   This program is Free Software; you can redistribute it and/or
   modify it under the terms of version three of the GNU Affero General Public
   License as published by the Free Software Foundation, which is
   listed in the file LICENSE.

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

#include <chrono>
#include <future>
#include <thread>

#define STORAGE_DAEMON 1
#include "include/jcr.h"
#include "lib/crypto_cache.h"
#include "lib/edit.h"
#include "lib/parse_conf.h"
#include "stored/device_control_record.h"
#include "stored/sd_device_control_record.h"
#include "stored/acquire.h"
#include "stored/stored_jcr_impl.h"
#include "stored/mac.h"
#include "stored/job.h"
#include "stored/sd_plugins.h"
#include "stored/sd_stats.h"
#include "stored/stored.h"
#include "stored/stored_globals.h"
#include "stored/vol_mgr.h"
#include "stored/wait.h"
#include "stored/sd_backends.h"
#include "stored/acquire.h"
#include "stored/lock.h"

#include "bsock_mock.h"

using ::testing::Assign;
using ::testing::DoAll;
using ::testing::Return;
using namespace storagedaemon;

namespace storagedaemon {
/* import this to parse the config */
extern bool ParseSdConfig(const char* configfile, int exit_code);
}  // namespace storagedaemon

class ReservationTest : public ::testing::Test {
  void SetUp() override;
  void TearDown() override;
};

void ReservationTest::SetUp()
{
  OSDependentInit();

  /* configfile is a global char* from stored_globals.h */
  configfile = strdup("configs/sd_reservation/");
  my_config = InitSdConfig(configfile, M_CONFIG_ERROR);
  ParseSdConfig(configfile, M_CONFIG_ERROR);
  /* we do not run CheckResources() here, so take care the test configuration
   * is not broken. Also autochangers will not work. */

  InitReservationsLock();
  CreateVolumeLists();
}
void ReservationTest::TearDown()
{
  FreeVolumeLists();

  {
    DeviceResource* d = nullptr;
    foreach_res (d, R_DEVICE) {
      Dmsg1(10, "Term device %s\n", d->archive_device_string);
      if (d->dev) {
        d->dev->ClearVolhdr();
        delete d->dev;
        d->dev = nullptr;
      }
    }
  }

  if (configfile) { free(configfile); }
  if (my_config) { delete my_config; }

  TermReservationsLock();
}

/* wrap JobControlRecord into something we can put into a unique_ptr */
struct TestJob {
  JobControlRecord* jcr;

  TestJob() = delete;
  TestJob(uint32_t jobid)
  {
    jcr = NewStoredJcr();
    jcr->JobId = jobid;
    jcr->sd_auth_key = strdup("no key set");
  }

  ~TestJob()
  {
    // set jobid = 0 before Free, so we don't try to
    // write a status file
    jcr->JobId = 0;

    // remove sockets so FreeJcr() doesn't clean up memory it doesn't own
    jcr->dir_bsock = nullptr;
    jcr->store_bsock = nullptr;
    jcr->file_bsock = nullptr;

    FreeJcr(jcr);
  }
};

class ReleaseTestDevice : public SpoolDevice {
 public:
  MOCK_METHOD(int, d_close, (int), (override));
  MOCK_METHOD(bool, d_flush, (DeviceControlRecord*), (override));
};

class FailedCloseMountDevice : public SpoolDevice {
 public:
  int d_close(int) override
  {
    ++close_calls;
    return -1;
  }
  int d_open(const char*, int, int) override
  {
    ++open_calls;
    return -1;
  }

  int close_calls{};
  int open_calls{};
};

class MountHandoffDevice : public SpoolDevice {
 public:
  int d_close(int) override
  {
    ++close_calls;
    return 0;
  }
  int d_open(const char*, int, int) override
  {
    ++open_calls;
    return -1;
  }
  MOCK_METHOD(bool, d_flush, (DeviceControlRecord*), (override));

  int close_calls{};
  int open_calls{};
};

class MountWriteTestDcr : public DeviceControlRecord {
 public:
  explicit MountWriteTestDcr(const char* volume_name = "next volume")
  {
    bstrncpy(volume_name_, volume_name, sizeof(volume_name_));
  }
  bool DirFindNextAppendableVolume() override
  {
    setVolCatName(volume_name_);
    return true;
  }
  bool DirGetVolumeInfo(get_vol_info_rw) override
  {
    bstrncpy(VolumeName, volume_name_, sizeof(VolumeName));
    setVolCatName(volume_name_);
    setVolCatInfo(true);
    return true;
  }
  bool DirAskSysopToMountVolume(int) override { return false; }

 private:
  char volume_name_[MAX_NAME_LENGTH]{};
};

TEST_F(ReservationTest, MountNextWriteVolumeStopsWhenClosingCurrentDeviceFails)
{
  auto job = std::make_unique<TestJob>(113u);
  DeviceResource resource{};
  FailedCloseMountDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "failed close device");
  device.archive_device_string = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.archive_device_string, "/tmp/failed-close-device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  MountWriteTestDcr dcr;
  dcr.jcr = job->jcr;
  dcr.SetDev(&device);
  dcr.device_resource = &resource;
  device.device_resource = &resource;

  device.dblock(BST_DOING_ACQUIRE);
  EXPECT_FALSE(dcr.MountNextWriteVolume());
  EXPECT_EQ(device.close_calls, 1);
  EXPECT_EQ(device.open_calls, 0)
      << "Must not mount a replacement volume after close failure";
  device.dunblock();
}

TEST_F(ReservationTest, MountStopsWhenUnloadingDeviceCloseFails)
{
  auto job = std::make_unique<TestJob>(122u);
  DeviceResource resource{};
  FailedCloseMountDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "unload close failure device");
  device.archive_device_string = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.archive_device_string, "/tmp/unload-close-failure-device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  device.SetUnload();
  MountWriteTestDcr dcr;
  dcr.jcr = job->jcr;
  dcr.SetDev(&device);
  dcr.device_resource = &resource;
  device.device_resource = &resource;

  device.dblock(BST_DOING_ACQUIRE);
  EXPECT_FALSE(dcr.MountNextWriteVolume());
  EXPECT_EQ(device.close_calls, 1);
  EXPECT_EQ(device.open_calls, 0)
      << "Must not mount a replacement volume after unload close failure";
  device.dunblock();
}

TEST_F(ReservationTest, WaitForDeviceWritersToFinishWaitsForReleaseFlush)
{
  auto releasing_job = std::make_unique<TestJob>(114u);
  auto acquiring_job = std::make_unique<TestJob>(115u);
  ReleaseTestDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "shared handoff device");
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 1;
  DeviceResource resource{};
  auto* releasing_dcr = new DeviceControlRecord;
  releasing_dcr->jcr = releasing_job->jcr;
  releasing_dcr->SetDev(&device);
  releasing_dcr->device_resource = &resource;
  releasing_dcr->keep_dcr = true;

  std::promise<void> flush_started;
  std::promise<void> finish_flush;
  auto finish_flush_future = finish_flush.get_future().share();
  EXPECT_CALL(device, d_close(42)).WillOnce(Return(0));
  EXPECT_CALL(device, d_flush(releasing_dcr))
      .WillOnce([&](DeviceControlRecord*) {
        flush_started.set_value();
        finish_flush_future.wait();
        return false;
      });

  device.dblock(BST_DOING_ACQUIRE);
  auto acquisition = std::async(std::launch::async, [&] {
    return WaitForDeviceWritersToFinish(&device, acquiring_job->jcr);
  });

  bool acquisition_unblocked = false;
  const auto deadline
      = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    device.Lock();
    acquisition_unblocked = device.blocked() == BST_NOT_BLOCKED;
    device.Unlock();
    if (acquisition_unblocked) { break; }
    std::this_thread::yield();
  }
  EXPECT_TRUE(acquisition_unblocked);

  auto release = std::async(std::launch::async, [releasing_dcr] {
    return ReleaseDevice(releasing_dcr);
  });
  EXPECT_EQ(flush_started.get_future().wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_EQ(acquisition.wait_for(std::chrono::milliseconds(0)),
            std::future_status::timeout)
      << "Acquisition must wait until the existing writer flushes";

  finish_flush.set_value();
  EXPECT_FALSE(release.get());
  EXPECT_TRUE(releasing_job->jcr->IsJobCanceled());
  EXPECT_TRUE(acquisition.get());
  EXPECT_EQ(device.num_writers, 0);
  EXPECT_EQ(device.blocked(), BST_DOING_ACQUIRE);
  device.dunblock();
  FreeDeviceControlRecord(releasing_dcr);
}

TEST_F(ReservationTest, RecoveryMountKeepsOtherWritersBlocked)
{
  auto job = std::make_unique<TestJob>(121u);
  DeviceResource resource{};
  FailedCloseMountDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "recovery device");
  device.archive_device_string = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.archive_device_string, "/tmp/recovery-device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 2;
  device.SetUnload();
  device.SetAteot();
  MountWriteTestDcr dcr;
  dcr.jcr = job->jcr;
  dcr.SetDev(&device);
  dcr.device_resource = &resource;
  device.device_resource = &resource;

  device.dblock(BST_DOING_ACQUIRE);
  EXPECT_FALSE(dcr.MountNextWriteVolume(true));
  EXPECT_EQ(device.close_calls, 1);
  EXPECT_EQ(device.open_calls, 0);
  EXPECT_EQ(device.num_writers, 2);
  EXPECT_EQ(device.blocked(), BST_DOING_ACQUIRE);
  device.dunblock();
}

TEST_F(ReservationTest, WaitForDeviceWritersToFinishReportsCloseFailure)
{
  auto releasing_job = std::make_unique<TestJob>(117u);
  auto acquiring_job = std::make_unique<TestJob>(118u);
  ReleaseTestDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "failing handoff device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 1;
  DeviceResource resource{};
  auto* releasing_dcr = new DeviceControlRecord;
  releasing_dcr->jcr = releasing_job->jcr;
  releasing_dcr->SetDev(&device);
  releasing_dcr->device_resource = &resource;
  releasing_dcr->keep_dcr = true;

  EXPECT_CALL(device, d_close(42)).WillOnce(Return(-1));
  EXPECT_CALL(device, d_flush(releasing_dcr)).WillOnce(Return(true));

  device.dblock(BST_DOING_ACQUIRE);
  auto acquisition = std::async(std::launch::async, [&] {
    return WaitForDeviceWritersToFinish(&device, acquiring_job->jcr);
  });

  bool acquisition_unblocked = false;
  const auto deadline
      = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    device.Lock();
    acquisition_unblocked = device.blocked() == BST_NOT_BLOCKED;
    device.Unlock();
    if (acquisition_unblocked) { break; }
    std::this_thread::yield();
  }
  ASSERT_TRUE(acquisition_unblocked);

  auto release = std::async(std::launch::async, [releasing_dcr] {
    return ReleaseDevice(releasing_dcr);
  });
  EXPECT_FALSE(release.get());
  EXPECT_FALSE(acquisition.get());
  EXPECT_EQ(device.close_failure_count, 1);
  device.dunblock();
  FreeDeviceControlRecord(releasing_dcr);
}

TEST_F(ReservationTest, MountReusesOpenVolumeWithActiveWriters)
{
  auto job = std::make_unique<TestJob>(116u);
  DeviceResource resource{};
  FailedCloseMountDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "shared append device");
  device.archive_device_string = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.archive_device_string, "/tmp/shared-append-device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 1;
  bstrncpy(device.VolHdr.VolumeName, "current volume",
           sizeof(device.VolHdr.VolumeName));
  device.SetLabeled();
  device.SetAppend();
  MountWriteTestDcr dcr("current volume");
  dcr.jcr = job->jcr;
  dcr.SetDev(&device);
  dcr.device_resource = &resource;
  device.device_resource = &resource;

  device.dblock(BST_DOING_ACQUIRE);
  EXPECT_TRUE(dcr.MountNextWriteVolume());
  EXPECT_EQ(device.close_calls, 0);
  EXPECT_EQ(device.open_calls, 0);
  device.dunblock();
}

TEST_F(ReservationTest, MountWaitsForWriterFlushBeforeReplacingVolume)
{
  auto acquiring_job = std::make_unique<TestJob>(119u);
  auto releasing_job = std::make_unique<TestJob>(120u);
  DeviceResource resource{};
  MountHandoffDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "volume handoff device");
  device.archive_device_string = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.archive_device_string, "/tmp/volume-handoff-device");
  device.errmsg = GetPoolMemory(PM_MESSAGE);
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 1;
  bstrncpy(device.VolHdr.VolumeName, "current volume",
           sizeof(device.VolHdr.VolumeName));
  device.SetLabeled();
  device.SetAppend();
  device.device_resource = &resource;

  MountWriteTestDcr acquiring_dcr("next volume");
  acquiring_dcr.jcr = acquiring_job->jcr;
  acquiring_dcr.SetDev(&device);
  acquiring_dcr.device_resource = &resource;

  auto* releasing_dcr = new DeviceControlRecord;
  releasing_dcr->jcr = releasing_job->jcr;
  releasing_dcr->SetDev(&device);
  releasing_dcr->device_resource = &resource;
  releasing_dcr->keep_dcr = true;

  std::promise<void> flush_started;
  std::promise<void> finish_flush;
  auto flush_started_future = flush_started.get_future();
  auto finish_flush_future = finish_flush.get_future().share();
  EXPECT_CALL(device, d_flush(releasing_dcr))
      .WillOnce([&](DeviceControlRecord*) {
        flush_started.set_value();
        finish_flush_future.wait();
        return true;
      });

  device.dblock(BST_DOING_ACQUIRE);
  auto mount = std::async(std::launch::async,
                          [&] { return acquiring_dcr.MountNextWriteVolume(); });

  bool acquisition_unblocked = false;
  const auto deadline
      = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    device.Lock();
    acquisition_unblocked = device.blocked() == BST_NOT_BLOCKED;
    device.Unlock();
    if (acquisition_unblocked) { break; }
    std::this_thread::yield();
  }
  ASSERT_TRUE(acquisition_unblocked);

  auto release = std::async(std::launch::async, [releasing_dcr] {
    return ReleaseDevice(releasing_dcr);
  });
  EXPECT_EQ(flush_started_future.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_EQ(mount.wait_for(std::chrono::milliseconds(0)),
            std::future_status::timeout)
      << "The replacement mount must wait for the finishing writer's flush";
  EXPECT_EQ(device.close_calls, 0);
  EXPECT_EQ(device.open_calls, 0);

  finish_flush.set_value();
  EXPECT_TRUE(release.get());
  EXPECT_FALSE(mount.get());
  EXPECT_EQ(device.close_calls, 1);
  EXPECT_GT(device.open_calls, 0);
  device.dunblock();
  FreeDeviceControlRecord(releasing_dcr);
}

TEST_F(ReservationTest, ReleaseWaitsForAnotherJobsAcquisition)
{
  // Release must not close a volume while another job is acquiring it.
  for (bool acquired : {false, true}) {
    SCOPED_TRACE(acquired);
    auto job = std::make_unique<TestJob>(111u);
    ReleaseTestDevice device;
    device.prt_name = GetPoolMemory(PM_FNAME);
    PmStrcpy(device.prt_name, "shared acquisition device");
    device.fd = 42;
    device.norewindonclose = true;
    device.num_writers = 1;
    DeviceResource resource{};
    auto* dcr = new DeviceControlRecord;
    dcr->jcr = job->jcr;
    dcr->SetDev(&device);
    dcr->device_resource = &resource;
    dcr->keep_dcr = true;
    EXPECT_CALL(device, d_close(42)).WillOnce(Return(0));
    EXPECT_CALL(device, d_flush(dcr)).WillOnce([&](DeviceControlRecord*) {
      const int status = pthread_mutex_trylock(&device.mutex_);
      EXPECT_EQ(status, 0) << "Flush must not hold the device mutex";
      if (status == 0) {
        EXPECT_EQ(device.blocked(), BST_RELEASING);
        EXPECT_TRUE(pthread_equal(device.no_wait_id, pthread_self()));
        device.Unlock();
      }
      return true;
    });

    device.dblock(BST_DOING_ACQUIRE);
    auto release
        = std::async(std::launch::async, [dcr] { return ReleaseDevice(dcr); });

    int waiting_threads = 0;
    // Wait up to five seconds for release to block; exit early if it completes.
    const auto deadline
        = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
      device.Lock();
      waiting_threads = device.num_waiting;
      device.Unlock();
      if (waiting_threads > 0
          || release.wait_for(std::chrono::milliseconds(0))
                 == std::future_status::ready) {
        break;
      }
      std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);

    device.Lock();
    const int writers_during_acquisition = device.num_writers;
    const bool open_during_acquisition = device.IsOpen();
    if (acquired) { ++device.num_writers; }
    device.dunblock(true);

    EXPECT_TRUE(release.get());
    EXPECT_EQ(waiting_threads, 1)
        << "Release bypassed another job's acquisition block";
    EXPECT_EQ(writers_during_acquisition, 1);
    EXPECT_TRUE(open_during_acquisition)
        << "Release closed the volume while another job was acquiring it";
    EXPECT_EQ(device.num_writers, acquired ? 1 : 0);
    EXPECT_EQ(device.IsOpen(), acquired);
    device.close(nullptr);
    FreeDeviceControlRecord(dcr);
  }
}

TEST_F(ReservationTest, ReleaseCanFinishItsOwnDespoolingBlock)
{
  // A canceled job still owns its despooling block and must release it cleanly.
  auto job = std::make_unique<TestJob>(111u);
  job->jcr->setJobStatus(JS_Canceled);
  SpoolDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "despooling device");
  device.num_writers = 1;
  auto* dcr = new DeviceControlRecord;
  dcr->jcr = job->jcr;
  dcr->SetDev(&device);
  dcr->keep_dcr = true;

  device.dblock(BST_DESPOOLING);
  EXPECT_TRUE(ReleaseDevice(dcr));
  EXPECT_FALSE(device.IsBlocked());
  EXPECT_EQ(device.num_writers, 0);
  FreeDeviceControlRecord(dcr);
}

TEST_F(ReservationTest, ReleaseWaitsForAnotherJobsFlush)
{
  // The first release holds its release block throughout the flush.
  auto job = std::make_unique<TestJob>(111u);
  // Cancellation skips the second job's own flush to isolate the wait.
  auto canceled_job = std::make_unique<TestJob>(112u);
  canceled_job->jcr->setJobStatus(JS_Canceled);
  ReleaseTestDevice device;
  device.prt_name = GetPoolMemory(PM_FNAME);
  PmStrcpy(device.prt_name, "flushing device");
  device.fd = 42;
  device.norewindonclose = true;
  device.num_writers = 2;
  DeviceResource resource{};
  auto* dcr = new DeviceControlRecord;
  dcr->jcr = job->jcr;
  dcr->SetDev(&device);
  dcr->device_resource = &resource;
  dcr->keep_dcr = true;
  auto* canceled_dcr = new DeviceControlRecord;
  canceled_dcr->jcr = canceled_job->jcr;
  canceled_dcr->SetDev(&device);
  canceled_dcr->keep_dcr = true;

  std::promise<void> flushing;
  std::promise<void> finish_flush;
  auto finish = finish_flush.get_future();
  EXPECT_CALL(device, d_close(42)).WillOnce(Return(0));
  EXPECT_CALL(device, d_flush(dcr)).WillOnce([&](DeviceControlRecord*) {
    flushing.set_value();
    finish.wait();
    return true;
  });
  auto release
      = std::async(std::launch::async, [dcr] { return ReleaseDevice(dcr); });
  flushing.get_future().wait();
  auto canceled_release = std::async(std::launch::async, [canceled_dcr] {
    return ReleaseDevice(canceled_dcr);
  });

  int waiting_threads = 0;
  // Wait for the second release to block, bounded to prevent a hung test.
  const auto deadline
      = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  do {
    device.Lock();
    waiting_threads = device.num_waiting;
    device.Unlock();
    if (waiting_threads > 0
        || canceled_release.wait_for(std::chrono::milliseconds(0))
               == std::future_status::ready) {
      break;
    }
    std::this_thread::yield();
  } while (std::chrono::steady_clock::now() < deadline);
  device.Lock();
  const int writers_during_flush = device.num_writers;
  device.Unlock();
  finish_flush.set_value();

  EXPECT_TRUE(release.get());
  EXPECT_TRUE(canceled_release.get());
  EXPECT_EQ(waiting_threads, 1) << "Release bypassed another job's flush";
  EXPECT_EQ(writers_during_flush, 2);
  EXPECT_EQ(device.num_writers, 0);
  EXPECT_FALSE(device.IsOpen());
  FreeDeviceControlRecord(canceled_dcr);
  FreeDeviceControlRecord(dcr);
}

void WaitThenUnreserve(std::unique_ptr<TestJob>&);
void WaitThenUnreserve(std::unique_ptr<TestJob>&, std::chrono::milliseconds);
void WaitThenUnreserve(std::unique_ptr<TestJob>& job)
{
  WaitThenUnreserve(job, std::chrono::seconds(5));
}

void WaitThenUnreserve(std::unique_ptr<TestJob>& job,
                       std::chrono::milliseconds delay)
{
  std::this_thread::sleep_for(delay);
  job->jcr->sd_impl->dcr->UnreserveDevice();
  ReleaseDeviceCond();
}

static constexpr char kMountedAppendVolumeInfo[]
    = "1000 OK VolName=MountedVolume VolJobs=0 VolFiles=0 VolBlocks=0 "
      "VolBytes=0 VolMounts=0 VolErrors=0 VolWrites=0 MaxVolBytes=0 "
      "VolCapacityBytes=0 VolStatus=Append Slot=0 MaxVolJobs=0 "
      "MaxVolFiles=0 InChanger=1 VolReadTime=0 VolWriteTime=0 EndFile=0 "
      "EndBlock=0 LabelType=0 MediaId=1 EncryptionKey=dummy "
      "MinBlocksize=0 MaxBlocksize=0\n";

static std::string AppendVolumeInfo(std::string_view volume_name, int media_id)
{
  return "1000 OK VolName=" + std::string(volume_name)
         + " VolJobs=0 VolFiles=0 VolBlocks=0 VolBytes=0 VolMounts=0 "
           "VolErrors=0 VolWrites=0 MaxVolBytes=0 VolCapacityBytes=0 "
           "VolStatus=Append Slot=0 MaxVolJobs=0 MaxVolFiles=0 InChanger=1 "
           "VolReadTime=0 VolWriteTime=0 EndFile=0 EndBlock=0 LabelType=0 "
           "MediaId="
         + std::to_string(media_id)
         + " EncryptionKey=dummy MinBlocksize=0 MaxBlocksize=0\n";
}

static void ConfigureAppendStorage(TestJob& job,
                                   std::initializer_list<const char*> devices,
                                   const char* media_type = "File")
{
  auto& stores = job.jcr->sd_impl->dirstores;
  stores.clear();
  stores.emplace_back(true, "sssss", media_type, "ppppp", "ptptp");
  for (const auto* device : devices) {
    stores.front().device_names.push_back(device);
  }
}

TEST_F(ReservationTest, mac_run_stops_when_append_reservation_fails)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job = std::make_unique<TestJob>(111u);
  job->jcr->dir_bsock = bsock.get();
  ConfigureAppendStorage(*job, {});

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  DoMacRun(job->jcr);
  EXPECT_EQ(job->jcr->sd_impl->dcr, nullptr);
  EXPECT_EQ(job->jcr->getJobStatus(), JS_FatalError);
}

// Test that an illegal command passed to use_cmd will fail gracefully
TEST_F(ReservationTest, use_cmd_illegal)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job = std::make_unique<TestJob>(111u);

  job->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(), "illegal command"));

  EXPECT_CALL(*bsock, send()).Times(1).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job->jcr), false);
}

/*
 * Test that an illegal device command passed to use_cmd after the use storage
 * command will also fail gracefully
 */
TEST_F(ReservationTest, use_cmd_illegal_dev)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job = std::make_unique<TestJob>(111u);
  job->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=mtmtm pool_name=ppppp "
                           "pool_type=ptptp append=1 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "illegal device command"));

  EXPECT_CALL(*bsock, send()).Times(1).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job->jcr), false);
}

// Test reserving a device for read works correctly
TEST_F(ReservationTest, use_cmd_reserve_read_twice_success)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  auto job2 = std::make_unique<TestJob>(222u);
  job1->jcr->dir_bsock = job2->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=auto1"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=auto1"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=auto1dev2\n");

  bsock->recv();
  ASSERT_EQ(use_cmd(job2->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=auto1dev3\n");
}

// Test reserving broken device
TEST_F(ReservationTest, use_cmd_reserve_broken)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  job1->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single1"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), false);
  ASSERT_STREQ(bsock->msg,
               "3924 Device \"single1\" not in SD Device resources or no "
               "matching Media Type.\n");
}

// Test reserving device with wrong mediatype
TEST_F(ReservationTest, use_cmd_reserve_wrong_mediatype)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  job1->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single2"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), false);
  ASSERT_STREQ(bsock->msg,
               "3924 Device \"single2\" not in SD Device resources or no "
               "matching Media Type.\n");
}

// Test reserving a reserved device and wait for it to become free
TEST_F(ReservationTest, use_cmd_reserve_read_twice_wait)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  auto job2 = std::make_unique<TestJob>(222u);
  job1->jcr->dir_bsock = job2->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single3"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single3"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=single3\n");

  bsock->recv();
  auto _ = std::async(std::launch::async, [&job1] { WaitThenUnreserve(job1); });
  ASSERT_EQ(use_cmd(job2->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=single3\n");
}

TEST_F(ReservationTest, wait_for_device_times_out)
{
  auto job = std::make_unique<TestJob>(111u);
  int retries = 0;

  // No budget left, so the job must not wait any longer.
  job->jcr->sd_impl->device_wait_budget.remaining = std::chrono::seconds{0};

  ASSERT_EQ(WaitForDevice(job->jcr, retries, std::chrono::seconds{0}), false);
  ASSERT_EQ(retries, 1);
}

TEST_F(ReservationTest, wait_for_device_uses_total_wait_budget)
{
  auto job = std::make_unique<TestJob>(111u);
  int retries = 0;

  /* Two seconds of budget are spent by two waits that time out, because a
   * wait that times out always costs at least a second. */
  job->jcr->sd_impl->device_wait_budget.remaining = std::chrono::seconds{2};

  ASSERT_EQ(WaitForDevice(job->jcr, retries, std::chrono::seconds{0}), true);
  ASSERT_EQ(WaitForDevice(job->jcr, retries, std::chrono::seconds{0}), false);
  ASSERT_EQ(retries, 2);
}

// A contending job must acquire a device released during its short retry phase.
// Pause the second job at its second retry heartbeat, release the first job's
// reservation, then resume the retry and require successful acquisition. This
// ensures the test exercises contention rather than two uncontended requests.
TEST_F(ReservationTest, use_cmd_reserve_read_retries_before_waiting)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  auto job2 = std::make_unique<TestJob>(222u);
  job1->jcr->dir_bsock = job2->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single3"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(BSOCK_RECV(bsock.get(),
                           "use storage=sssss media_type=File pool_name=ppppp "
                           "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=single3"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  bool monitor_heartbeats = false;
  std::promise<void> second_retry_heartbeat;
  std::promise<void> allow_retry;
  auto second_retry_future = second_retry_heartbeat.get_future();
  auto allow_retry_future = allow_retry.get_future();
  int heartbeat_count = 0;

  EXPECT_CALL(*bsock, send()).WillRepeatedly([&] {
    if (monitor_heartbeats && bsock->message_length == BNET_HEARTBEAT
        && ++heartbeat_count == 2) {
      second_retry_heartbeat.set_value();
      allow_retry_future.wait();
    }
    return true;
  });

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=single3\n");

  bsock->recv();
  monitor_heartbeats = true;
  auto future
      = std::async(std::launch::async, [&job2] { return use_cmd(job2->jcr); });

  const bool reached_second_retry
      = second_retry_future.wait_for(std::chrono::seconds(5))
        == std::future_status::ready;

  job1->jcr->sd_impl->dcr->UnreserveDevice();
  ReleaseDeviceCond();
  allow_retry.set_value();

  ASSERT_EQ(future.wait_for(std::chrono::seconds(1)),
            std::future_status::ready);
  ASSERT_EQ(future.get(), true);
  ASSERT_TRUE(reached_second_retry);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=single3\n");
}

// Test append=1 reserving write-only devices only works correctly
TEST_F(ReservationTest, use_cmd_append_reserves_write_only)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  job1->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(
          BSOCK_RECV(bsock.get(),
                     "use storage=sssss media_type=FileRWOnly pool_name=ppppp "
                     "pool_type=ptptp append=1 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly2"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly2"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(BSOCK_RECV(
          bsock.get(),
          "1901 No Media."));  // response to DirFindNextAppendableVolume

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=writeonly1\n");
}

// An append candidate on another busy drive must trigger the mounted-volume
// retry without leaving the abandoned free-drive reservation behind.
TEST_F(ReservationTest, append_found_in_use_releases_retry_reservation)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  auto job2 = std::make_unique<TestJob>(222u);
  job1->jcr->dir_bsock = job2->jcr->dir_bsock = bsock.get();

  ConfigureAppendStorage(*job1, {"auto1dev2"});
  ConfigureAppendStorage(*job2, {"auto1dev3", "auto1dev2"});

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(
          bsock.get(),
          kMountedAppendVolumeInfo))  // DirFindNextAppendableVolume for job1
      .WillOnce(BSOCK_RECV(
          bsock.get(),
          kMountedAppendVolumeInfo))  // mounted volume is in use on auto1dev2
      .WillOnce(
          BSOCK_RECV(bsock.get(), "1901 No Media."));  // stop free-drive search

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  ASSERT_TRUE(TryReserveAfterUse(job1->jcr, true));
  ASSERT_STREQ(job1->jcr->sd_impl->dcr->dev->device_resource->resource_name_,
               "auto1dev2");
  ASSERT_STREQ(job1->jcr->sd_impl->dcr->VolumeName, "MountedVolume");

  auto* job2_dcr = new StorageDaemonDeviceControlRecord;
  SetupNewDcrDevice(job2->jcr, job2_dcr, nullptr, nullptr);
  job2_dcr->SetWillWrite();
  job2->jcr->sd_impl->dcr = job2_dcr;

  ReserveContext rctx{};
  rctx.append = true;
  rctx.store = &job2->jcr->sd_impl->dirstores.front();
  rctx.device_name
      = job2->jcr->sd_impl->dirstores.front().device_names.front().c_str();

  ASSERT_EQ(SearchResForDevice(job2->jcr, rctx), -1);
  ASSERT_TRUE(rctx.PreferMountedVols);
  ASSERT_FALSE(job2_dcr->IsReserved());
  ASSERT_EQ(job2_dcr->dev->NumReserved(), 0);
}

// A read-held volume cannot become an append candidate, so it must not trigger
// a retry that prefers volumes mounted on other devices.
TEST_F(ReservationTest, read_held_volume_does_not_trigger_append_retry)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto blocker = std::make_unique<TestJob>(111u);
  auto job = std::make_unique<TestJob>(222u);
  blocker->jcr->dir_bsock = job->jcr->dir_bsock = bsock.get();

  ConfigureAppendStorage(*job, {"writeonly1"}, "FileRWOnly");
  auto& store = job->jcr->sd_impl->dirstores.front();

  AddReadVolume(blocker->jcr, "ReadHeldVolume");

  const auto read_held_volume_info = AppendVolumeInfo("ReadHeldVolume", 1);

  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(), read_held_volume_info.c_str()))
      .WillOnce(BSOCK_RECV(bsock.get(), "1901 No Media."));

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  auto* dcr = new StorageDaemonDeviceControlRecord;
  SetupNewDcrDevice(job->jcr, dcr, nullptr, nullptr);
  dcr->SetWillWrite();
  job->jcr->sd_impl->dcr = dcr;

  ReserveContext rctx{};
  rctx.append = true;
  rctx.store = &store;
  rctx.device_name = store.device_names.front().c_str();

  ASSERT_EQ(SearchResForDevice(job->jcr, rctx), 1);
  ASSERT_FALSE(rctx.PreferMountedVols);
  ASSERT_FALSE(dcr->AppendVolumeBusy());
}

// Once the selected device holds another job's volume, stop asking the
// Director for more candidates; otherwise the scan could create needless media.
TEST_F(ReservationTest, append_scan_stops_when_device_holds_another_jobs_volume)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto blocker = std::make_unique<TestJob>(111u);
  auto job = std::make_unique<TestJob>(222u);
  blocker->jcr->dir_bsock = job->jcr->dir_bsock = bsock.get();

  ConfigureAppendStorage(*blocker, {"auto1dev2"});

  const auto candidate = AppendVolumeInfo("OtherVolume", 2);
  EXPECT_CALL(*bsock, recv())
      .WillOnce(BSOCK_RECV(bsock.get(), kMountedAppendVolumeInfo))
      .WillOnce(BSOCK_RECV(bsock.get(), candidate.c_str()));
  EXPECT_CALL(*bsock, send()).Times(2).WillRepeatedly(Return(true));

  ASSERT_TRUE(TryReserveAfterUse(blocker->jcr, true));
  auto* dev = blocker->jcr->sd_impl->dcr->dev;
  ASSERT_NE(dev->vol, nullptr);
  ASSERT_TRUE(dev->vol->IsInUse());

  auto* dcr = new StorageDaemonDeviceControlRecord;
  SetupNewDcrDevice(job->jcr, dcr, dev, nullptr);
  dcr->SetWillWrite();
  job->jcr->sd_impl->dcr = dcr;
  ASSERT_FALSE(dcr->reserved_volume);

  EXPECT_FALSE(dcr->DirFindNextAppendableVolume());
  EXPECT_STREQ(dcr->VolumeName, "");
  EXPECT_FALSE(dcr->reserved_volume);
  ASSERT_NE(dev->vol, nullptr);
  EXPECT_STREQ(dev->vol->vol_name, "MountedVolume");
  EXPECT_TRUE(dev->vol->IsInUse());
}

TEST_F(ReservationTest, append_scan_reaches_volumes_beyond_device_count)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto blocker = std::make_unique<TestJob>(111u);
  auto job = std::make_unique<TestJob>(222u);
  blocker->jcr->dir_bsock = job->jcr->dir_bsock = bsock.get();

  ConfigureAppendStorage(*job, {"writeonly1"}, "FileRWOnly");

  int device_count = 0;
  {
    ResLocker lock{my_config};
    BareosResource* device = nullptr;
    foreach_res (device, R_DEVICE) { ++device_count; }
  }
  ASSERT_GT(device_count, 0);

  // Reject one candidate per configured device, then offer a usable volume.
  // Reaching that last candidate proves the scan is not capped by device count.
  std::vector<std::string> responses;
  for (int media_id = 1; media_id <= device_count; media_id++) {
    auto volume_name = "BlockedVolume" + std::to_string(media_id);
    AddReadVolume(blocker->jcr, volume_name.c_str());
    responses.push_back(AppendVolumeInfo(volume_name, media_id));
  }
  responses.push_back(AppendVolumeInfo("FreeVolume", device_count + 1));

  auto& receive_candidates = EXPECT_CALL(*bsock, recv());
  for (const auto& response : responses) {
    receive_candidates.WillOnce(BSOCK_RECV(bsock.get(), response.c_str()));
  }

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  ASSERT_TRUE(TryReserveAfterUse(job->jcr, true));
  ASSERT_STREQ(job->jcr->sd_impl->dcr->dev->device_resource->resource_name_,
               "writeonly1");
  ASSERT_STREQ(job->jcr->sd_impl->dcr->VolumeName, "FreeVolume");
}

// Test append=0 reserving read-only devices only works correctly
TEST_F(ReservationTest, use_cmd_non_append_reserves_read_only)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  job1->jcr->dir_bsock = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(
          BSOCK_RECV(bsock.get(),
                     "use storage=sssss media_type=FileRWOnly pool_name=ppppp "
                     "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly2"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly2"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=readonly1\n");
}

/* Test append=0 reserving read-only devices only works correctly when trying to
   reserve more devices than available */
TEST_F(ReservationTest, use_cmd_non_append_reserves_read_only_with_wait)
{
  auto bsock = std::make_unique<BareosSocketMock>();
  auto job1 = std::make_unique<TestJob>(111u);
  auto job2 = std::make_unique<TestJob>(222u);
  auto job3 = std::make_unique<TestJob>(333u);
  job1->jcr->dir_bsock = job2->jcr->dir_bsock = job3->jcr->dir_bsock
      = bsock.get();

  EXPECT_CALL(*bsock, recv())
      .WillOnce(
          BSOCK_RECV(bsock.get(),
                     "use storage=sssss media_type=FileRWOnly pool_name=ppppp "
                     "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly2"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly2"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(
          BSOCK_RECV(bsock.get(),
                     "use storage=sssss media_type=FileRWOnly pool_name=ppppp "
                     "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly2"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly2"))
      .WillOnce(Return(BNET_EOD))  // end of device commands
      .WillOnce(Return(BNET_EOD))  // end of storage command
      .WillOnce(
          BSOCK_RECV(bsock.get(),
                     "use storage=sssss media_type=FileRWOnly pool_name=ppppp "
                     "pool_type=ptptp append=0 copy=0 stripe=0"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=readonly2"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly1"))
      .WillOnce(BSOCK_RECV(bsock.get(), "use device=writeonly2"))
      .WillOnce(Return(BNET_EOD))   // end of device commands
      .WillOnce(Return(BNET_EOD));  // end of storage command

  EXPECT_CALL(*bsock, send()).WillRepeatedly(Return(true));

  bsock->recv();
  ASSERT_EQ(use_cmd(job1->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=readonly1\n");

  bsock->recv();
  ASSERT_EQ(use_cmd(job2->jcr), true);
  ASSERT_STREQ(bsock->msg, "3000 OK use device device=readonly2\n");

  /* Start reserving another device. Since only writeonly1 and writeonly2
     are free this should wait until readonly1 or readonly2 is unreserved. */
  auto future = std::async(std::launch::async, [&job3, &bsock] {
    bsock->recv();
    ASSERT_EQ(use_cmd(job3->jcr), true);
    ASSERT_STREQ(bsock->msg, "3000 OK use device device=readonly1\n");
  });

  // Unreserve job1 and readonly1 after waiting for a bit
  auto _ = std::async(std::launch::async, [&job1] { WaitThenUnreserve(job1); });

  future.wait();
}
