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

// Tests of positioning a file volume for a resumed backup.

#include "gtest/gtest.h"
#include "include/bareos.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define STORAGE_DAEMON 1
#include "include/jcr.h"
#include "lib/parse_conf.h"
#include "lib/serial.h"
#include "stored/acquire.h"
#include "stored/askdir.h"
#include "stored/block.h"
#include "stored/butil.h"
#include "stored/crc32/crc32.h"
#include "stored/device_control_record.h"
#include "stored/sd_backends.h"
#include "stored/sd_device_control_record.h"
#include "stored/stored.h"
#include "stored/stored_globals.h"
#include "stored/stored_jcr_impl.h"

#define CONFIG_SUBDIR "sd_resume"
#include "sd_backend_tests.h"

using namespace storagedaemon;

namespace {
constexpr int64_t kMediaId = 7;
constexpr uint32_t kBlockLength = 1024;

// A block as the storage daemon writes it, without records.
std::vector<char> Block(uint32_t session_id, uint32_t session_time)
{
  std::vector<char> block(kBlockLength, 0);
  ser_declare;
  SerBegin(block.data(), BLKHDR2_LENGTH);
  ser_uint32(0); /* checksum, filled in below */
  ser_uint32(kBlockLength);
  ser_uint32(1); /* block number */
  SerBytes(BLKHDR2_ID, BLKHDR_ID_LENGTH);
  ser_uint32(session_id);
  ser_uint32(session_time);
  uint32_t checksum = crc32_fast(block.data() + BLKHDR_CS_LENGTH,
                                 kBlockLength - BLKHDR_CS_LENGTH);
  SerBegin(block.data(), BLKHDR2_LENGTH);
  ser_uint32(checksum);
  return block;
}

// Answers in place of the director whether other jobs wrote to the volume.
class TestDeviceControlRecord : public StorageDaemonDeviceControlRecord {
 public:
  bool director_answers = true;
  bool other_jobs_wrote = false;
  bool asked = false;
  uint32_t asked_file = 0;
  uint32_t asked_block = 0;

  bool DirOtherJobsWroteFrom(uint32_t vol_file,
                             uint32_t vol_block,
                             bool& found) override
  {
    asked = true;
    asked_file = vol_file;
    asked_block = vol_block;
    found = other_jobs_wrote;
    return director_answers;
  }
};
}  // namespace

class ResumePosition : public sd {
 protected:
  JobControlRecord* jcr{};
  Device* dev{};
  TestDeviceControlRecord* dcr{};
  std::filesystem::path volume;

  void SetUp() override;
  void TearDown() override;

  // Write the volume, open it on the device and let the job resume on it at
  // the given offset.
  void Open(const std::vector<char>& content, boffset_t resume_at);
  uintmax_t VolumeSize() const { return std::filesystem::file_size(volume); }
};

void ResumePosition::SetUp()
{
  sd::SetUp();
  jcr = SetupDummyJcr("sd_resume_test", nullptr, nullptr);
  ASSERT_TRUE(jcr);
  auto* device_resource = dynamic_cast<DeviceResource*>(
      my_config->GetResWithName(R_DEVICE, "FileStorage"));
  ASSERT_TRUE(device_resource);
  dev = FactoryCreateDevice(jcr, device_resource);
  ASSERT_TRUE(dev);
  ASSERT_EQ(dev->GetSeekMode(), SeekMode::BYTES);

  dcr = new TestDeviceControlRecord;
  SetupNewDcrDevice(jcr, dcr, dev, nullptr);
  bstrncpy(dcr->VolumeName, "resume-volume", sizeof(dcr->VolumeName));

  volume = std::filesystem::temp_directory_path()
           / ("sd_resume_test_" + std::to_string(getpid()));
}

void ResumePosition::TearDown()
{
  if (dcr) { FreeDeviceControlRecord(dcr); }
  if (dev) {
    if (dev->fd >= 0) { dev->d_close(dev->fd); }
    dev->fd = -1;
    delete dev;
  }
  if (jcr) { FreeJcr(jcr); }
  std::filesystem::remove(volume);
  sd::TearDown();
}

