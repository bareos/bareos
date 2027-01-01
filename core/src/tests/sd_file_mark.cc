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

// Tests of writing a file mark behind despooled data.

#include "gtest/gtest.h"
#include "include/bareos.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>
#include <string>
#include <vector>

#define STORAGE_DAEMON 1
#include "include/jcr.h"
#include "lib/parse_conf.h"
#include "stored/acquire.h"
#include "stored/askdir.h"
#include "stored/block.h"
#include "stored/butil.h"
#include "stored/device_control_record.h"
#include "stored/sd_backends.h"
#include "stored/stored.h"
#include "stored/stored_globals.h"
#include "stored/stored_jcr_impl.h"
#include "stored/vol_mgr.h"
#include "stored/wait.h"

#define CONFIG_SUBDIR "sd_resume"
#include "sd_backend_tests.h"

using namespace storagedaemon;

namespace {
constexpr const char* kFirstVolume = "file-mark-1";
constexpr const char* kSecondVolume = "file-mark-2";

// A file volume that fails to write file marks as a tape does.
class FileMarkDevice : public Device {
 public:
  ~FileMarkDevice() override { close(nullptr); }

  std::vector<int> weof_errors;  // errno of the next calls, 0 is success
  int file_marks = 0;

  bool weof(int num) override
  {
    int error = 0;
    if (!weof_errors.empty()) {
      error = weof_errors.front();
      weof_errors.erase(weof_errors.begin());
    }
    if (error) {
      dev_errno = error;
      Mmsg(errmsg, "no file mark: %s\n", strerror(error));
      return false;
    }
    file_marks += num;
    return true;
  }

  SeekMode GetSeekMode() const override { return SeekMode::BYTES; }
  int d_ioctl(int, ioctl_req_t, char*) override { return -1; }
  int d_open(const char* pathname, int flags, int mode) override
  {
    return ::open(pathname, flags, mode);
  }
  int d_close(int t_fd) override { return ::close(t_fd); }
  ssize_t d_read(int t_fd, void* buffer, size_t count) override
  {
    return ::read(t_fd, buffer, count);
  }
  ssize_t d_write(int t_fd, const void* buffer, size_t count) override
  {
    return ::write(t_fd, buffer, count);
  }
  boffset_t d_lseek(DeviceControlRecord*, boffset_t offset, int whence) override
  {
    return ::lseek(fd, offset, whence);
  }
  bool d_truncate(DeviceControlRecord*) override
  {
    return ::ftruncate(fd, 0) == 0;
  }
};

// Takes the place of the director, which has one more volume to offer.
class FileMarkDcr : public DeviceControlRecord {
 public:
  const char* next_volume = kFirstVolume;
  int asked_for_volume = 0;
  std::vector<std::string> jobmedia;
  std::string full_volume;
  int file_marks_on_full_volume = 0;

  bool DirFindNextAppendableVolume() override
  {
    ++asked_for_volume;
    Offer(next_volume);
    return true;
  }
  bool DirGetVolumeInfo(enum get_vol_info_rw) override
  {
    Offer(VolumeName);
    return true;
  }
  bool DirUpdateVolumeInfo(is_labeloperation) override
  {
    if (bstrcmp(dev->VolCatInfo.VolCatStatus, "Full")) {
      full_volume = dev->getVolCatName();
      file_marks_on_full_volume = static_cast<FileMarkDevice*>(dev)->file_marks;
    }
    return true;
  }
  bool DirCreateJobmediaRecord(bool zero) override
  {
    if (!zero && WroteVol) { jobmedia.emplace_back(dev->getVolCatName()); }
    WroteVol = false;
    return true;
  }

  void Offer(const char* name)
  {
    bstrncpy(VolumeName, name, sizeof(VolumeName));
    VolCatInfo = VolumeCatalogInfo{};
    bstrncpy(VolCatInfo.VolCatName, name, sizeof(VolCatInfo.VolCatName));
    bstrncpy(VolCatInfo.VolCatStatus, "Append",
             sizeof(VolCatInfo.VolCatStatus));
    setVolCatInfo(true);
  }
};
}  // namespace

