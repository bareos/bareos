/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2001-2012 Free Software Foundation Europe e.V.
   Copyright (C) 2011-2012 Planets Communications B.V.
   Copyright (C) 2013-2026 Bareos GmbH & Co. KG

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
// Kern Sibbald, May MMI
/**
 * @file
 * This file handles accepting Director Commands
 *
 * Most Director commands are handled here, with the
 * exception of the Job command command and subsequent
 * subcommands that are handled
 * in job.c.
 *
 * N.B. in this file, in general we must use lock_mutex(dev->mutex) rather
 * than dev->r_lock() so that we can examine the blocked
 * state rather than blocking ourselves because a Job
 * thread has the device blocked. In some "safe" cases,
 * we can do things to a blocked device. CAREFUL!!!!
 *
 * File daemon commands are handled in fd_cmds.c
 */

#include "include/bareos.h"
#include "lib/hello.h"
#include "stored/append.h"
#include "stored/stored.h"
#include "stored/acquire.h"
#include "stored/authenticate.h"
#include "stored/autochanger.h"
#include "stored/blocksize_boundaries.h"
#include "stored/bsr.h"
#include "stored/device_control_record.h"
#include "stored/sd_device_control_record.h"
#include "stored/fd_cmds.h"
#include "stored/stored_jcr_impl.h"
#include "stored/job.h"
#include "stored/label.h"
#include "stored/ndmp_tape.h"
#include "stored/reserve.h"
#include "stored/sd_cmds.h"
#include "stored/status.h"
#include "stored/sd_stats.h"
#include "stored/stored_globals.h"
#include "stored/wait.h"
#include "stored/job.h"
#include "stored/mac.h"
#include "include/protocol_types.h"
#include "lib/berrno.h"
#include "lib/bnet.h"
#include "lib/bsock.h"
#include "lib/bsock_tcp.h"
#include "lib/edit.h"
#include "lib/parse_bsr.h"
#include "lib/parse_conf.h"
#include "lib/thread_specific_data.h"
#include "lib/util.h"
#include "lib/watchdog.h"
#include "lib/global_resource.h"
#include "lib/version.h"
#include "include/jcr.h"

#include <memory>

/* Imported variables */
extern void terminate_child();

namespace {
/* Commands received from director that need scanning */
inline constexpr const char setbandwidth[] = "setbandwidth=%lld Job=%127s";
inline constexpr const char setdebugv0cmd[] = "setdebug=%d trace=%d";
inline constexpr const char setdebugv1cmd[]
    = "setdebug=%d trace=%d timestamp=%d";
inline constexpr const char cancelcmd[] = "cancel Job=%127s";
inline constexpr const char relabelcmd[]
    = "relabel %127s OldName=%127s NewName=%127s PoolName=%127s "
      "MediaType=%127s Slot=%hd drive=%hd MinBlocksize=%d MaxBlocksize=%d";
inline constexpr const char labelcmd[]
    = "label %127s VolumeName=%127s PoolName=%127s "
      "MediaType=%127s Slot=%hd drive=%hd MinBlocksize=%d MaxBlocksize=%d";
inline constexpr const char mountslotcmd[] = "mount %127s drive=%hd slot=%hd";
inline constexpr const char mountcmd[] = "mount %127s drive=%hd";
inline constexpr const char unmountcmd[] = "unmount %127s drive=%hd";
inline constexpr const char releasecmd[] = "release %127s drive=%hd";
inline constexpr const char readlabelcmd[]
    = "readlabel %127s Slot=%hd drive=%hd";
inline constexpr const char replicatecmd[]
    = "replicate JobId=%lu Job=%S address=%S port=%d ssl=%lu "
      "Authorization=%100s";
inline constexpr const char passiveclientcmd[]
    = "passive client address=%S port=%d ssl=%d";
inline constexpr const char resolvecmd[] = "resolve %S";
inline constexpr const char pluginoptionscmd[] = "pluginoptions %S";
inline constexpr const char resumecmd[]
    = "resume tape_mediaid=%lld tape_file=%u tape_block=%u"
      " disk_mediaid=%lld disk_file=%u disk_block=%u";

/* Responses sent to Director */
inline constexpr const char derrmsg[] = "3900 Invalid command:";
inline constexpr const char OKsetdebugv0[]
    = "3000 OK setdebug=%d tracefile=%s\n";
inline constexpr const char OKsetdebugv1[]
    = "3000 OK setdebug=%d trace=%d timestamp=%d tracefile=%s\n";
inline constexpr const char OKsetdevice[]
    = "3000 OK setdevice=%s autoselect=%d\n";
inline constexpr const char invalid_cmd[]
    = "3997 Invalid command for a Director with Monitor directive enabled.\n";
inline constexpr const char OK_bootstrap[] = "3000 OK bootstrap\n";
inline constexpr const char ERROR_bootstrap[] = "3904 Error bootstrap\n";
inline constexpr const char OK_replicate[] = "3000 OK replicate\n";
inline constexpr const char BADcmd[] = "3991 Bad %s command: %s\n";
inline constexpr const char OKBandwidth[] = "2000 OK Bandwidth\n";
inline constexpr const char OKpassive[] = "2000 OK passive client\n";
inline constexpr const char OKpluginoptions[] = "2000 OK plugin options\n";
inline constexpr const char OKsecureerase[] = "2000 OK SDSecureEraseCmd %s \n";
inline constexpr const char OK_resume[] = "3000 OK resume seek_mode=%s\n";

#define MAX_SETDEVICE_NAME_LENGTH 128  // including the trailing zero
inline constexpr const char setdevice_autoselect[]
    = "setdevice device=%127s autoselect=%d";
}  // namespace

