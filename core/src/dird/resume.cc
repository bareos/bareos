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

#include "include/bareos.h"
#include "dird/dird.h"
#include "dird/dird_globals.h"
#include "dird/director_jcr_impl.h"
#include "dird/msgchan.h"
#include "dird/resume.h"
#include "include/jcr.h"
#include "lib/edit.h"

#include <algorithm>
#include <mutex>

namespace directordaemon {

/* Commands sent to the storage daemon */
inline constexpr const char resumecmd[]
    = "resume tape_mediaid=%s tape_file=%u tape_block=%u"
      " disk_mediaid=%s disk_file=%u disk_block=%u\n";

/* Responses received from the storage daemon */
inline constexpr const char OK_resume[] = "3000 OK resume seek_mode=%S";

std::string WhyJobCannotBeResumed(const JobDbRecord& jr)
{
  if (jr.JobType != JT_BACKUP) { return "it is not a backup job"; }
  if (jr.JobLevel != L_FULL) { return "it is not a full backup"; }
  switch (jr.JobStatus) {
    case JS_ErrorTerminated:
    case JS_FatalError:
    case JS_Canceled:
    case JS_Incomplete:
      break;
    default:
      return std::string("its status is not one of E, f, A or I but ")
             + static_cast<char>(jr.JobStatus);
  }
  if (jr.VolSessionTime == 0) {
    return "it did not write to a volume; run it again instead";
  }
  return {};
}

/* On tape, data is safe once a file mark follows it: the job went on in a
 * later file or on another volume, or the catalog counts more files on the
 * volume than the record ends in. The storage daemon counts a file only
 * behind a file mark, also when the volume gets full. That count also grows
 * when another job appends to the same file and closes it, which says nothing
 * about data that may have been lost before, so then it is not trusted. */
static bool IsSafeOnTape(const std::vector<ResumeJobMediaRecord>& records,
                         size_t i)
{
  const auto& rec = records[i];

  if (rec.jm.EndFile < rec.VolFiles && !rec.OthersWroteIntoEndFile) {
    return true;
  }
  for (size_t j = i + 1; j < records.size(); ++j) {
    if (records[j].jm.MediaId != rec.jm.MediaId) { return true; }
    if (records[j].jm.StartFile > rec.jm.EndFile) { return true; }
  }
  return false;
}

// Position just behind the kept record.
static bool PositionBehind(const ResumeJobMediaRecord& rec,
                           ResumeDeviceKind kind,
                           ResumePoint& rp)
{
  switch (kind) {
    case ResumeDeviceKind::kTape:
      // Just behind the file mark that follows the kept part.
      if (rec.jm.EndFile + 1 > rec.VolFiles) { return false; }
      rp.file = rec.jm.EndFile + 1;
      rp.block = 0;
      return true;
    case ResumeDeviceKind::kDisk: {
      uint64_t addr
          = ((static_cast<uint64_t>(rec.jm.EndFile) << 32) | rec.jm.EndBlock)
            + 1;
      rp.file = static_cast<uint32_t>(addr >> 32);
      rp.block = static_cast<uint32_t>(addr);
      return true;
    }
  }
  return false;
}

// Position at the start of a dropped record.
static bool PositionAt(const ResumeJobMediaRecord& rec,
                       ResumeDeviceKind kind,
                       ResumePoint& rp)
{
  switch (kind) {
    case ResumeDeviceKind::kTape:
      // Only at the start of a file, that is just behind a file mark.
      if (rec.jm.StartBlock != 0 || rec.jm.StartFile > rec.VolFiles) {
        return false;
      }
      break;
    case ResumeDeviceKind::kDisk:
      break;
  }
  rp.file = rec.jm.StartFile;
  rp.block = rec.jm.StartBlock;
  return true;
}

ResumePoint FindResumePoint(const std::vector<ResumeJobMediaRecord>& records,
                            ResumeDeviceKind kind)
{
  ResumePoint rp;
  if (records.empty()) { return rp; }

  size_t kept = records.size(); /* none */
  for (size_t i = records.size(); i-- > 0;) {
    if (kind == ResumeDeviceKind::kDisk || IsSafeOnTape(records, i)) {
      kept = i;
      break;
    }
  }

  if (kept < records.size()) {
    const auto& rec = records[kept];
    rp.last_kept_jobmedia_id = rec.jm.JobMediaId;

    /* The file with the last index of the record may go on behind it, it is
     * only kept if the next record starts with a new file. */
    rp.first_dropped_file_index = rec.jm.LastIndex;
    if (kept + 1 < records.size()
        && records[kept + 1].jm.FirstIndex > rec.jm.LastIndex) {
      rp.first_dropped_file_index = rec.jm.LastIndex + 1;
    }
  }

  /* Continue writing only on the volume the interrupted job wrote to last and
   * only while that volume takes more data: behind the kept part if it is on
   * that volume, otherwise where the job started on that volume. */
  const auto& last = records.back();
  if (!bstrcmp(last.VolStatus, "Append")) { return rp; }

  bool positioned = false;
  if (kept < records.size() && records[kept].jm.MediaId == last.jm.MediaId) {
    positioned = PositionBehind(records[kept], kind, rp);
  } else {
    size_t first = 0;
    while (records[first].jm.MediaId != last.jm.MediaId) { ++first; }
    if (kept == records.size() || first > kept) {
      positioned = PositionAt(records[first], kind, rp);
    }
  }
  if (positioned) {
    rp.media_id = last.jm.MediaId;
    rp.volume_name = last.VolumeName;
  }

  return rp;
}

bool SetupResumedJob(JobControlRecord* jcr)
{
  JobDbRecord jr;

  jr.JobId = jcr->dir_impl->resume_jobid;
  if (DbLocker _{jcr->db}; !jcr->db->GetJobRecord(jcr, &jr)) {
    Jmsg(jcr, M_FATAL, 0, T_("Cannot resume JobId %u: %s"),
         jcr->dir_impl->resume_jobid, jcr->db->strerror());
    return false;
  }

  std::string reason = WhyJobCannotBeResumed(jr);
  if (!reason.empty()) {
    Jmsg(jcr, M_FATAL, 0, T_("Cannot resume JobId %u: %s.\n"), jr.JobId,
         reason.c_str());
    return false;
  }
  if (!bstrcmp(jr.Name, jcr->dir_impl->res.job->resource_name_)) {
    Jmsg(jcr, M_FATAL, 0,
         T_("Cannot resume JobId %u: it belongs to job \"%s\", not \"%s\".\n"),
         jr.JobId, jr.Name, jcr->dir_impl->res.job->resource_name_);
    return false;
  }
  if (jr.ClientId != jcr->dir_impl->jr.ClientId) {
    Jmsg(jcr, M_FATAL, 0,
         T_("Cannot resume JobId %u: it was run for another client.\n"),
         jr.JobId);
    return false;
  }
  PoolDbRecord pr;
  pr.PoolId = jr.PoolId;
  if (DbLocker _{jcr->db}; !jcr->db->GetPoolRecord(jcr, &pr)) {
    Jmsg(jcr, M_FATAL, 0, T_("Cannot resume JobId %u: %s"), jr.JobId,
         jcr->db->strerror());
    return false;
  }
  if (!bstrcmp(pr.Name, jcr->dir_impl->res.pool->resource_name_)) {
    Jmsg(jcr, M_FATAL, 0,
         T_("Cannot resume JobId %u: it was run in pool \"%s\", not \"%s\".\n"),
         jr.JobId, pr.Name, jcr->dir_impl->res.pool->resource_name_);
    return false;
  }
  if (!jcr->is_JobLevel(L_FULL)) {
    Jmsg(jcr, M_FATAL, 0,
         T_("Cannot resume JobId %u at level %s, only at level Full.\n"),
         jr.JobId, JobLevelToString(jcr->getJobLevel()));
    return false;
  }

  /* Take over the job record. The job keeps its start time, so that the next
   * incremental backup picks up everything that changed since. A job that
   * resumes the same JobId at the same time finds this one running. */
  {
    static std::mutex take_over_mutex;
    std::lock_guard take_over_lock(take_over_mutex);
    if (JobControlRecord* running = get_jcr_by_id(jr.JobId)) {
      FreeJcr(running);
      Jmsg(jcr, M_FATAL, 0,
           T_("Cannot resume JobId %u: it is still running.\n"), jr.JobId);
      return false;
    }
    jcr->JobId = jr.JobId;
  }
  bstrncpy(jcr->Job, jr.Job, sizeof(jcr->Job));
  jcr->dir_impl->jr.JobId = jr.JobId;
  bstrncpy(jcr->dir_impl->jr.Job, jr.Job, sizeof(jcr->dir_impl->jr.Job));
  jcr->dir_impl->jr.StartTime = jr.StartTime;
  jcr->dir_impl->jr.JobTDate = jr.JobTDate;

  // Continue the volume session of the interrupted job.
  jcr->rerunning = true;
  jcr->VolSessionId = jr.VolSessionId;
  jcr->VolSessionTime = jr.VolSessionTime;

  jcr->JobFiles = jr.JobFiles;
  jcr->dir_impl->resume_prior_job_bytes = jr.JobBytes;
  jcr->dir_impl->resume_fileset_id = jr.FileSetId;

  Jmsg(jcr, M_INFO, 0, T_("Resuming JobId %u, Job=%s, status was %c.\n"),
       jr.JobId, jr.Job, static_cast<char>(jr.JobStatus));

  return true;
}

bool CheckResumedFileset(JobControlRecord* jcr)
{
  if (jcr->dir_impl->jr.FileSetId != jcr->dir_impl->resume_fileset_id) {
    Jmsg(jcr, M_FATAL, 0,
         T_("Cannot resume JobId %u: the FileSet changed since it ran.\n"),
         jcr->JobId);
    return false;
  }
  return true;
}

// Leave out the volume if another job wrote at or behind the position.
static bool DropVolumeIfOverwritten(JobControlRecord* jcr, ResumePoint& rp)
{
  if (rp.media_id == 0) { return true; }

  bool found = false;
  if (DbLocker _{jcr->db}; !jcr->db->OtherJobsWroteFrom(
          jcr, rp.media_id, jcr->JobId, rp.file, rp.block, found)) {
    Jmsg(jcr, M_FATAL, 0, "%s", jcr->db->strerror());
    return false;
  }
  if (found) {
    rp.media_id = 0;
    rp.volume_name.clear();
  }
  return true;
}

// Ask the storage daemon which kind of device it reserved.
static bool AgreeOnResumePosition(JobControlRecord* jcr,
                                  const ResumePoint& tape,
                                  const ResumePoint& disk,
                                  ResumeDeviceKind& kind,
                                  bool& positioned)
{
  BareosSocket* sd = jcr->store_bsock;
  char ed1[50], ed2[50];
  char seek_mode[10];

  sd->fsend(resumecmd, edit_int64(tape.media_id, ed1), tape.file, tape.block,
            edit_int64(disk.media_id, ed2), disk.file, disk.block);
  if (BgetDirmsg(sd) <= 0
      || bsscanf(sd->msg, OK_resume, sizeof(seek_mode), seek_mode) != 1) {
    Jmsg(jcr, M_FATAL, 0, T_("Storage daemon cannot resume JobId %u: %s\n"),
         jcr->JobId, sd->msg);
    return false;
  }

  if (bstrcmp(seek_mode, "disk")) {
    kind = ResumeDeviceKind::kDisk;
    positioned = disk.media_id != 0;
  } else {
    /* Tape, or the device is not known yet: only what is safe on tape counts,
     * that is also safe on any other device. */
    kind = ResumeDeviceKind::kTape;
    positioned = bstrcmp(seek_mode, "tape") && tape.media_id != 0;
  }
  return true;
}

bool PrepareResumedJob(JobControlRecord* jcr)
{
  std::vector<ResumeJobMediaRecord> records;
  uint32_t highest_index = 0;

  {
    DbLocker _{jcr->db};
    if (!jcr->db->GetResumeJobMedia(jcr, jcr->JobId, records)
        || !jcr->db->GetHighestFileIndex(jcr, jcr->JobId, highest_index)) {
      Jmsg(jcr, M_FATAL, 0, "%s", jcr->db->strerror());
      return false;
    }
  }

  ResumePoint tape = FindResumePoint(records, ResumeDeviceKind::kTape);
  ResumePoint disk = FindResumePoint(records, ResumeDeviceKind::kDisk);
  if (!DropVolumeIfOverwritten(jcr, tape)
      || !DropVolumeIfOverwritten(jcr, disk)) {
    return false;
  }

  ResumeDeviceKind kind;
  bool positioned = false;
  if (!AgreeOnResumePosition(jcr, tape, disk, kind, positioned)) {
    return false;
  }
  const ResumePoint& rp = kind == ResumeDeviceKind::kDisk ? disk : tape;

  if (DbLocker _{jcr->db};
      !jcr->db->TrimJobForResume(jcr, jcr->JobId, rp.last_kept_jobmedia_id,
                                 rp.first_dropped_file_index)) {
    Jmsg(jcr, M_FATAL, 0, "%s", jcr->db->strerror());
    return false;
  }

  uint32_t kept_files = 0;
  if (DbLocker _{jcr->db};
      !jcr->db->CountJobFiles(jcr, jcr->JobId, kept_files)) {
    Jmsg(jcr, M_FATAL, 0, "%s", jcr->db->strerror());
    return false;
  }

  /* New files are numbered behind every index the interrupted job may have
   * used, also behind those that are dropped but may still be on the volume. */
  jcr->JobFiles = std::max(highest_index, rp.first_dropped_file_index) + 1;
  jcr->dir_impl->resume_kept_files = kept_files;
  jcr->dir_impl->resume_media_id = positioned ? rp.media_id : 0;
  jcr->dir_impl->resume_volume_may_shrink = positioned;

  if (positioned) {
    Jmsg(jcr, M_INFO, 0,
         T_("Keeping %u files of JobId %u, trying to continue on Volume "
            "\"%s\" where the interrupted run left it.\n"),
         kept_files, jcr->JobId, rp.volume_name.c_str());
  } else {
    Jmsg(jcr, M_INFO, 0,
         T_("Keeping %u files of JobId %u, continuing on the next volume "
            "with space.\n"),
         kept_files, jcr->JobId);
  }

  return true;
}

void FinishResumedJob(JobControlRecord* jcr)
{
  uint32_t files = 0;

  if (DbLocker _{jcr->db}; jcr->db->CountJobFiles(jcr, jcr->JobId, files)) {
    jcr->JobFiles = files;
  }
  jcr->JobBytes += jcr->dir_impl->resume_prior_job_bytes;
}

} /* namespace directordaemon */
