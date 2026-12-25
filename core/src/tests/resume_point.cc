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

#if defined(HAVE_MINGW)
#  include "include/bareos.h"
#  include "gtest/gtest.h"
#else
#  include "gtest/gtest.h"
#  include "include/bareos.h"
#endif

#include "dird/resume.h"

#include <vector>

using directordaemon::FindResumePoint;
using directordaemon::ResumeDeviceKind;
using directordaemon::ResumePoint;
using directordaemon::WhyJobCannotBeResumed;

namespace {

struct Rec {
  DBId_t id;
  DBId_t media;
  uint32_t first_index, last_index;
  uint32_t start_file, end_file;
  uint32_t start_block, end_block;
  const char* status;
  uint32_t vol_files;
  bool others_wrote_into_end_file = false;
};

std::vector<ResumeJobMediaRecord> Records(std::initializer_list<Rec> recs)
{
  std::vector<ResumeJobMediaRecord> records;
  for (const auto& r : recs) {
    ResumeJobMediaRecord rec;
    rec.jm.JobMediaId = r.id;
    rec.jm.MediaId = r.media;
    rec.jm.FirstIndex = r.first_index;
    rec.jm.LastIndex = r.last_index;
    rec.jm.StartFile = r.start_file;
    rec.jm.EndFile = r.end_file;
    rec.jm.StartBlock = r.start_block;
    rec.jm.EndBlock = r.end_block;
    Bsnprintf(rec.VolumeName, sizeof(rec.VolumeName), "Vol-%d",
              static_cast<int>(r.media));
    bstrncpy(rec.VolStatus, r.status, sizeof(rec.VolStatus));
    rec.VolFiles = r.vol_files;
    rec.OthersWroteIntoEndFile = r.others_wrote_into_end_file;
    records.push_back(rec);
  }
  return records;
}

}  // namespace

TEST(FindResumePoint, NothingWrittenKeepsNothing)
{
  for (auto kind : {ResumeDeviceKind::kTape, ResumeDeviceKind::kDisk}) {
    ResumePoint rp = FindResumePoint({}, kind);
    EXPECT_EQ(rp.last_kept_jobmedia_id, 0);
    EXPECT_EQ(rp.first_dropped_file_index, 1u);
    EXPECT_EQ(rp.media_id, 0);
  }
}

TEST(FindResumePoint, TapeKeepsRecordFollowedByFileMark)
{
  /* The volume counts more files than the record ends in, so a file mark
   * follows it. The job continues just behind that file mark. */
  ResumePoint rp
      = FindResumePoint(Records({{11, 1, 1, 10, 1, 3, 0, 500, "Append", 4}}),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.first_dropped_file_index, 10u);
  EXPECT_EQ(rp.media_id, 1);
  EXPECT_EQ(rp.volume_name, "Vol-1");
  EXPECT_EQ(rp.file, 4u);
  EXPECT_EQ(rp.block, 0u);
}

TEST(FindResumePoint, TapeDropsRecordWithoutFileMark)
{
  /* The second record ends in the last file of the volume: no file mark
   * follows, it is dropped. The file that goes on from the first into the
   * second record is dropped as well. */
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 1, 3, 0, 500, "Append", 4},
                            {12, 1, 10, 15, 4, 4, 0, 90, "Append", 4},
                        }),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.first_dropped_file_index, 10u);
  EXPECT_EQ(rp.media_id, 1);
  EXPECT_EQ(rp.file, 4u);
  EXPECT_EQ(rp.block, 0u);
}

TEST(FindResumePoint, TapeKeepsLastFileIfNextRecordStartsANewOne)
{
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 1, 3, 0, 500, "Append", 4},
                            {12, 1, 11, 15, 4, 4, 0, 90, "Append", 4},
                        }),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.first_dropped_file_index, 11u);
}

TEST(FindResumePoint, TapeContinuesWhereJobStartedOnItsLastVolume)
{
  /* The safe part ends on a full volume, the job went on on a second one
   * without reaching a file mark there. */
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 1, 9, 0, 500, "Full", 10},
                            {12, 2, 10, 12, 1, 1, 0, 90, "Append", 1},
                        }),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.first_dropped_file_index, 10u);
  EXPECT_EQ(rp.media_id, 2);
  EXPECT_EQ(rp.volume_name, "Vol-2");
  EXPECT_EQ(rp.file, 1u);
  EXPECT_EQ(rp.block, 0u);
}

TEST(FindResumePoint, TapeContinuesOnlyAtStartOfAFile)
{
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 1, 9, 0, 500, "Full", 10},
                            {12, 2, 10, 12, 1, 1, 7, 90, "Append", 1},
                        }),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.media_id, 0);
}