namespace storagedaemon {
/* Forward referenced functions */
// static bool ActionOnPurgeCmd(JobControlRecord *jcr);
static bool BootstrapCmd(JobControlRecord* jcr);
static bool CancelCmd(JobControlRecord* cjcr);
static bool ChangerCmd(JobControlRecord* jcr);
static bool LabelCmd(JobControlRecord* jcr);
static bool ListenCmd(JobControlRecord* jcr);
static bool MountCmd(JobControlRecord* jcr);
static bool PassiveCmd(JobControlRecord* jcr);
static bool PluginoptionsCmd(JobControlRecord* jcr);
static bool ReadlabelCmd(JobControlRecord* jcr);
static bool ResolveCmd(JobControlRecord* jcr);
static bool RelabelCmd(JobControlRecord* jcr);
static bool ReleaseCmd(JobControlRecord* jcr);
static bool ReplicateCmd(JobControlRecord* jcr);
static bool RunCmd(JobControlRecord* jcr);
static bool ResumeCmd(JobControlRecord* jcr);
static bool SecureerasereqCmd(JobControlRecord* jcr);
static bool SetbandwidthCmd(JobControlRecord* jcr);
static bool SetdebugCmd(JobControlRecord* jcr);
static bool UnmountCmd(JobControlRecord* jcr);
static bool SetdeviceCmd(JobControlRecord* jcr);

static DeviceControlRecord* FindDevice(JobControlRecord* jcr,
                                       PoolMem& dev_name,
                                       drive_number_t drive,
                                       BlockSizeBoundaries* blocksizes);
static void ReadVolumeLabel(JobControlRecord* jcr,
                            DeviceControlRecord* dcr,
                            Device* dev,
                            slot_number_t slot);
static void LabelVolumeIfOk(DeviceControlRecord* dcr,
                            char* oldname,
                            char* newname,
                            char* poolname,
                            slot_number_t Slot,
                            bool relabel);
static int TryAutoloadDevice(JobControlRecord* jcr,
                             DeviceControlRecord* dcr,
                             slot_number_t slot,
                             const char* VolName);
static void SendDirBusyMessage(BareosSocket* dir, Device* dev);

struct s_sd_dir_cmds {
  const char* cmd;
  bool (*func)(JobControlRecord* jcr);
  bool monitoraccess; /* set if monitors can access this cmd */
};

/**
 * The following are the recognized commands from the Director.
 *
 * Keywords are sorted first longest match when the keywords start with the same
 * string.
 */
static struct s_sd_dir_cmds cmds[] = {
    // { "action_on_purge",  ActionOnPurgeCmd, false },
    {"autochanger", ChangerCmd, false},
    {"bootstrap", BootstrapCmd, false},
    {"cancel", CancelCmd, false},
    {"finish", FinishCmd, false}, /**< End of backup */
    {"JobId=", job_cmd, false},   /**< Start Job */
    {"label", LabelCmd, false},   /**< Label a tape */
    {"listen", ListenCmd, false}, /**< Listen for an incoming Storage Job */
    {"mount", MountCmd, false},
    {"nextrun", nextRunCmd,
     false}, /**< Prepare for next backup/restore part of same Job */
    {"passive", PassiveCmd, false},
    {"pluginoptions", PluginoptionsCmd, false},
    {"readlabel", ReadlabelCmd, false},
    {"relabel", RelabelCmd, false}, /**< Relabel a tape */
    {"release", ReleaseCmd, false},
    {"resolve", ResolveCmd, false},
    {"replicate", ReplicateCmd, false}, /**< Replicate data to an external SD */
    {"resume ", ResumeCmd, false},      /**< Where a resumed job continues */
    {"run", RunCmd, false},             /**< Start of Job */
    {"getSecureEraseCmd", SecureerasereqCmd, false},
    {"setbandwidth=", SetbandwidthCmd, false},
    {"setdebug=", SetdebugCmd, false},  /**< Set debug level */
    {"setdevice", SetdeviceCmd, false}, /**< Set device parameter */
    {"stats", StatsCmd, false},
    {"status", StatusCmd, true},
    {".status", DotstatusCmd, true},
    {"unmount", UnmountCmd, false},
    {"use storage=", use_cmd, false},
    {NULL, NULL, false} /**< list terminator */
};

static inline bool AreMaxConcurrentJobsExceeded()
{
  JobControlRecord* jcr;
  unsigned int cnt = 0;

  foreach_jcr (jcr) { cnt++; }
  endeach_jcr(jcr);

  return (cnt >= me->MaxConcurrentJobs) ? true : false;
}

/**
 * Connection request from an director.
 *
 * Basic tasks done here:
 *  - Create a JobControlRecord record
 *  - Authenticate the Director
 *  - We wait for a command
 *  - We execute the command
 *  - We continue or exit depending on the return status
 */
void* HandleDirectorConnection(BareosSocket* dir, DirectorResource* res)
{
  JobControlRecord* jcr;
  int i, errstat;
  int bnet_stat = 0;
  bool found, quit;

  if (AreMaxConcurrentJobsExceeded()) {
    Emsg0(M_ERROR, 0,
          T_("Number of Jobs exhausted, please increase "
             "MaximumConcurrentJobs\n"));
    dir->signal(BNET_TERMINATE);
    return NULL;
  }

  // This is a connection from the Director, so setup a JobControlRecord
  jcr = NewStoredJcr();
  NewPlugins(jcr);      /* instantiate plugins */
  jcr->dir_bsock = dir; /* save Director bsock */
  jcr->dir_bsock->SetJcr(jcr);
  jcr->sd_impl->director = res;

  // Initialize End Job condition variable
  errstat = pthread_cond_init(&jcr->sd_impl->job_end_wait, NULL);
  if (errstat != 0) {
    BErrNo be;
    Jmsg1(jcr, M_FATAL, 0, T_("Unable to init job end cond variable: ERR=%s\n"),
          be.bstrerror(errstat));
    goto bail_out;
  }

  Dmsg0(1000, "stored in start_job\n");

  SetJcrInThreadSpecificData(jcr);

  Dmsg0(90, "Message channel init completed.\n");

  quit = false;
  while (!quit) {
    // Read command
    if ((bnet_stat = dir->recv()) <= 0) { break; /* connection terminated */ }

    Dmsg1(199, "<dird: %s", dir->msg);

    // Ensure that device initialization is complete
    while (!init_done) { Bmicrosleep(1, 0); }

    found = false;
    for (i = 0; cmds[i].cmd; i++) {
      if (bstrncmp(cmds[i].cmd, dir->msg, strlen(cmds[i].cmd))) {
        if ((!cmds[i].monitoraccess) && (jcr->sd_impl->director->monitor)) {
          Dmsg1(100, "Command \"%s\" is invalid.\n", cmds[i].cmd);
          dir->fsend(invalid_cmd);
          dir->signal(BNET_EOD);
          break;
        }
        Dmsg1(200, "Do command: %s\n", cmds[i].cmd);
        if (!cmds[i].func(jcr)) { /* do command */
          quit = true;            /* error, get out */
          Dmsg1(190, "Command %s requests quit\n", cmds[i].cmd);
        }
        found = true; /* indicate command found */
        break;
      }
    }
    if (!found) { /* command not found */
      PoolMem err_msg;
      Mmsg(err_msg, "%s %s\n", derrmsg, dir->msg);
      dir->fsend("%s", err_msg.c_str());
      break;
    }
  }

bail_out:
  GeneratePluginEvent(jcr, bSdEventJobEnd);
  DequeueMessages(jcr); /* send any queued messages */
  dir->signal(BNET_TERMINATE);
  FreePlugins(jcr); /* release instantiated plugins */
  FreeJcr(jcr);

  return NULL;
}

/**
 * Handles the secureerase request
 * replies the configured secure erase command
 * or "*None*"
 */
static bool SecureerasereqCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;

  Dmsg1(220, "Secure Erase Cmd Request: %s\n",
        (me->secure_erase_cmdline ? me->secure_erase_cmdline : "*None*"));

  return dir->fsend(
      OKsecureerase,
      (me->secure_erase_cmdline ? me->secure_erase_cmdline : "*None*"));
}

// Set bandwidth limit as requested by the Director
static bool SetbandwidthCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;
  int64_t bw = 0;
  JobControlRecord* cjcr;
  char Job[MAX_NAME_LENGTH];

  *Job = 0;
  if (bsscanf(dir->msg, setbandwidth, &bw, Job) != 2 || bw < 0) {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("2991 Bad setbandwidth command: %s\n"), jcr->errmsg);
    return false;
  }

  if (*Job) {
    if (!(cjcr = get_jcr_by_full_name(Job))) {
      dir->fsend(T_("2901 Job %s not found.\n"), Job);
    } else {
      cjcr->max_bandwidth = bw;
      if (cjcr->store_bsock) {
        cjcr->store_bsock->SetBwlimit(bw);
        if (me->allow_bw_bursting) { cjcr->store_bsock->SetBwlimitBursting(); }
      }
      FreeJcr(cjcr);
    }
  } else {                          /* No job requested, apply globally */
    me->max_bandwidth_per_job = bw; /* Overwrite directive */
  }

  return dir->fsend(OKBandwidth);
}

// Set debug level as requested by the Director
static bool SetdebugCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;
  int32_t level, trace_flag, timestamp_flag;
  int scan;

  Dmsg1(10, "SetdebugCmd: %s\n", dir->msg);
  scan = bsscanf(dir->msg, setdebugv1cmd, &level, &trace_flag, &timestamp_flag);
  if (scan != 3) {
    scan = bsscanf(dir->msg, setdebugv0cmd, &level, &trace_flag);
  }
  if ((scan != 3 && scan != 2) || level < 0) {
    std::string cpy{dir->msg};
    dir->fsend(BADcmd, "setdebug", cpy.c_str());
    return false;
  }

  PoolMem tracefilename(PM_FNAME);
  Mmsg(tracefilename, "%s/%s.trace", TRACEFILEDIRECTORY, my_name);

  debug_level = level;
  SetTrace(trace_flag);
  if (scan == 3) {
    SetTimestamp(timestamp_flag);
    Dmsg4(50, "level=%d trace=%d timestamp=%d tracefilename=%s\n", level,
          GetTrace(), GetTimestamp(), tracefilename.c_str());
    return dir->fsend(OKsetdebugv1, level, GetTrace(), GetTimestamp(),
                      tracefilename.c_str());
  } else {
    Dmsg3(50, "level=%d trace=%d tracefilename=%s\n", level, GetTrace(),
          tracefilename.c_str());
    return dir->fsend(OKsetdebugv0, level, tracefilename.c_str());
  }
}

static DeviceResource* GetDeviceResource(const std::string& name)
{
  return static_cast<DeviceResource*>(
      my_config->GetResWithName(R_DEVICE, name.c_str()));
}

static bool SetdeviceCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;

  Dmsg1(10, "SetdeviceCmd: %s\n", dir->msg);

  std::vector<char> device_name(MAX_SETDEVICE_NAME_LENGTH);
  int autoselect_value = 0;
  int scan = bsscanf(dir->msg, setdevice_autoselect, device_name.data(),
                     &autoselect_value);
  if (scan != 2) {
    std::string cpy{dir->msg};
    dir->fsend(BADcmd, "setdevice", cpy.c_str());
    return false;
  }

  auto res = GetDeviceResource(device_name.data());
  if (res == nullptr) {
    std::string err{"Device not found: "};
    err += device_name.data();
    dir->fsend(BADcmd, "setdevice", err.c_str());
    return false;
  }

  res->autoselect = autoselect_value == 0 ? false : true;
  if (res->dev) { res->dev->autoselect = res->autoselect; }

  return dir->fsend(OKsetdevice, device_name.data(), autoselect_value);
}

/**
 * Cancel a Job
 *   Be careful, we switch to using the job's JobControlRecord! So, using
 *   BSOCKs on that jcr can have two threads in the same code.
 */
