/*
   BAREOS® - Backup Archiving REcovery Open Sourced

Copyright (C) 2023-2026 Bareos GmbH & Co. KG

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

#include "checkpoint_handler.h"

#include "stored/stored_jcr_impl.h"
#include "stored/device_control_record.h"

#include <chrono>

namespace storagedaemon {
void CheckpointHandler::UpdateFileList(JobControlRecord* jcr)
{
  Dmsg0(100, T_("... update file list\n"));
  jcr->sd_impl->dcr->DirAskToUpdateFileList();
}

void CheckpointHandler::UpdateJobmediaRecord(JobControlRecord* jcr)
{
  Dmsg0(100, T_("... create job media record\n"));
  jcr->sd_impl->dcr->DirCreateJobmediaRecord(false);

  jcr->sd_impl->dcr->VolFirstIndex = jcr->sd_impl->dcr->VolLastIndex;
  jcr->sd_impl->dcr->StartFile = jcr->sd_impl->dcr->EndFile;
  jcr->sd_impl->dcr->StartBlock = jcr->sd_impl->dcr->EndBlock + 1;
}

void CheckpointHandler::UpdateJobrecord(JobControlRecord* jcr)
{
  Dmsg2(100, T_("... update job record: %" PRIu64 " bytes %" PRIu32 " files\n"),
        jcr->JobBytes, jcr->JobFiles);
  jcr->sd_impl->dcr->DirAskToUpdateJobRecord();
}

void CheckpointHandler::DoBackupCheckpoint(JobControlRecord* jcr)
{
  Dmsg0(100, T_("Checkpoint: Syncing current backup status to catalog\n"));
  UpdateJobrecord(jcr);
  UpdateFileList(jcr);
  UpdateJobmediaRecord(jcr);

  ClearReadyForCheckpoint();

  last_checkpoint_time_ = Clock::now();

  Dmsg0(100, T_("Checkpoint completed\n"));
}

void CheckpointHandler::DoVolumeChangeBackupCheckpoint(JobControlRecord* jcr)
{
  Jmsg0(jcr, M_INFO, 0, T_("Volume changed, doing checkpoint:\n"));
  DoBackupCheckpoint(jcr);
}

/* A file mark was just written and its JobMedia record created. Put the files
 * in front of it into the catalog. Counts as a checkpoint for the interval. */
void CheckpointHandler::DoFileMarkCheckpoint(JobControlRecord* jcr)
{
  Dmsg0(100, T_("File mark written, doing checkpoint\n"));
  UpdateJobrecord(jcr);
  UpdateFileList(jcr);
  ClearReadyForCheckpoint();
  last_checkpoint_time_ = Clock::now();
}

void CheckpointHandler::DoTimedCheckpoint(JobControlRecord* jcr)
{
  if (checkpoint_interval_ <= std::chrono::seconds::zero()) { return; }
  auto next_checkpoint_time = last_checkpoint_time_ + checkpoint_interval_;
  auto now = Clock::now();
  if (now >= next_checkpoint_time) {
    Jmsg(jcr, M_INFO, 0,
         T_("Doing timed backup checkpoint. Next checkpoint in %lld seconds\n"),
         static_cast<long long>(checkpoint_interval_.count()));
    DoBackupCheckpoint(jcr);
  }
}

void CheckpointHandler::ResetTimer()
{
  last_checkpoint_time_ = Clock::now();

  auto next = last_checkpoint_time_ + checkpoint_interval_;

  Dmsg2(
      100, T_("Reset checkpoint time to %lld (next = %lld)"),
      static_cast<long long>(last_checkpoint_time_.time_since_epoch().count()),
      static_cast<long long>(next.time_since_epoch().count()));
}
}  // namespace storagedaemon