void ResumePosition::Open(const std::vector<char>& content, boffset_t resume_at)
{
  {
    std::ofstream out(volume, std::ios::binary | std::ios::trunc);
    out.write(content.data(), content.size());
  }
  dev->fd = dev->d_open(volume.c_str(), O_RDWR, 0640);
  ASSERT_GE(dev->fd, 0);
  dev->VolCatInfo.VolMediaId = kMediaId;

  auto* impl = jcr->sd_impl;
  impl->resume_media_id = kMediaId;
  impl->resume_file = static_cast<uint32_t>(resume_at >> 32);
  impl->resume_block = static_cast<uint32_t>(resume_at & 0xffffffff);
  impl->resume_seek_mode = SeekMode::BYTES;
}

TEST_F(ResumePosition, TruncateAtCutsTheVolume)
{
  Open(std::vector<char>(100, 'x'), 0);
  ASSERT_TRUE(dev->TruncateAt(dcr, 40));
  EXPECT_EQ(VolumeSize(), 40u);
}

TEST_F(ResumePosition, CutsOffWhatTheJobWroteBehindThePosition)
{
  std::vector<char> content(100, 'x');
  auto own = Block(jcr->VolSessionId, jcr->VolSessionTime);
  content.insert(content.end(), own.begin(), own.end());
  content.insert(content.end(), own.begin(), own.end());
  Open(content, 100);

  ASSERT_TRUE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), 100u);
  EXPECT_EQ(dev->VolCatInfo.VolCatBytes, 100u);
  EXPECT_TRUE(dcr->asked);
  EXPECT_EQ(dcr->asked_file, 0u);
  EXPECT_EQ(dcr->asked_block, 100u);
  // only on the first mount
  EXPECT_EQ(jcr->sd_impl->resume_media_id, 0);
  EXPECT_FALSE(jcr->sd_impl->resume_seek_mode.has_value());
}

TEST_F(ResumePosition, ContinuesAtTheEndOfTheVolume)
{
  Open(std::vector<char>(100, 'x'), 100);

  ASSERT_TRUE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), 100u);
}

TEST_F(ResumePosition, AppendsWhenAnotherSessionWroteBehindThePosition)
{
  std::vector<char> content(100, 'x');
  auto other = Block(jcr->VolSessionId + 1, jcr->VolSessionTime);
  content.insert(content.end(), other.begin(), other.end());
  Open(content, 100);

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
}

// The catalog knows of data the volume does not hold anymore.
TEST_F(ResumePosition, FailsWhenTheVolumeEndsBeforeThePosition)
{
  std::vector<char> content(100, 'x');
  Open(content, 200);

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
  EXPECT_TRUE(jcr->IsJobCanceled());
}

TEST_F(ResumePosition, FailsOnAShortVolumeWithoutAskingTheDirector)
{
  std::vector<char> content(100, 'x');
  Open(content, 200);
  dcr->director_answers = false;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_FALSE(dcr->asked);
  EXPECT_TRUE(jcr->IsJobCanceled());
}

TEST_F(ResumePosition, FailsOnAShortVolumeWithUnpublishedWrites)
{
  std::vector<char> content(100, 'x');
  Open(content, 200);
  dev->VolCatInfo.VolMediaId = kMediaId + 300;
  jcr->sd_impl->resume_media_id = kMediaId + 300;
  NoteUnpublishedWrites(kMediaId + 300, jcr->VolSessionId + 1,
                        jcr->VolSessionTime);

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_TRUE(jcr->IsJobCanceled());
}

// Another job appends, so the volume is not looked at.
TEST_F(ResumePosition, LeavesAVolumeAloneThatAnotherJobWrites)
{
  std::vector<char> content(100, 'x');
  Open(content, 200);
  dev->num_writers = 1;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_FALSE(jcr->IsJobCanceled());
  dev->num_writers = 0;
}