static bool CancelCmd(JobControlRecord* cjcr)
{
  BareosSocket* dir = cjcr->dir_bsock;
  int oldStatus;
  char Job[MAX_NAME_LENGTH];
  JobId_t JobId;
  JobControlRecord* jcr;
  int status;
  const char* reason;

  if (bsscanf(dir->msg, cancelcmd, Job) == 1) {
    status = JS_Canceled;
    reason = "canceled";
  } else {
    dir->fsend(T_("3903 Error scanning cancel command.\n"));
    goto bail_out;
  }

  // See if the Jobname is a number only then its a JobId.
  if (Is_a_number(Job)) {
    JobId = str_to_int64(Job);
    if (!(jcr = get_jcr_by_id(JobId))) {
      dir->fsend(T_("3904 Job %s not found.\n"), Job);
      goto bail_out;
    }
  } else {
    if (!(jcr = get_jcr_by_full_name(Job))) {
      dir->fsend(T_("3904 Job %s not found.\n"), Job);
      goto bail_out;
    }
  }

  oldStatus = jcr->getJobStatus();
  jcr->setJobStatusWithPriorityCheck(status);

  Dmsg2(800, "Cancel JobId=%" PRIu32 " %p\n", jcr->JobId, jcr);
  if (!jcr->authenticated
      && (oldStatus == JS_WaitFD || oldStatus == JS_WaitSD)) {
    jcr->sd_impl->job_start_wait.notify_one(); /* wake waiting thread */
  }

  if (jcr->file_bsock) {
    jcr->file_bsock->SetTerminated();
    jcr->file_bsock->SetTimedOut();
    Dmsg2(800, "Term bsock jid=%" PRIu32 " %p\n", jcr->JobId, jcr);
  } else {
    if (oldStatus != JS_WaitSD) {
      // Still waiting for FD to connect, release it
      jcr->sd_impl->job_start_wait.notify_one(); /* wake waiting job */
      Dmsg2(800, "Signal FD connect jid=%" PRIu32 " %p\n", jcr->JobId, jcr);
    }
  }

  // If thread waiting on mount, wake him
  if (jcr->sd_impl->dcr && jcr->sd_impl->dcr->dev
      && jcr->sd_impl->dcr->dev->waiting_for_mount()) {
    pthread_cond_broadcast(&jcr->sd_impl->dcr->dev->wait_next_vol);
    Dmsg1(100, "JobId=%" PRIu32 " broadcast wait_device_release\n", jcr->JobId);
    ReleaseDeviceCond();
  }

  if (jcr->sd_impl->read_dcr && jcr->sd_impl->read_dcr->dev
      && jcr->sd_impl->read_dcr->dev->waiting_for_mount()) {
    pthread_cond_broadcast(&jcr->sd_impl->read_dcr->dev->wait_next_vol);
    Dmsg1(100, "JobId=%" PRIu32 " broadcast wait_device_release\n", jcr->JobId);
    ReleaseDeviceCond();
  }

  /* See if the Job has a certain protocol.
   * When canceling a NDMP job make sure we call the end_of_ndmp_* functions. */
  switch (jcr->getJobProtocol()) {
    case PT_NDMP_BAREOS:
      switch (jcr->getJobType()) {
        case JT_BACKUP:
          EndOfNdmpBackup(jcr);
          break;
        case JT_RESTORE:
          EndOfNdmpRestore(jcr);
          break;
        default:
          break;
      }
  }

  pthread_cond_signal(&jcr->sd_impl->job_end_wait); /* wake waiting job */
  jcr->MyThreadSendSignal(kTimeoutSignal);

  dir->fsend(T_("3000 JobId=%" PRIu32 " Job=\"%s\" marked to be %s.\n"),
             jcr->JobId, jcr->Job, reason);
  FreeJcr(jcr);

bail_out:
  dir->signal(BNET_EOD);
  return true;
}

// Resolve a hostname
static bool ResolveCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;
  dlist<IPADDR>* addr_list;
  const char* errstr;
  char addresses[2048];
  char hostname[2048];

  bsscanf(dir->msg, resolvecmd, sizeof(hostname), hostname);

  if ((addr_list = BnetHost2IpAddrs(hostname, 0, &errstr)) == NULL) {
    dir->fsend(T_("%s: Failed to resolve %s\n"), my_name, hostname);
    goto bail_out;
  }

  dir->fsend(
      T_("%s resolves %s to %s\n"), my_name, hostname,
      BuildAddressesString(addr_list, addresses, sizeof(addresses), false));
  FreeAddresses(addr_list);

bail_out:
  dir->signal(BNET_EOD);
  return true;
}

static drive_number_t IntToDriveNumber(short int drive_input)
{
  return (drive_input == -1) ? kInvalidDriveNumber
                             : static_cast<drive_number_t>(drive_input);
}

static bool DoLabel(JobControlRecord* jcr, bool relabel)
{
  int len;
  POOLMEM *newname, *oldname, *poolname, *mediatype;
  PoolMem dev_name;
  BareosSocket* dir = jcr->dir_bsock;
  DeviceControlRecord* dcr;
  Device* dev;
  BlockSizeBoundaries blocksizes;
  bool ok = false;
  slot_number_t slot;

  /* Determine the length of the temporary buffers.
   * If the total length of the incoming message is less
   * then MAX_NAME_LENGTH we can use that as the upper limit.
   * If the incoming message is bigger then MAX_NAME_LENGTH
   * limit the temporary buffer to MAX_NAME_LENGTH bytes as
   * we use a sscanf %127s for reading the temporary buffer. */
  len = dir->message_length + 1;
  if (len > MAX_NAME_LENGTH) { len = MAX_NAME_LENGTH; }

  newname = GetMemory(len);
  oldname = GetMemory(len);
  poolname = GetMemory(len);
  mediatype = GetMemory(len);

  short int drive_input = -1;

  if (relabel) {
    if (bsscanf(dir->msg, relabelcmd, dev_name.c_str(), oldname, newname,
                poolname, mediatype, &slot, &drive_input,
                &blocksizes.min_block_size, &blocksizes.max_block_size)
        == 9) {
      ok = true;
    }
  } else {
    *oldname = 0;
    if (bsscanf(dir->msg, labelcmd, dev_name.c_str(), newname, poolname,
                mediatype, &slot, &drive_input, &blocksizes.min_block_size,
                &blocksizes.max_block_size)
        == 8) {
      ok = true;
    }
  }

  if (ok) {
    UnbashSpaces(newname);
    UnbashSpaces(oldname);
    UnbashSpaces(poolname);
    UnbashSpaces(mediatype);

    drive_number_t drive = IntToDriveNumber(drive_input);

    dcr = FindDevice(jcr, dev_name, drive, &blocksizes);
    if (dcr) {
      dev = dcr->dev;


      dev->Lock(); /* Use P to avoid indefinite block */
      dcr->VolMinBlocksize = blocksizes.min_block_size;
      dcr->VolMaxBlocksize = blocksizes.max_block_size;
      dev->SetBlocksizes(dcr); /* apply blocksizes from dcr to dev  */

      if (!dev->IsOpen() && !dev->IsBusy()) {
        Dmsg1(400, "Can %slabel. Device is not open\n", relabel ? "re" : "");
        LabelVolumeIfOk(dcr, oldname, newname, poolname, slot, relabel);
        dev->close(dcr);
        /* Under certain "safe" conditions, we can steal the lock */
      } else if (dev->CanStealLock()) {
        Dmsg0(400, "Can relabel. CanStealLock\n");
        LabelVolumeIfOk(dcr, oldname, newname, poolname, slot, relabel);
      } else if (dev->IsBusy() || dev->IsBlocked()) {
        SendDirBusyMessage(dir, dev);
      } else { /* device not being used */
        Dmsg0(400, "Can relabel. device not used\n");
        LabelVolumeIfOk(dcr, oldname, newname, poolname, slot, relabel);
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device \"%s\" not found or could not be opened.\n"),
                 dev_name.c_str());
    }
  } else {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("3903 Error scanning label command: %s\n"), jcr->errmsg);
  }
  FreeMemory(oldname);
  FreeMemory(newname);
  FreeMemory(poolname);
  FreeMemory(mediatype);
  dir->signal(BNET_EOD);
  return ok;
}

// Label a Volume
static bool LabelCmd(JobControlRecord* jcr)
{
  DoLabel(jcr, false);
  return true;
}

static bool RelabelCmd(JobControlRecord* jcr)
{
  DoLabel(jcr, true);
  return true;
}

/**
 * Read the tape label and determine if we can safely
 * label the tape (not a Bareos volume), then label it.
 *
 *  Enter with the mutex set
 */