TEST(FindResumePoint, TapeKeepsNothingButContinuesWhereJobStarted)
{
  ResumePoint rp
      = FindResumePoint(Records({{11, 1, 1, 3, 2, 2, 0, 90, "Append", 2}}),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 0);
  EXPECT_EQ(rp.first_dropped_file_index, 1u);
  EXPECT_EQ(rp.media_id, 1);
  EXPECT_EQ(rp.file, 2u);
  EXPECT_EQ(rp.block, 0u);
}

TEST(FindResumePoint, TapeDoesNotTrustTheVolumeStatus)
{
  // "Used" comes from the director, it says nothing about a file mark.
  ResumePoint rp
      = FindResumePoint(Records({{11, 1, 1, 10, 1, 9, 0, 500, "Used", 9}}),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 0);
  EXPECT_EQ(rp.first_dropped_file_index, 1u);
}

TEST(FindResumePoint, TapeDoesNotTrustAFileMarkOfAnotherJob)
{
  /* Another job appended to the file the record ends in and closed it, the
   * data of the record may have been lost before. */
  ResumePoint rp = FindResumePoint(
      Records({{11, 1, 1, 10, 1, 9, 0, 500, "Append", 10, true}}),
      ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 0);
}

TEST(FindResumePoint, TapeDoesNotContinueOnFullVolume)
{
  ResumePoint rp
      = FindResumePoint(Records({{11, 1, 1, 10, 1, 9, 0, 500, "Full", 10}}),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.media_id, 0);
}

TEST(FindResumePoint, TapeDoesNotContinueBehindUncountedFileMark)
{
  /* The record is safe because the next one starts in a later file, but the
   * catalog does not count the file mark behind it. */
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 1, 3, 0, 500, "Append", 3},
                            {12, 1, 11, 12, 4, 4, 0, 90, "Append", 3},
                        }),
                        ResumeDeviceKind::kTape);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 11);
  EXPECT_EQ(rp.first_dropped_file_index, 11u);
  EXPECT_EQ(rp.media_id, 0);
}

TEST(FindResumePoint, DiskKeepsEverythingWritten)
{
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 0, 0, 211, 5000, "Append", 0},
                            {12, 1, 10, 15, 0, 0, 5001, 9000, "Append", 0},
                        }),
                        ResumeDeviceKind::kDisk);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 12);
  EXPECT_EQ(rp.first_dropped_file_index, 15u);
  EXPECT_EQ(rp.media_id, 1);
  EXPECT_EQ(rp.file, 0u);
  EXPECT_EQ(rp.block, 9001u);
}

TEST(FindResumePoint, DiskPositionCarriesIntoHighWord)
{
  ResumePoint rp = FindResumePoint(
      Records({{11, 1, 1, 10, 0, 0, 211, 0xffffffff, "Append", 0}}),
      ResumeDeviceKind::kDisk);
  EXPECT_EQ(rp.file, 1u);
  EXPECT_EQ(rp.block, 0u);
}

TEST(FindResumePoint, DiskDoesNotContinueOnFullVolume)
{
  ResumePoint rp
      = FindResumePoint(Records({
                            {11, 1, 1, 10, 0, 0, 211, 5000, "Append", 0},
                            {12, 2, 10, 15, 0, 0, 211, 9000, "Used", 0},
                        }),
                        ResumeDeviceKind::kDisk);
  EXPECT_EQ(rp.last_kept_jobmedia_id, 12);
  EXPECT_EQ(rp.media_id, 0);
}

namespace {
JobDbRecord ResumableJob()
{
  JobDbRecord jr;
  jr.JobType = JT_BACKUP;
  jr.JobLevel = L_FULL;
  jr.JobStatus = JS_Canceled;
  jr.VolSessionTime = 1796369879;
  return jr;
}
}  // namespace

TEST(WhyJobCannotBeResumed, InterruptedFullBackup)
{
  for (int status :
       {JS_Canceled, JS_ErrorTerminated, JS_FatalError, JS_Incomplete}) {
    JobDbRecord jr = ResumableJob();
    jr.JobStatus = status;
    EXPECT_EQ(WhyJobCannotBeResumed(jr), "") << static_cast<char>(status);
  }
}

TEST(WhyJobCannotBeResumed, Refused)
{
  JobDbRecord jr = ResumableJob();
  jr.JobStatus = JS_Terminated;
  EXPECT_NE(WhyJobCannotBeResumed(jr), "");

  jr = ResumableJob();
  jr.JobStatus = JS_Running;
  EXPECT_NE(WhyJobCannotBeResumed(jr), "");

  jr = ResumableJob();
  jr.JobLevel = L_INCREMENTAL;
  EXPECT_EQ(WhyJobCannotBeResumed(jr), "it is not a full backup");

  jr = ResumableJob();
  jr.JobType = JT_RESTORE;
  EXPECT_EQ(WhyJobCannotBeResumed(jr), "it is not a backup job");

  jr = ResumableJob();
  jr.VolSessionTime = 0;
  EXPECT_NE(WhyJobCannotBeResumed(jr), "");
}