class FileMark : public sd {
 protected:
  JobControlRecord* jcr{};
  FileMarkDevice* dev{};
  FileMarkDcr* dcr{};
  std::filesystem::path directory;

  void SetUp() override;
  void TearDown() override;
};

void FileMark::SetUp()
{
  sd::SetUp();
  CreateVolumeLists();
  directory = std::filesystem::temp_directory_path()
              / ("sd_file_mark_test_" + std::to_string(getpid()));
  std::filesystem::create_directory(directory);

  jcr = SetupDummyJcr("sd_file_mark_test", nullptr, nullptr);
  ASSERT_TRUE(jcr);
  auto* device_resource = dynamic_cast<DeviceResource*>(
      my_config->GetResWithName(R_DEVICE, "FileStorage"));
  ASSERT_TRUE(device_resource);
  free(device_resource->archive_device_string);
  device_resource->archive_device_string = strdup(directory.c_str());
  ImplementationFactory<Device>::Add("filemark",
                                     [] { return new FileMarkDevice; });
  device_resource->device_type = "filemark";
  dev = dynamic_cast<FileMarkDevice*>(
      FactoryCreateDevice(jcr, device_resource));
  ASSERT_TRUE(dev);

  dcr = new FileMarkDcr;
  SetupNewDcrDevice(jcr, dcr, dev, nullptr);
  jcr->sd_impl->dcr = dcr;
  ASSERT_TRUE(dcr->MountNextWriteVolume());
  ASSERT_TRUE(dcr->WriteBlockToDev());  // the label
  ASSERT_STREQ(dev->getVolCatName(), kFirstVolume);
  dcr->next_volume = kSecondVolume;
  dcr->asked_for_volume = 0;
  dcr->WroteVol = true;
  dev->file_marks = 0;  // the label has one
}

void FileMark::TearDown()
{
  if (jcr) { jcr->sd_impl->dcr = nullptr; }
  if (dcr) { FreeDeviceControlRecord(dcr); }
  if (jcr) { FreeJcr(jcr); }
  FreeVolumeLists();
  sd::TearDown();  // deletes the device
  std::filesystem::remove_all(directory);
}

TEST_F(FileMark, ClosesTheData)
{
  EXPECT_TRUE(WriteFileMark(dcr));
  EXPECT_EQ(dev->file_marks, 1);
  EXPECT_EQ(dcr->asked_for_volume, 0);
  EXPECT_TRUE(dcr->full_volume.empty());
  EXPECT_TRUE(dcr->FileMarkWritten);
}

TEST_F(FileMark, ChangesTheVolumeWhenItDoesNotFit)
{
  dev->weof_errors = {ENOSPC};

  EXPECT_TRUE(WriteFileMark(dcr));
  // the final file mark closes the data
  EXPECT_EQ(dcr->file_marks_on_full_volume, 1);
  EXPECT_EQ(dcr->full_volume, kFirstVolume);
  EXPECT_EQ(dcr->jobmedia, std::vector<std::string>{kFirstVolume});
  EXPECT_EQ(dcr->asked_for_volume, 1);
  EXPECT_STREQ(dev->getVolCatName(), kSecondVolume);
  EXPECT_TRUE(dev->CanAppend());
  EXPECT_FALSE(jcr->IsJobCanceled());
}

TEST_F(FileMark, FailsWhenTheVolumeCannotBeClosed)
{
  dev->weof_errors = {ENOSPC, ENOSPC};

  EXPECT_FALSE(WriteFileMark(dcr));
  EXPECT_EQ(dev->file_marks, 0);
  EXPECT_EQ(dcr->asked_for_volume, 0);
}

TEST_F(FileMark, FailsOnOtherErrors)
{
  dev->weof_errors = {EIO};

  EXPECT_FALSE(WriteFileMark(dcr));
  EXPECT_EQ(dcr->asked_for_volume, 0);
}

TEST_F(FileMark, DoesNotChangeTheVolumeForACanceledJob)
{
  dev->weof_errors = {ENOSPC};
  jcr->setJobStatus(JS_Canceled);

  EXPECT_FALSE(WriteFileMark(dcr));
  EXPECT_EQ(dcr->asked_for_volume, 0);
}