static void LabelVolumeIfOk(DeviceControlRecord* dcr,
                            char* oldname,
                            char* newname,
                            char* poolname,
                            slot_number_t slot,
                            bool relabel)
{
  BareosSocket* dir = dcr->jcr->dir_bsock;
  bsteal_lock_t hold;
  Device* dev = dcr->dev;
  int label_status;
  DeviceMode mode;
  const char* volname = relabel ? oldname : newname;
  char ed1[50];

  StealDeviceLock(dev, &hold, BST_WRITING_LABEL);
  Dmsg1(100, "Stole device %s lock, writing label.\n", dev->print_name());

  Dmsg0(90, "TryAutoloadDevice - looking for volume_info\n");
  switch (TryAutoloadDevice(dcr->jcr, dcr, slot, volname)) {
    case -1:
      goto cleanup;
    case -2:
      goto bail_out;
    case 0:
    default:
      break;
  }

  // Ensure that the device is open -- AutoloadDevice() closes it
  if (dev->IsTape()) {
    mode = DeviceMode::OPEN_READ_WRITE;
  } else {
    mode = DeviceMode::CREATE_READ_WRITE;
  }

  // Set old volume name for open if relabeling
  dcr->setVolCatName(volname);

  if (!dev->open(dcr, mode)) {
    dir->fsend(T_("3910 Unable to open device \"%s\": ERR=%s\n"),
               dev->print_name(), dev->bstrerror());
    goto cleanup;
  }

  // See what we have for a Volume
  label_status = ReadDevVolumeLabel(dcr);

  // Set new volume name
  dcr->setVolCatName(newname);
  switch (label_status) {
    case VOL_NAME_ERROR:
    case VOL_VERSION_ERROR:
    case VOL_LABEL_ERROR:
    case VOL_OK:
      if (!relabel) {
        dir->fsend(T_("3920 Cannot label Volume because it is already labeled: "
                      "\"%s\"\n"),
                   dev->VolHdr.VolumeName);
        goto cleanup;
      }

      // Relabel request. If oldname matches, continue
      if (!bstrcmp(oldname, dev->VolHdr.VolumeName)) {
        dir->fsend(T_("3921 Wrong volume mounted.\n"));
        goto cleanup;
      }

      if (dev->label_type != B_BAREOS_LABEL) {
        dir->fsend(T_("3922 Cannot relabel an ANSI/IBM labeled Volume.\n"));
        goto cleanup;
      }
      [[fallthrough]];
    case VOL_IO_ERROR:
    case VOL_NO_LABEL:
      if (!WriteNewVolumeLabelToDev(dcr, newname, poolname, relabel)) {
        dir->fsend(T_("3912 Failed to label Volume: ERR=%s\n"),
                   dev->bstrerror());
        goto cleanup;
      }
      bstrncpy(dcr->VolumeName, newname, sizeof(dcr->VolumeName));

      // The following 3000 OK label. string is scanned in ua_label.c
      dir->fsend("3000 OK label. VolFiles=%" PRIu32
                 " VolBytes=%s Volume=\"%s\""
                 " Device=%s\n",
                 dev->file, edit_uint64(dev->VolCatInfo.VolCatBytes, ed1),
                 newname, dev->print_name());
      break;
    case VOL_NO_MEDIA:
      dir->fsend(T_("3914 Failed to label Volume (no media): ERR=%s\n"),
                 dev->bstrerror());
      break;
    default:
      dir->fsend(T_("3913 Cannot label Volume. "
                    "Unknown status %d from ReadVolumeLabel()\n"),
                 label_status);
      break;
  }

cleanup:
  if (dev->IsOpen() && !dev->HasCap(CAP_ALWAYSOPEN)) { dev->close(dcr); }
  if (!dev->IsOpen()) { dev->ClearVolhdr(); }
  VolumeUnused(dcr); /* no longer using volume */

bail_out:
  GiveBackDeviceLock(dev, &hold);

  return;
}

/**
 * Read the tape label
 *
 *  Enter with the mutex set
 */
static bool ReadLabel(DeviceControlRecord* dcr)
{
  int ok;
  JobControlRecord* jcr = dcr->jcr;
  BareosSocket* dir = jcr->dir_bsock;
  bsteal_lock_t hold;
  Device* dev = dcr->dev;

  StealDeviceLock(dev, &hold, BST_DOING_ACQUIRE);

  dcr->VolumeName[0] = 0;
  dev->ClearLabeled(); /* force read of label */
  switch (ReadDevVolumeLabel(dcr)) {
    case VOL_OK:
      dir->fsend(T_("3001 Mounted Volume: %s\n"), dev->VolHdr.VolumeName);
      ok = true;
      break;
    default:
      dir->fsend(
          T_("3902 Cannot mount Volume on Storage Device \"%s\" because:\n%s"),
          dev->print_name(), jcr->errmsg);
      ok = false;
      break;
  }
  VolumeUnused(dcr);
  GiveBackDeviceLock(dev, &hold);
  return ok;
}

// Searches for device by name, and if found, creates a dcr and returns it.
static DeviceControlRecord* FindDevice(JobControlRecord* jcr,
                                       PoolMem& devname,
                                       drive_number_t drive,
                                       BlockSizeBoundaries* blocksizes)
{
  AutochangerResource* changer;
  DeviceControlRecord* dcr = NULL;
  DeviceResource* target_device = nullptr;
  UnbashSpaces(devname);

  {
    DeviceResource* device_resource;
    foreach_res (device_resource, R_DEVICE) {
      // Find resource, and make sure we were able to open it
      if (bstrcmp(device_resource->resource_name_, devname.c_str())) {
        if (!device_resource->dev) {
          device_resource->dev = FactoryCreateDevice(jcr, device_resource);
        }
        if (!device_resource->dev) {
          Jmsg(jcr, M_WARNING, 0,
               T_("\n"
                  "     Device \"%s\" requested by DIR could not be opened or "
                  "does not exist.\n"),
               devname.c_str());
          continue;
        }
        Dmsg1(20, "Found device %s\n", device_resource->resource_name_);
        target_device = device_resource;
        break;
      }
    }
  }

  if (!target_device) {
    foreach_res (changer, R_AUTOCHANGER) {
      // Find resource, and make sure we were able to open it
      if (bstrcmp(devname.c_str(), changer->resource_name_)) {
        // Try each device in this AutoChanger
        if (changer->device_resources) {
          for (auto* device_resource : changer->device_resources) {
            Dmsg1(100, "Try changer device %s\n",
                  device_resource->resource_name_);
            if (!device_resource->dev) {
              device_resource->dev = FactoryCreateDevice(jcr, device_resource);
            }
            if (!device_resource->dev) {
              Dmsg1(100, "Device %s could not be opened. Skipped\n",
                    devname.c_str());
              Jmsg(jcr, M_WARNING, 0,
                   T_("\n"
                      "     Device \"%s\" in changer \"%s\" requested by DIR "
                      "could not be opened or does not exist.\n"),
                   device_resource->resource_name_, devname.c_str());
              continue;
            }
            if ((drive == kInvalidDriveNumber
                 && device_resource->dev->autoselect)
                || drive == device_resource->dev->drive) {
              Dmsg1(20, "Found changer device %s\n",
                    device_resource->resource_name_);
              target_device = device_resource;
              break;
            }
            Dmsg3(100, "Device %s drive wrong: want=%hd got=%hd skipping\n",
                  devname.c_str(), drive, device_resource->dev->drive);
          }
          if (!target_device) {
            Jmsg(jcr, M_ERROR, 0,
                 T_("Drive number \"%d\" for device \"%s\" not found.\n"),
                 drive, devname.c_str());
          }
        }
        break; /* we found it but could not open a device */
      }
    }
  }

  if (target_device) {
    Dmsg1(100, "Found device %s\n", target_device->resource_name_);
    dcr = new StorageDaemonDeviceControlRecord;
    SetupNewDcrDevice(jcr, dcr, target_device->dev, blocksizes);
    dcr->SetWillWrite();
    dcr->device_resource = target_device;
  }

  return dcr;
}

