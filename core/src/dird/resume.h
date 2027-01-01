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
/**
 * @file
 * Resume an interrupted full backup under its own JobId.
 *
 * The resumed job continues the volume session of the interrupted job and
 * numbers its files after the ones already saved. Files that are safe on the
 * volume are kept and skipped by the file daemon, everything behind the last
 * safe position is dropped from the catalog and saved again. Where possible the
 * storage daemon continues writing at that position, so the unsafe rest on the
 * volume is overwritten.
 */
#ifndef BAREOS_DIRD_RESUME_H_
#define BAREOS_DIRD_RESUME_H_

#include "cats/cats.h"

#include <string>
#include <vector>

class JobControlRecord;

namespace directordaemon {

enum class ResumeDeviceKind
{
  kTape,  // positions are file marks and blocks
  kDisk   // positions are byte offsets
};

// Where a resumed job continues.
struct ResumePoint {
  // Last JobMedia record of the interrupted job that is kept, 0: none.
  DBId_t last_kept_jobmedia_id{0};
  // Files with a lower FileIndex are safe and kept.
  uint32_t first_dropped_file_index{1};
  // Volume to continue writing on and where; MediaId 0: append as usual.
  DBId_t media_id{0};
  std::string volume_name;
  uint32_t file{0};
  uint32_t block{0};
};

// Status, type and level of a job that can be resumed. Returns an empty
// string if jr can be resumed, otherwise the reason why not.
std::string WhyJobCannotBeResumed(const JobDbRecord& jr);

/* Find the last safe position of an interrupted job in its JobMedia records,
 * ordered as written. On tape, data is safe if a file mark follows it; on
 * disk, everything written is safe. The job continues on the last volume it
 * wrote to: behind the safe part if that is on this volume, otherwise where
 * the job started on it. */
ResumePoint FindResumePoint(const std::vector<ResumeJobMediaRecord>& records,
                            ResumeDeviceKind kind);

// Take over the job record of the interrupted job (instead of creating one).
bool SetupResumedJob(JobControlRecord* jcr);

// Check that the fileset did not change since the interrupted job.
bool CheckResumedFileset(JobControlRecord* jcr);

/* Agree with the storage daemon where to continue, drop the unsafe part from
 * the catalog and set the FileIndex to continue with. Needs a reserved write
 * device. */
bool PrepareResumedJob(JobControlRecord* jcr);

// Fix up file and byte counts of the whole job before the job record is
// written at the end.
void FinishResumedJob(JobControlRecord* jcr);

} /* namespace directordaemon */

#endif  // BAREOS_DIRD_RESUME_H_