TEST_F(ResumePosition, AppendsWhenNoBlockFollowsThePosition)
{
  std::vector<char> content(2000, 'x');
  Open(content, 100);

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
}

TEST_F(ResumePosition, AppendsOnAnotherVolume)
{
  std::vector<char> content(100, 'x');
  Open(content, 40);
  dev->VolCatInfo.VolMediaId = kMediaId + 1;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
  // the job may still get its volume later
  EXPECT_EQ(jcr->sd_impl->resume_media_id, kMediaId);
}

TEST_F(ResumePosition, AppendsWhenNotResuming)
{
  std::vector<char> content(100, 'x');
  Open(content, 40);
  jcr->sd_impl->resume_media_id = 0;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
}

TEST_F(ResumePosition, AppendsWhileAnotherJobWritesToTheVolume)
{
  std::vector<char> content(100, 'x');
  Open(content, 40);
  dev->num_writers = 1;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
  EXPECT_FALSE(dcr->asked);
  dev->num_writers = 0;
}

// Behind the position follows a block of the job, so only the answer of the
// director keeps the volume as it is.
TEST_F(ResumePosition, AppendsWhenAnotherJobWroteBehindThePosition)
{
  std::vector<char> content(100, 'x');
  auto own = Block(jcr->VolSessionId, jcr->VolSessionTime);
  content.insert(content.end(), own.begin(), own.end());
  Open(content, 100);
  dcr->other_jobs_wrote = true;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_TRUE(dcr->asked);
  EXPECT_EQ(VolumeSize(), content.size());
}

TEST_F(ResumePosition, AppendsWhenTheDirectorCannotTell)
{
  std::vector<char> content(100, 'x');
  auto own = Block(jcr->VolSessionId, jcr->VolSessionTime);
  content.insert(content.end(), own.begin(), own.end());
  Open(content, 100);
  dcr->director_answers = false;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_TRUE(dcr->asked);
  EXPECT_EQ(VolumeSize(), content.size());
}

TEST_F(ResumePosition, AppendsWhenWritesAreMissingInTheCatalog)
{
  std::vector<char> content(100, 'x');
  auto own = Block(jcr->VolSessionId, jcr->VolSessionTime);
  content.insert(content.end(), own.begin(), own.end());
  Open(content, 100);
  // a volume of its own, the noted volumes are kept for the whole process
  dev->VolCatInfo.VolMediaId = kMediaId + 100;
  jcr->sd_impl->resume_media_id = kMediaId + 100;
  NoteUnpublishedWrites(kMediaId + 100, jcr->VolSessionId + 1,
                        jcr->VolSessionTime);

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_FALSE(dcr->asked);
  EXPECT_EQ(VolumeSize(), content.size());
}

// The interrupted run of the job itself could not record its last writes.
TEST_F(ResumePosition, CutsOffWhatTheJobCouldNotRecord)
{
  std::vector<char> content(100, 'x');
  auto own = Block(jcr->VolSessionId, jcr->VolSessionTime);
  content.insert(content.end(), own.begin(), own.end());
  Open(content, 100);
  dev->VolCatInfo.VolMediaId = kMediaId + 200;
  jcr->sd_impl->resume_media_id = kMediaId + 200;
  NoteUnpublishedWrites(kMediaId + 200, jcr->VolSessionId, jcr->VolSessionTime);

  EXPECT_TRUE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), 100u);
}

TEST_F(ResumePosition, RefusesADeviceOfAnotherKind)
{
  std::vector<char> content(100, 'x');
  Open(content, 40);
  jcr->sd_impl->resume_seek_mode = SeekMode::FILE_BLOCK;

  EXPECT_FALSE(dcr->PositionForResume());
  EXPECT_EQ(VolumeSize(), content.size());
  EXPECT_EQ(jcr->sd_impl->resume_media_id, 0);
}