// Mount command from Director
static bool MountCmd(JobControlRecord* jcr)
{
  PoolMem devname;
  BareosSocket* dir = jcr->dir_bsock;
  Device* dev;
  DeviceControlRecord* dcr;
  slot_number_t slot = 0;

  short int drive_input = -1;
  bool ok
      = bsscanf(dir->msg, mountslotcmd, devname.c_str(), &drive_input, &slot)
        == 3;

  if (!ok) {
    ok = bsscanf(dir->msg, mountcmd, devname.c_str(), &drive_input) == 2;
  }

  Dmsg3(100, "ok=%d drive=%hd slot=%hd\n", ok, drive_input, slot);
  if (ok) {
    drive_number_t drive = IntToDriveNumber(drive_input);
    dcr = FindDevice(jcr, devname, drive, NULL);
    if (dcr) {
      dev = dcr->dev;
      dev->Lock(); /* Use P to avoid indefinite block */
      Dmsg2(100, "mount cmd blocked=%d MustUnload=%d\n", dev->blocked(),
            dev->MustUnload());
      switch (dev->blocked()) { /* device blocked? */
        case BST_WAITING_FOR_SYSOP:
          /* Someone is waiting, wake him */
          Dmsg0(100, "Waiting for mount. Attempting to wake thread\n");
          dev->SetBlocked(BST_MOUNT);
          dir->fsend("3001 OK mount requested. %sDevice=%s\n",
                     (slot > 0) ? T_("Specified slot ignored. ") : "",
                     dev->print_name());
          pthread_cond_broadcast(&dev->wait_next_vol);
          Dmsg1(100, "JobId=%" PRIu32 " broadcast wait_device_release\n",
                dcr->jcr->JobId);
          ReleaseDeviceCond();
          break;

        /* In both of these two cases, we (the user) unmounted the Volume */
        case BST_UNMOUNTED_WAITING_FOR_SYSOP:
        case BST_UNMOUNTED:
          Dmsg2(100, "Unmounted changer=%d slot=%hd\n",
                dev->AttachedToAutochanger(), slot);
          if (dev->AttachedToAutochanger() && slot > 0) {
            TryAutoloadDevice(jcr, dcr, slot, "");
          }
          /* We freed the device, so reopen it and wake any waiting threads */
          if (!dev->open(dcr, DeviceMode::OPEN_READ_ONLY)) {
            dir->fsend(T_("3901 Unable to open device %s: ERR=%s\n"),
                       dev->print_name(), dev->bstrerror());
            if (dev->blocked() == BST_UNMOUNTED) {
              /* We blocked the device, so unblock it */
              Dmsg0(100, "Unmounted. Unblocking device\n");
              UnblockDevice(dev);
            }
            break;
          }
          ReadDevVolumeLabel(dcr);
          if (dev->blocked() == BST_UNMOUNTED) {
            /* We blocked the device, so unblock it */
            Dmsg0(100, "Unmounted. Unblocking device\n");
            ReadLabel(dcr); /* this should not be necessary */
            UnblockDevice(dev);
          } else {
            Dmsg0(100,
                  "Unmounted waiting for mount. Attempting to wake thread\n");
            dev->SetBlocked(BST_MOUNT);
          }
          if (dev->IsLabeled()) {
            dir->fsend(T_("3001 Device %s is mounted with Volume \"%s\"\n"),
                       dev->print_name(), dev->VolHdr.VolumeName);
          } else {
            dir->fsend(
                T_("3905 Device %s open but no Bareos volume is mounted.\n"
                   "If this is not a blank tape, try unmounting and remounting "
                   "the Volume.\n"),
                dev->print_name());
          }
          pthread_cond_broadcast(&dev->wait_next_vol);
          Dmsg1(100, "JobId=%" PRIu32 " broadcast wait_device_release\n",
                dcr->jcr->JobId);
          ReleaseDeviceCond();
          break;

        case BST_DOING_ACQUIRE:
          dir->fsend(T_("3001 Device %s is doing acquire.\n"),
                     dev->print_name());
          break;

        case BST_WRITING_LABEL:
          dir->fsend(T_("3903 Device %s is being labeled.\n"),
                     dev->print_name());
          break;

        case BST_NOT_BLOCKED:
          Dmsg2(100, "Not blocked changer=%d slot=%hd\n",
                dev->AttachedToAutochanger(), slot);
          if (dev->AttachedToAutochanger() && slot > 0) {
            TryAutoloadDevice(jcr, dcr, slot, "");
          }
          if (dev->IsOpen()) {
            if (dev->IsLabeled()) {
              dir->fsend(T_("3001 Device %s is mounted with Volume \"%s\"\n"),
                         dev->print_name(), dev->VolHdr.VolumeName);
            } else {
              dir->fsend(
                  T_("3905 Device %s open but no Bareos volume is mounted.\n"
                     "If this is not a blank tape, try unmounting and "
                     "remounting the Volume.\n"),
                  dev->print_name());
            }
          } else if (dev->IsTape()) {
            if (!dev->open(dcr, DeviceMode::OPEN_READ_ONLY)) {
              dir->fsend(T_("3901 Unable to open device %s: ERR=%s\n"),
                         dev->print_name(), dev->bstrerror());
              break;
            }
            ReadLabel(dcr);
            if (dev->IsLabeled()) {
              dir->fsend(
                  T_("3001 Device %s is already mounted with Volume \"%s\"\n"),
                  dev->print_name(), dev->VolHdr.VolumeName);
            } else {
              dir->fsend(
                  T_("3905 Device %s open but no Bareos volume is mounted.\n"
                     "If this is not a blank tape, try unmounting and "
                     "remounting the Volume.\n"),
                  dev->print_name());
            }
            if (dev->IsOpen() && !dev->HasCap(CAP_ALWAYSOPEN)) {
              dev->close(dcr);
            }
          } else if (dev->IsUnmountable()) {
            if (dev->mount(dcr, 1)) {
              dir->fsend(T_("3002 Device %s is mounted.\n"), dev->print_name());
            } else {
              dir->fsend(T_("3907 %s"), dev->bstrerror());
            }
          } else { /* must be file */
            dir->fsend(T_("3906 File device %s is always mounted.\n"),
                       dev->print_name());
            pthread_cond_broadcast(&dev->wait_next_vol);
            Dmsg1(100, "JobId=%" PRIu32 " broadcast wait_device_release\n",
                  dcr->jcr->JobId);
            ReleaseDeviceCond();
          }
          break;

        case BST_RELEASING:
          dir->fsend(T_("3930 Device %s is being released.\n"),
                     dev->print_name());
          break;

        default:
          dir->fsend(T_("3905 Unknown wait state %d\n"), dev->blocked());
          break;
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device %s not found or could not be opened.\n"),
                 devname.c_str());
    }
  } else {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("3909 Error scanning mount command: %s\n"), jcr->errmsg);
  }
  dir->signal(BNET_EOD);
  return true;
}

// unmount command from Director
static bool UnmountCmd(JobControlRecord* jcr)
{
  PoolMem devname;
  BareosSocket* dir = jcr->dir_bsock;
  Device* dev;
  DeviceControlRecord* dcr;

  short int drive_input = -1;
  if (bsscanf(dir->msg, unmountcmd, devname.c_str(), &drive_input) == 2) {
    drive_number_t drive = IntToDriveNumber(drive_input);
    dcr = FindDevice(jcr, devname, drive, NULL);
    if (dcr) {
      dev = dcr->dev;
      dev->Lock(); /* Use P to avoid indefinite block */
      if (!dev->IsOpen()) {
        if (!dev->IsBusy()) { UnloadAutochanger(dcr, kInvalidSlotNumber); }
        if (dev->IsUnmountable()) {
          if (dev->unmount(dcr, 0)) {
            dir->fsend(T_("3002 Device \"%s\" unmounted.\n"),
                       dev->print_name());
          } else {
            dir->fsend(T_("3907 %s"), dev->bstrerror());
          }
        } else {
          Dmsg0(90, "Device already unmounted\n");
          dir->fsend(T_("3901 Device \"%s\" is already unmounted.\n"),
                     dev->print_name());
        }
      } else if (dev->blocked() == BST_WAITING_FOR_SYSOP) {
        Dmsg2(90, "%d waiter dev_block=%d. doing unmount\n", dev->num_waiting,
              dev->blocked());
        if (!UnloadAutochanger(dcr, kInvalidSlotNumber)) {
          /* ***FIXME**** what is this ????  */
          dev->close(dcr);
          FreeVolume(dev);
        }
        if (dev->IsUnmountable() && !dev->unmount(dcr, 0)) {
          dir->fsend(T_("3907 %s"), dev->bstrerror());
        } else {
          dev->SetBlocked(BST_UNMOUNTED_WAITING_FOR_SYSOP);
          dir->fsend(T_("3001 Device \"%s\" unmounted.\n"), dev->print_name());
        }

      } else if (dev->blocked() == BST_DOING_ACQUIRE) {
        dir->fsend(T_("3902 Device \"%s\" is busy in acquire.\n"),
                   dev->print_name());

      } else if (dev->blocked() == BST_WRITING_LABEL) {
        dir->fsend(T_("3903 Device \"%s\" is being labeled.\n"),
                   dev->print_name());

      } else if (dev->IsBusy()) {
        SendDirBusyMessage(dir, dev);
      } else { /* device not being used */
        Dmsg0(90, "Device not in use, unmounting\n");
        /* On FreeBSD, I am having ASSERT() failures in BlockDevice()
         * and I can only imagine that the thread id that we are
         * leaving in no_wait_id is being re-used. So here,
         * we simply do it by hand.  Gross, but a solution.
         */
        /*  BlockDevice(dev, BST_UNMOUNTED); replace with 2 lines below */
        dev->SetBlocked(BST_UNMOUNTED);
        ClearThreadId(dev->no_wait_id);
        if (!UnloadAutochanger(dcr, kInvalidSlotNumber)) {
          dev->close(dcr);
          FreeVolume(dev);
        }
        if (dev->IsUnmountable() && !dev->unmount(dcr, 0)) {
          dir->fsend(T_("3907 %s"), dev->bstrerror());
        } else {
          dir->fsend(T_("3002 Device \"%s\" unmounted.\n"), dev->print_name());
        }
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device \"%s\" not found or could not be opened.\n"),
                 devname.c_str());
    }
  } else {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("3907 Error scanning unmount command: %s\n"), jcr->errmsg);
  }
  dir->signal(BNET_EOD);
  return true;
}

/**
 * Release command from Director. This rewinds the device and if
 *   configured does a offline and ensures that Bareos will
 *   re-read the label of the tape before continuing. This gives
 *   the operator the chance to change the tape anytime before the
 *   next job starts.
 */
static bool ReleaseCmd(JobControlRecord* jcr)
{
  PoolMem devname;
  BareosSocket* dir = jcr->dir_bsock;
  Device* dev;
  DeviceControlRecord* dcr;
  short int drive_input = -1;

  if (bsscanf(dir->msg, releasecmd, devname.c_str(), &drive_input) == 2) {
    drive_number_t drive = IntToDriveNumber(drive_input);
    dcr = FindDevice(jcr, devname, drive, NULL);
    if (dcr) {
      dev = dcr->dev;
      dev->Lock(); /* Use P to avoid indefinite block */
      if (!dev->IsOpen()) {
        if (!dev->IsBusy()) { UnloadAutochanger(dcr, kInvalidSlotNumber); }
        Dmsg0(90, "Device already released\n");
        dir->fsend(T_("3921 Device \"%s\" already released.\n"),
                   dev->print_name());

      } else if (dev->blocked() == BST_WAITING_FOR_SYSOP) {
        Dmsg2(90, "%d waiter dev_block=%d.\n", dev->num_waiting,
              dev->blocked());
        UnloadAutochanger(dcr, kInvalidSlotNumber);
        dir->fsend(T_("3922 Device \"%s\" waiting for sysop.\n"),
                   dev->print_name());

      } else if (dev->blocked() == BST_UNMOUNTED_WAITING_FOR_SYSOP) {
        Dmsg2(90, "%d waiter dev_block=%d. doing unmount\n", dev->num_waiting,
              dev->blocked());
        dir->fsend(T_("3922 Device \"%s\" waiting for mount.\n"),
                   dev->print_name());

      } else if (dev->blocked() == BST_DOING_ACQUIRE) {
        dir->fsend(T_("3923 Device \"%s\" is busy in acquire.\n"),
                   dev->print_name());

      } else if (dev->blocked() == BST_WRITING_LABEL) {
        dir->fsend(T_("3914 Device \"%s\" is being labeled.\n"),
                   dev->print_name());

      } else if (dev->IsBusy()) {
        SendDirBusyMessage(dir, dev);
      } else { /* device not being used */
        Dmsg0(90, "Device not in use, releasing\n");
        dcr->ReleaseVolume();
        dir->fsend(T_("3022 Device \"%s\" released.\n"), dev->print_name());
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device \"%s\" not found or could not be opened.\n"),
                 devname.c_str());
    }
  } else {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("3927 Error scanning release command: %s\n"), jcr->errmsg);
  }
  dir->signal(BNET_EOD);
  return true;
}

static pthread_mutex_t bsr_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint32_t bsr_uniq = 0;

static inline bool GetBootstrapFile(JobControlRecord* jcr, BareosSocket* sock)
{
  POOLMEM* fname = GetPoolMemory(PM_FNAME);
  FILE* bs;
  bool ok = false;

  if (jcr->RestoreBootstrap) {
    SecureErase(jcr, jcr->RestoreBootstrap);
    FreePoolMemory(jcr->RestoreBootstrap);
  }
  lock_mutex(bsr_mutex);
  bsr_uniq++;
  Mmsg(fname, "%s/%s.%s.%" PRIu32 ".bootstrap", me->working_directory,
       me->resource_name_, jcr->Job, bsr_uniq);
  unlock_mutex(bsr_mutex);
  Dmsg1(400, "bootstrap=%s\n", fname);
  jcr->RestoreBootstrap = fname;
  bs = fopen(fname, "a+b"); /* create file */
  if (!bs) {
    BErrNo be;
    Jmsg(jcr, M_FATAL, 0, T_("Could not create bootstrap file %s: ERR=%s\n"),
         jcr->RestoreBootstrap, be.bstrerror());
    goto bail_out;
  }
  Dmsg0(10, "=== Bootstrap file ===\n");
  while (sock->recv() >= 0) {
    Dmsg1(10, "%s", sock->msg);
    fputs(sock->msg, bs);
  }
  fclose(bs);
  Dmsg0(10, "=== end bootstrap file ===\n");
  jcr->sd_impl->read_session.bsr
      = libbareos::parse_bsr(jcr, jcr->RestoreBootstrap);
  if (!jcr->sd_impl->read_session.bsr) {
    Jmsg(jcr, M_FATAL, 0, T_("Error parsing bootstrap file.\n"));
    goto bail_out;
  }
  if (debug_level >= 10) {
    libbareos::DumpBsr(jcr->sd_impl->read_session.bsr, true);
  }
  /* If we got a bootstrap, we are reading, so create read volume list */
  CreateRestoreVolumeList(jcr);
  ok = true;

bail_out:
  SecureErase(jcr, jcr->RestoreBootstrap);
  FreePoolMemory(jcr->RestoreBootstrap);
  jcr->RestoreBootstrap = NULL;
  if (!ok) {
    sock->fsend(ERROR_bootstrap);
    return false;
  }
  return sock->fsend(OK_bootstrap);
}

static bool BootstrapCmd(JobControlRecord* jcr)
{
  return GetBootstrapFile(jcr, jcr->dir_bsock);
}

// Autochanger command from Director
static bool ChangerCmd(JobControlRecord* jcr)
{
  slot_number_t src_slot = 0;
  slot_number_t dst_slot = 0;
  PoolMem devname;
  BareosSocket* dir = jcr->dir_bsock;
  Device* dev;
  DeviceControlRecord* dcr;
  const char* cmd = NULL;
  bool ok = false;
  bool is_transfer = false;
  /* A safe_cmd may call autochanger script but does not load/unload
   *    slots so it can be done at the same time that the drive is open. */
  bool safe_cmd = false;

  if (bsscanf(dir->msg, "autochanger listall %127s", devname.c_str()) == 1) {
    cmd = "listall";
    safe_cmd = ok = true;
  } else if (bsscanf(dir->msg, "autochanger list %127s", devname.c_str())
             == 1) {
    cmd = "list";
    safe_cmd = ok = true;
  } else if (bsscanf(dir->msg, "autochanger slots %127s", devname.c_str())
             == 1) {
    cmd = "slots";
    safe_cmd = ok = true;
  } else if (bsscanf(dir->msg, "autochanger drives %127s", devname.c_str())
             == 1) {
    cmd = "drives";
    safe_cmd = ok = true;
  } else if (bsscanf(dir->msg, "autochanger transfer %127s %hd %hd",
                     devname.c_str(), &src_slot, &dst_slot)
             == 3) {
    cmd = "transfer";
    safe_cmd = ok = true;
    is_transfer = true;
  }
  if (ok) {
    dcr = FindDevice(jcr, devname, kInvalidDriveNumber, NULL);
    if (dcr) {
      dev = dcr->dev;
      dev->Lock(); /* Use P to avoid indefinite block */
      if (!dev->device_resource->changer_res) {
        dir->fsend(T_("3998 Device \"%s\" is not an autochanger.\n"),
                   dev->print_name());
        /* Under certain "safe" conditions, we can steal the lock */
      } else if (safe_cmd || !dev->IsOpen() || dev->CanStealLock()) {
        if (is_transfer) {
          AutochangerTransferCmd(dcr, dir, src_slot, dst_slot);
        } else {
          AutochangerCmd(dcr, dir, cmd);
        }
      } else if (dev->IsBusy() || dev->IsBlocked()) {
        SendDirBusyMessage(dir, dev);
      } else { /* device not being used */
        if (is_transfer) {
          AutochangerTransferCmd(dcr, dir, src_slot, dst_slot);
        } else {
          AutochangerCmd(dcr, dir, cmd);
        }
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device \"%s\" not found or could not be opened.\n"),
                 devname.c_str());
    }
  } else { /* error on scanf */
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(
        T_("3908 Error scanning autochanger drives/list/slots command: %s\n"),
        jcr->errmsg);
  }
  dir->signal(BNET_EOD);
  return true;
}

// Read and return the Volume label
static bool ReadlabelCmd(JobControlRecord* jcr)
{
  PoolMem devname;
  BareosSocket* dir = jcr->dir_bsock;
  Device* dev;
  DeviceControlRecord* dcr;
  slot_number_t slot;
  short int drive_input = -1;

  if (bsscanf(dir->msg, readlabelcmd, devname.c_str(), &slot, &drive_input)
      == 3) {
    drive_number_t drive = IntToDriveNumber(drive_input);
    dcr = FindDevice(jcr, devname, drive, NULL);
    if (dcr) {
      dev = dcr->dev;
      dev->Lock(); /* Use P to avoid indefinite block */
      if (!dev->IsOpen()) {
        ReadVolumeLabel(jcr, dcr, dev, slot);
        dev->close(dcr);
        /* Under certain "safe" conditions, we can steal the lock */
      } else if (dev->CanStealLock()) {
        ReadVolumeLabel(jcr, dcr, dev, slot);
      } else if (dev->IsBusy() || dev->IsBlocked()) {
        SendDirBusyMessage(dir, dev);
      } else { /* device not being used */
        ReadVolumeLabel(jcr, dcr, dev, slot);
      }
      dev->Unlock();
      FreeDeviceControlRecord(dcr);
    } else {
      dir->fsend(T_("3999 Device \"%s\" not found or could not be opened.\n"),
                 devname.c_str());
    }
  } else {
    PmStrcpy(jcr->errmsg, dir->msg);
    dir->fsend(T_("3909 Error scanning readlabel command: %s\n"), jcr->errmsg);
  }
  dir->signal(BNET_EOD);
  return true;
}

/**
 * Read the tape label
 *
 *  Enter with the mutex set
 */
static void ReadVolumeLabel(JobControlRecord* jcr,
                            DeviceControlRecord* dcr,
                            Device* dev,
                            slot_number_t Slot)
{
  BareosSocket* dir = jcr->dir_bsock;
  bsteal_lock_t hold;

  dcr->SetDev(dev);
  StealDeviceLock(dev, &hold, BST_WRITING_LABEL);

  switch (TryAutoloadDevice(dcr->jcr, dcr, Slot, "")) {
    case -1:
    case -2:
      goto bail_out;
    case 0:
    default:
      break;
  }

  dev->ClearLabeled(); /* force read of label */
  switch (ReadDevVolumeLabel(dcr)) {
    case VOL_OK:
      /* DO NOT add quotes around the Volume name. It is scanned in the DIR */
      dir->fsend(T_("3001 Volume=%s Slot=%hd\n"), dev->VolHdr.VolumeName, Slot);
      Dmsg1(100, "Volume: %s\n", dev->VolHdr.VolumeName);
      break;
    default:
      dir->fsend(
          T_("3902 Cannot mount Volume on Storage Device \"%s\" because:\n%s"),
          dev->print_name(), jcr->errmsg);
      break;
  }

bail_out:
  GiveBackDeviceLock(dev, &hold);

  return;
}

/**
 * Try autoloading a device.
 *
 * Returns: 1 on success
 *          0 on failure (no changer available)
 *         -1 on error on autochanger
 *         -2 on error locking the autochanger
 */
static int TryAutoloadDevice(JobControlRecord* jcr,
                             DeviceControlRecord* dcr,
                             slot_number_t Slot,
                             const char* VolName)
{
  BareosSocket* dir = jcr->dir_bsock;

  bstrncpy(dcr->VolumeName, VolName, sizeof(dcr->VolumeName));
  dcr->VolCatInfo.Slot = Slot;
  dcr->VolCatInfo.InChanger = Slot > 0;

  return AutoloadDevice(dcr, 0, dir);
}

static void SendDirBusyMessage(BareosSocket* dir, Device* dev)
{
  if (dev->IsBlocked()) {
    switch (dev->blocked()) {
      case BST_UNMOUNTED:
        dir->fsend(T_("3931 Device \"%s\" is BLOCKED. user unmounted.\n"),
                   dev->print_name());
        break;
      case BST_UNMOUNTED_WAITING_FOR_SYSOP:
        dir->fsend(T_("3932 Device \"%s\" is BLOCKED. user unmounted during "
                      "wait for media/mount.\n"),
                   dev->print_name());
        break;
      case BST_WAITING_FOR_SYSOP:
        dir->fsend(T_("3933 Device \"%s\" is BLOCKED waiting for media.\n"),
                   dev->print_name());
        break;
      case BST_DOING_ACQUIRE:
        dir->fsend(T_("3934 Device \"%s\" is being initialized.\n"),
                   dev->print_name());
        break;
      case BST_WRITING_LABEL:
        dir->fsend(T_("3935 Device \"%s\" is blocked labeling a Volume.\n"),
                   dev->print_name());
        break;
      default:
        dir->fsend(T_("3935 Device \"%s\" is blocked for unknown reason.\n"),
                   dev->print_name());
        break;
    }
  } else if (dev->CanRead()) {
    dir->fsend(T_("3936 Device \"%s\" is busy reading.\n"), dev->print_name());
  } else {
    dir->fsend(T_("3937 Device \"%s\" is busy with writers=%d reserved=%d.\n"),
               dev->print_name(), dev->num_writers, dev->NumReserved());
  }
}

static void SetStorageAuthKeyAndTlsPolicy(JobControlRecord* jcr,
                                          char* key,
                                          TlsPolicy policy)
{
  if (!*key) { return; }

  if (jcr->sd_auth_key) { free(jcr->sd_auth_key); }

  jcr->sd_auth_key = strdup(key);
  Dmsg0(5, "set sd auth key\n");

  jcr->sd_tls_policy = policy;
  Dmsg1(5, "set sd ssl_policy to %u\n", policy);
}

// Listen for incoming replication session from other SD.
static bool ListenCmd(JobControlRecord* jcr) { return DoListenRun(jcr); }

enum class ReplicateCmdState
{
  kInit,
  kConnected,
  kTlsEstablished,
  kAuthenticated,
  kError
};

class ReplicateCmdConnectState {
  JobControlRecord* jcr_;
  ReplicateCmdState state_;

 public:
  ReplicateCmdConnectState(JobControlRecord* jcr)
      : jcr_(jcr), state_(ReplicateCmdState::kInit)
  {
  }

  ~ReplicateCmdConnectState()
  {
    if (state_ == ReplicateCmdState::kInit
        || state_ == ReplicateCmdState::kError) {
      if (!jcr_) { return; }
      if (jcr_->dir_bsock) {
        std::string cpy{jcr_->dir_bsock->msg};
        jcr_->dir_bsock->fsend(BADcmd, "replicate", cpy.c_str());
      }
      jcr_->store_bsock = nullptr;
    }
  }
  void operator()(ReplicateCmdState state) { state_ = state; }
};

static bool ReplicateCmd(JobControlRecord* jcr)
{
  int stored_port;      /* storage daemon port */
  TlsPolicy tls_policy; /* enable ssl to sd */
  char JobName[MAX_NAME_LENGTH];
  char stored_addr[MAX_NAME_LENGTH];
  uint32_t JobId = 0;
  PoolMem sd_auth_key(PM_MESSAGE);
  BareosSocket* dir = jcr->dir_bsock;
  std::unique_ptr<BareosSocket> storage_daemon_socket
      = std::make_unique<BareosSocketTCP>();

  Dmsg1(100, "ReplicateCmd: %s", dir->msg);
  sd_auth_key.check_size(dir->message_length);

  if (bsscanf(dir->msg, replicatecmd, &JobId, sizeof(JobName), JobName,
              sizeof(stored_addr), stored_addr, &stored_port, &tls_policy,
              sd_auth_key.c_str())
      != 6) {
    std::string cpy{dir->msg};
    dir->fsend(BADcmd, "replicate", cpy.c_str());
    return false;
  }

  SetStorageAuthKeyAndTlsPolicy(jcr, sd_auth_key.c_str(), tls_policy);

  Dmsg3(110, "Open storage: %s:%d ssl=%u\n", stored_addr, stored_port,
        tls_policy);

  storage_daemon_socket->SetSourceAddress(me->SDsrc_addr);

  if (!jcr->max_bandwidth) {
    if (jcr->sd_impl->director->max_bandwidth_per_job) {
      jcr->max_bandwidth = jcr->sd_impl->director->max_bandwidth_per_job;
    } else if (me->max_bandwidth_per_job) {
      jcr->max_bandwidth = me->max_bandwidth_per_job;
    }
  }

  storage_daemon_socket->SetBwlimit(jcr->max_bandwidth);
  if (me->allow_bw_bursting) { storage_daemon_socket->SetBwlimitBursting(); }

  ReplicateCmdConnectState connect_state(jcr);

  if (!storage_daemon_socket->connect(
          jcr, 10, (int)me->SDConnectTimeout, me->heartbeat_interval,
          T_("Storage daemon"), stored_addr, NULL, stored_port, 1)) {
    Jmsg(jcr, M_FATAL, 0, T_("Failed to connect to Storage daemon: %s:%d\n"),
         stored_addr, stored_port);
    Dmsg2(100, "Failed to connect to Storage daemon: %s:%d\n", stored_addr,
          stored_port);
    connect_state(ReplicateCmdState::kError);
    return false;
  }
  Dmsg0(110, "Connection OK to SD.\n");
  connect_state(ReplicateCmdState::kConnected);

  storage_daemon_socket->SetEnableKtls(me->enable_ktls);

  TlsResource custom = *me;
  custom.password_.value = jcr->sd_auth_key;

  bool cleartext_auth{false};

  switch (jcr->sd_tls_policy) {
    case kBnetTlsNone: {
      custom.tls_enable_ = false;
    } break;
    case kBnetTlsAuto: {
      custom.tls_enable_ = true;
      custom.tls_require_ = false;
      cleartext_auth = false;
    } break;
    case kBnetTlsEnabled: {
      custom.tls_enable_ = true;
      custom.tls_require_ = false;
      cleartext_auth = true;
    } break;
    case kBnetTlsRequired: {
      custom.tls_enable_ = true;
      custom.tls_require_ = true;
      cleartext_auth = true;
    } break;
    case kBnetTlsUnknown: {
      connect_state(ReplicateCmdState::kError);
      return false;
    } break;
  }

  if (!BareosConnect<global_resource::Type::Storage,
                     global_resource::Type::Storage>(
          jcr, storage_daemon_socket.get(), JobName, &custom, cleartext_auth)) {
    Jmsg(jcr, M_FATAL, 0, T_("Failed to authenticate Storage daemon.\n"));
    connect_state(ReplicateCmdState::kError);
    return false;
  }

  connect_state(ReplicateCmdState::kAuthenticated);
  Dmsg0(110, "Authenticated with SD.\n");

  jcr->sd_impl->remote_replicate = true;

  jcr->store_bsock = storage_daemon_socket.release();
  return dir->fsend(OK_replicate);
}

// Seek mode of a configured device, creating the device if needed.
static bool GetDeviceSeekMode(JobControlRecord* jcr,
                              DeviceResource* device_resource,
                              SeekMode& mode)
{
  if (!device_resource->dev) {
    device_resource->dev = FactoryCreateDevice(jcr, device_resource);
  }
  if (!device_resource->dev) { return false; }
  mode = device_resource->dev->GetSeekMode();
  return true;
}

/* With just in time reservation the device is chosen when the data arrives.
 * Until then, the seek mode is known if all devices the job may get agree on
 * it. */
static bool GetCandidateSeekMode(JobControlRecord* jcr, SeekMode& mode)
{
  bool found = false;
  auto agrees = [&](DeviceResource* device_resource) {
    SeekMode m;
    if (!GetDeviceSeekMode(jcr, device_resource, m)) { return false; }
    if (!found) {
      mode = m;
      found = true;
    }
    return m == mode;
  };

  for (auto& store : jcr->sd_impl->dirstores) {
    if (!store.append) { continue; }
    for (auto& device_name : store.device_names) {
      AutochangerResource* changer;
      foreach_res (changer, R_AUTOCHANGER) {
        if (!bstrcmp(device_name.c_str(), changer->resource_name_)
            || !changer->device_resources) {
          continue;
        }
        for (auto* device_resource : changer->device_resources) {
          if (!agrees(device_resource)) { return false; }
        }
      }
      DeviceResource* device_resource;
      foreach_res (device_resource, R_DEVICE) {
        if (bstrcmp(device_name.c_str(), device_resource->resource_name_)
            && !agrees(device_resource)) {
          return false;
        }
      }
    }
    if (me->device_reserve_by_mediatype) {
      DeviceResource* device_resource;
      foreach_res (device_resource, R_DEVICE) {
        if (bstrcmp(store.media_type.c_str(), device_resource->media_type)
            && !agrees(device_resource)) {
          return false;
        }
      }
    }
  }
  return found;
}

/**
 * The director offers where a resumed job may continue writing, for tape
 * and for disk devices, as MediaId and position (MediaId 0: append at the
 * end). Keep the one that fits the device of the job and tell the director
 * which kind of device it is ("unknown" if that is not certain yet).
 */
static bool ResumeCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;
  int64_t tape_mediaid, disk_mediaid;
  uint32_t tape_file, tape_block, disk_file, disk_block;

  if (bsscanf(dir->msg, resumecmd, &tape_mediaid, &tape_file, &tape_block,
              &disk_mediaid, &disk_file, &disk_block)
      != 6) {
    dir->fsend(BADcmd, "resume", dir->msg);
    return false;
  }

  const char* seek_mode = "unknown";
  SeekMode mode;
  DeviceControlRecord* dcr = jcr->sd_impl->dcr;
  bool known = dcr && dcr->dev;
  if (known) {
    mode = dcr->dev->GetSeekMode();
  } else {
    known = GetCandidateSeekMode(jcr, mode);
  }
  if (known) {
    jcr->sd_impl->resume_seek_mode = mode;
    switch (mode) {
      case SeekMode::FILE_BLOCK:
        seek_mode = "tape";
        jcr->sd_impl->resume_media_id = tape_mediaid;
        jcr->sd_impl->resume_file = tape_file;
        jcr->sd_impl->resume_block = tape_block;
        break;
      case SeekMode::BYTES:
        seek_mode = "disk";
        jcr->sd_impl->resume_media_id = disk_mediaid;
        jcr->sd_impl->resume_file = disk_file;
        jcr->sd_impl->resume_block = disk_block;
        break;
      case SeekMode::NOSEEK:
        seek_mode = "none";
        break;
    }
  }
  Dmsg2(100, "resume seek_mode=%s mediaid=%" PRId64 "\n", seek_mode,
        jcr->sd_impl->resume_media_id);

  return dir->fsend(OK_resume, seek_mode);
}

static bool RunCmd(JobControlRecord* jcr)
{
  Dmsg1(200, "Run_cmd: %s\n", jcr->dir_bsock->msg);

  // If we do not need the FD, we are doing a migrate, copy, or virtual
  // backup.
  if (jcr->NoClientUsed()) {
    return DoMacRun(jcr);
  } else {
    return DoJobRun(jcr);
  }
}

static bool PassiveCmd(JobControlRecord* jcr)
{
  int filed_port;       /* file daemon port */
  TlsPolicy tls_policy; /* enable ssl to fd */
  char filed_addr[MAX_NAME_LENGTH];
  BareosSocket* dir = jcr->dir_bsock;
  BareosSocket* fd{nullptr}; /* file daemon bsock */
  std::string cpy{dir->msg};

  Dmsg1(100, "PassiveClientCmd: %s", cpy.c_str());
  if (bsscanf(cpy.c_str(), passiveclientcmd, sizeof(filed_addr), filed_addr,
              &filed_port, &tls_policy)
      != 3) {
    PmStrcpy(jcr->errmsg, cpy.c_str());
    Jmsg(jcr, M_FATAL, 0, T_("Bad passiveclientcmd command: %s"), jcr->errmsg);
    goto bail_out;
  }

  Dmsg3(110, "PassiveClientCmd: %s:%d ssl=%u\n", filed_addr, filed_port,
        tls_policy);

  jcr->passive_client = true;

  fd = new BareosSocketTCP;
  fd->SetSourceAddress(me->SDsrc_addr);

  // Open command communications with passive filedaemon
  if (!fd->connect(jcr, 10, (int)me->FDConnectTimeout, me->heartbeat_interval,
                   T_("File Daemon"), filed_addr, NULL, filed_port, 1)) {
    Jmsg(jcr, M_FATAL, 0, T_("Failed to connect to File daemon: %s:%d\n"),
         filed_addr, filed_port);
    Dmsg2(100, "Failed to connect to File daemon: %s:%d\n", filed_addr,
          filed_port);
    goto bail_out;
  }

  Dmsg0(110, "Connection OK to FD.\n");

  fd->SetEnableKtls(me->enable_ktls);

  {
    TlsResource custom = *me;
    custom.password_.value = jcr->sd_auth_key;

    bool cleartext_authentication = false;

    switch (tls_policy) {
      case kBnetTlsNone: {
        custom.tls_enable_ = false;
      } break;
      case kBnetTlsAuto: {
        custom.tls_enable_ = true;
        custom.tls_require_ = false;
      } break;
      case kBnetTlsEnabled: {
        custom.tls_enable_ = true;
        custom.tls_require_ = false;
        cleartext_authentication = true;
      } break;
      case kBnetTlsRequired: {
        custom.tls_enable_ = true;
        custom.tls_require_ = true;
        cleartext_authentication = true;
      } break;
      case kBnetTlsUnknown: {
        goto bail_out;
      } break;
    }

    if (!BareosConnect<global_resource::Type::Storage,
                       global_resource::Type::Client>(
            jcr, fd, jcr->Job, &custom, cleartext_authentication)) {
      Jmsg(jcr, M_FATAL, 0, T_("Failed to authenticate File daemon.\n"));
      jcr->file_bsock = NULL;
      goto bail_out;
    }

    jcr->file_bsock = fd;
    Dmsg0(110, "Authenticated with FD.\n");
    *jcr->sd_impl->client_available.lock() = true;

    // Update the initial Job Statistics.
    utime_t now = (utime_t)time(NULL);
    UpdateJobStatistics(jcr, now);
  }

  // Send OK to Director
  return dir->fsend(OKpassive);

bail_out:
  dir->fsend(BADcmd, "passive client", cpy.c_str());
  if (fd) { delete fd; }
  return false;
}

static bool PluginoptionsCmd(JobControlRecord* jcr)
{
  BareosSocket* dir = jcr->dir_bsock;
  char plugin_options[2048];
  std::string cpy{dir->msg};

  Dmsg1(100, "PluginOptionsCmd: %s", cpy.c_str());
  if (bsscanf(cpy.c_str(), pluginoptionscmd, sizeof(plugin_options),
              plugin_options)
      != 1) {
    PmStrcpy(jcr->errmsg, cpy.c_str());
    Jmsg(jcr, M_FATAL, 0, T_("Bad pluginoptionscmd command: %s"), jcr->errmsg);
    goto bail_out;
  }

  UnbashSpaces(plugin_options);
  if (!jcr->sd_impl->plugin_options) {
    jcr->sd_impl->plugin_options = new alist<const char*>(10, owned_by_alist);
  }
  jcr->sd_impl->plugin_options->append(strdup(plugin_options));

  // Send OK to Director
  return dir->fsend(OKpluginoptions);

bail_out:
  dir->fsend(BADcmd, "plugin options", cpy.c_str());
  return false;
}

} /* namespace storagedaemon */
