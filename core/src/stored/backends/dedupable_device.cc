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
   General Public License for more details.

   You should have received a copy of the GNU Affero General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/

#include "include/bareos.h"
#include "stored/stored.h"
#include "stored/stored_globals.h"
#include "stored/sd_backends.h"
#include "stored/device_control_record.h"
#include "lib/berrno.h"
#include "lib/util.h"
#include "lib/edit.h"
#include "lib/network_order.h"
#include "dedupable_device.h"
#include "dedupable/device_options.h"
#include "dedupable/util.h"
#include "lib/bsys.h"

#include <unistd.h>
#include <utility>
#include <stdexcept>
#include <cstring>
#include <filesystem>

namespace storagedaemon {

namespace {
constexpr std::uint64_t block_number(std::uint32_t rfile, std::uint32_t rblock)
{
  std::uint64_t block_num = static_cast<std::uint64_t>(rfile) << 32 | rblock;
  return block_num;
}

constexpr std::pair<std::uint32_t, std::uint32_t> file_block(
    std::uint64_t blocknumber)
{
  std::uint32_t file = (blocknumber >> 32);
  std::uint32_t block = blocknumber;

  return {file, block};
}

constexpr bool check_open_mode(DeviceMode open_mode)
{
  switch (open_mode) {
    case DeviceMode::CREATE_READ_WRITE:
    case DeviceMode::OPEN_READ_WRITE:
    case DeviceMode::OPEN_READ_ONLY:
      return true;
      // write only is not possible
    case DeviceMode::OPEN_WRITE_ONLY:
    default:
      return false;
  }
}
};  // namespace

// Mount the device. Timeout is ignored.
bool dedup_device::MountBackend(DeviceControlRecord*, int)
{
  bool was_mounted = std::exchange(mounted, true);
  return !was_mounted;
}

std::shared_ptr<dedup::volume> dedup_device::OpenVolume()
{
  std::lock_guard lock{openvol_mutex};
  return openvol;
}

void dedup_device::SetOpenVolume(std::shared_ptr<dedup::volume> volume)
{
  std::shared_ptr<dedup::volume> previous;
  {
    std::lock_guard lock{openvol_mutex};
    previous = std::exchange(openvol, std::move(volume));
  }
  /* The previous volume is released here, outside of the lock, because
   * destroying it flushes and unmaps its files. */
}

void dedup_device::ClearOpenVolumeIf(
    const std::shared_ptr<dedup::volume>& expected_volume)
{
  std::shared_ptr<dedup::volume> previous;
  {
    std::lock_guard lock{openvol_mutex};
    if (openvol == expected_volume) {
      previous = std::exchange(openvol, nullptr);
    }
  }
}

// Unmount the device. Timeout is ignored.
bool dedup_device::UnmountBackend(DeviceControlRecord*, int)
{
  bool was_mounted = std::exchange(mounted, false);
  return was_mounted;
}

bool dedup_device::ScanForVolumeImpl(DeviceControlRecord* dcr)
{
  (void)dcr;
  return false;
}

int dedup_device::d_open(const char* path, int, int mode)
{
  if (auto current_volume = OpenVolume()) {
    Emsg0(M_ERROR, 0, T_("Volume %s is opened already on this device.\n"),
          current_volume->path());
    return -1;
  }

  if (!check_open_mode(open_mode)) {
    Emsg0(M_ABORT, 0, T_("Illegal mode given to open dev. (mode = %d)\n"),
          (int)open_mode);
    return -1;
  }

  bool read_only = open_mode == DeviceMode::OPEN_READ_ONLY;


  try {
    auto parsed = dedup::device_option_parser::parse(dev_options ?: "");

    for (auto& warning : parsed.warnings) {
      Emsg0(M_WARNING, 0, "Dedup device option warning: %s\n", warning.c_str());
    }

    if (!read_only) {
      // try creating a new one but ignore any errors
      // NOTE: this looks weird, but bareos first tries to open
      //       new volumes with OPEN_READ_ONLY twice before trying
      //       to open them with CREATE_READ_WRITE.  As such
      //       not doing this will lead to bareos outputting two error
      //       messages every time a job tries to write to a new volume!
      //       Also sometimes bareos calls this with CREATE_READ_WRITE
      //       even though it knows that it already exists.
      //       E.g. when relabeling because of a truncate command.
      try {
        dedup::volume::create_new(mode, path, parsed.options.blocksize);
      } catch (const std::exception& ex) {
        Dmsg3(200,
              "Could not create new volume %s while opening as %s. "
              "ERR=%s\n",
              path,
              open_mode == (DeviceMode::CREATE_READ_WRITE) ? "CREATE_READ_WRITE"
                                                           : "OPEN_READ_WRITE",
              ex.what());
      }
    }

    auto opened_volume = std::make_shared<dedup::volume>(
        (read_only) ? dedup::volume::open_type::ReadOnly
                    : dedup::volume::open_type::ReadWrite,
        path);
    SetOpenVolume(opened_volume);

    return opened_volume->fileno();
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0, T_("Could not open volume. ERR=%s\n"), ex.what());
    return -1;
  }
}

ssize_t dedup_device::d_write(int dird, const void* data, size_t size)
{
  auto current_volume = OpenVolume();
  using block_header = dedup::block_header;
  using record_header = dedup::record_header;
  using chunked_reader = dedup::chunked_reader;

  struct raii_save_state {
    dedup::volume* vol;
    dedup::save_state save;

    raii_save_state(dedup::volume& opened_volume, block_header header)
        : vol{&opened_volume}, save{opened_volume.BeginBlock(header)}
    {
    }

    void commit()
    {
      // CommitBlock only moves save if it succeeded.  Otherwise (so on error)
      // we can still call abort with it.
      vol->CommitBlock(std::move(save));
      vol = nullptr;
    }

    ~raii_save_state()
    {
      if (vol) {
        vol->AbortBlock(std::move(save));
        vol = nullptr;
      }
    }
  };

  if (!current_volume) {
    Emsg0(M_ERROR, 0,
          T_("Trying to write dedup device with no loaded volume.\n"));
    return -1;
  }

  if (current_volume->fileno() != dird) {
    Emsg0(M_ERROR, 0,
          T_("Trying to write dedup volume that is not open "
             "(open = %d, trying to write = %d).\n"),
          current_volume->fileno(), dird);
    return -1;
  }

  if (current_block() == 0) {
    /* Bareos tries to always just append to a drive.  There is a special case
     * though:  If the label is supposed to be rewritten, then bareos
     * writes the new label to the first block (i.e. current_block = 0).
     * Bareos only does so when the contents of the volume are not of interest
     * anymore.
     * As the dedup device only knows how to append data, we simply clear the
     * volume when we detect a write to the first block, as the rest of the
     * data is not necessary anymore
     * Bareos only does so when the contents of the volume are not of interest
     * anymore.
     * As the dedup device only knows how to append data, we simply clear the
     * volume when we detect a write to the first block, as the rest of the
     * data is not necessary anymore. */

    if (!ResetOpenVolume()) { return -1; }

    SetEot();
  }

  std::size_t datawritten = 0;
  try {
    chunked_reader stream{data, size};

    while (!stream.finished()) {
      block_header block;
      if (!stream.read(&block, sizeof(block))) {
        throw std::runtime_error("Could not read block header from stream.");
      }

      auto blocksize = sizeof(block);

      // when save goes out of scope without being committed, it will get
      // aborted
      auto save = raii_save_state(*current_volume, block);

      if (auto* block_data = stream.get(block.size()); !block_data) {
        throw std::runtime_error("Could not read block data from stream.");
      } else {
        chunked_reader records{block_data, block.size()};

        while (!records.finished()) {
          record_header record;
          if (!records.read(&record, sizeof(record))) {
            throw std::runtime_error(
                "Could not read record header from stream.");
          }

          blocksize += sizeof(record);

          // record might be split, so only take as much as we can
          auto rsize = std::min(record.size(), records.leftover());
          if (rsize != record.size()) {
            Dmsg2(500,
                  "Found split record. Record size = %zu, but only %zu bytes "
                  "available.\n",
                  record.size(), rsize);
          }
          if (auto* record_data = records.get(rsize); !record_data) {
            throw std::runtime_error("Could not read record data from stream.");
          } else {
            current_volume->PushRecord(record, record_data, rsize);
            blocksize += rsize;
          }
        }
      }

      save.commit();
      datawritten += blocksize;
    }

    return datawritten;
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0,
          T_("Encountered error while trying to write to volume %s. ERR=%s\n"),
          current_volume->path(), ex.what());
    return datawritten;
  }
}

ssize_t dedup_device::d_read(int dird, void* data, size_t size)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    Emsg0(M_ERROR, 0, T_("Trying to write dedup volume when none are open.\n"));
    return -1;
  }

  if (current_volume->fileno() != dird) {
    Emsg0(M_ERROR, 0,
          T_("Trying to write dedup volume that is not open "
             "(open = %d, trying to write = %d).\n"),
          current_volume->fileno(), dird);
    return -1;
  }

  try {
    auto ret = current_volume->ReadBlock(current_block(), data, size);

    if (current_block() + 1 == current_volume->blockcount()) {
      SetEot();
    } else {
      ClearEot();
    }

    return ret;
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0,
          T_("Encountered error while trying to read from volume %s. ERR=%s\n"),
          current_volume->path(), ex.what());
    return -1;
  }
}

int dedup_device::d_close(int dird)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    Emsg0(M_ERROR, 0, T_("Trying to close dedup volume when none are open.\n"));
    return -1;
  }

  if (current_volume->fileno() != dird) {
    Emsg0(M_ERROR, 0,
          T_("Trying to close dedup volume that is not open "
             "(open = %d, trying to close = %d).\n"),
          current_volume->fileno(), dird);
    return -1;
  }

  std::string volname = current_volume->path();
  try {
    /* Readers that already fetched the volume keep it alive until they are
     * done; the volume is only destroyed after the last user lets go. */
    ClearOpenVolumeIf(current_volume);
    return 0;
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0, T_("Could not close dedup device %s. ERR=%s\n"),
          volname.c_str(), ex.what());
    return -1;
  }
}

int dedup_device::d_ioctl(int, ioctl_req_t, char*) { return -1; }

boffset_t dedup_device::d_lseek(DeviceControlRecord*, boffset_t, int)
{
  return -1;
}

bool dedup_device::d_truncate(DeviceControlRecord* dcr)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    Emsg0(M_ERROR, 0,
          T_("Trying to truncate dedup volume when none are open.\n"));
    return false;
  }

  std::string path = current_volume->path();
  struct stat s;
  if (stat(path.c_str(), &s) < 0) {
    Emsg0(M_ERROR, 0, "Could not stat %s.\n", path.c_str());
    return false;
  }

  current_volume.reset();
  SetOpenVolume(nullptr);

  try {
    for (auto entry : std::filesystem::directory_iterator{path}) {
      auto filename = entry.path();
      Pmsg2(000, "Deleting %s\n", filename.c_str());
      if (int res = SecureErase(dcr->jcr, filename.c_str()); res < 0) {
        Emsg0(M_ERROR, 0, T_("Secure erase on file %s returned %d.\n"),
              filename.c_str(), res);
        return false;
      }
    }
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0, T_("Could not delete volume %s. ERR=%s\n"), path.c_str(),
          ex.what());
    return false;
  }

  std::error_code ec;
  if (!std::filesystem::remove(path, ec)) {
    Emsg0(M_ERROR, 0, T_("Could not delete %s. ERR=%s\n"), path.c_str(),
          ec.message().c_str());
    return false;
  }

  try {
    auto parsed = dedup::device_option_parser::parse(dev_options ?: "");

    // directories always have the exectutable bit set.   We do not want
    // to create the volumes files with it set (as there is not reason for
    // them to be executable), so we always remove the executable bit

    dedup::volume::create_new(s.st_mode & ~S_IXUSR, path.c_str(),
                              parsed.options.blocksize);
    auto opened_volume = std::make_shared<dedup::volume>(
        dedup::volume::open_type::ReadWrite, path.c_str());
    SetOpenVolume(opened_volume);
    Device::fd = opened_volume->fileno();
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0, T_("Could not recreate %s. ERR=%s\n"), path.c_str(),
          ex.what());
    return false;
  }

  return true;
}

std::size_t dedup_device::current_block()
{
  return block_number(file, block_num);
}

bool dedup_device::rewind(DeviceControlRecord* dcr)
{
  return Reposition(dcr, 0, 0);
}

bool dedup_device::UpdatePos(DeviceControlRecord*)
{
  // the volume itself is stateless
  // so we have nothing to do
  return true;
}

bool dedup_device::Reposition(DeviceControlRecord* dcr,
                              uint32_t rfile,
                              uint32_t rblock)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    Emsg0(M_ERROR, 0,
          T_("Trying to reposition dedup volume when none are open.\n"));
    return false;
  }
  Dmsg2(10, "file: %u -> %u; block: %u -> %u\n", file, rfile, block_num,
        rblock);
  block_num = rblock;
  file = rfile;


  if (block_number(file, block_num) == current_volume->blockcount()) {
    SetEot();
  } else {
    ClearEot();
  }

  return UpdatePos(dcr);
}

bool dedup_device::eod(DeviceControlRecord* dcr)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    Emsg0(M_ERROR, 0,
          T_("Trying to move to end of dedup volume when none are open.\n"));
    return false;
  }
  auto endblock = current_volume->blockcount();
  auto [rfile, rblock] = file_block(endblock);

  return Reposition(dcr, rfile, rblock);
}

bool dedup_device::d_flush(DeviceControlRecord*)
{
  auto current_volume = OpenVolume();
  if (!current_volume) {
    // this can happen if a device gets released before any volumes were
    // loaded, or after the volume was already released.

    Dmsg0(100, T_("Trying to flush dedup volume when none are open.\n"));
    return true;
  }

  try {
    current_volume->flush();
    return true;
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0, T_("Could not flush volume %s. ERR=%s\n"),
          current_volume->path(), ex.what());
    (void)ex;
    return false;
  }
}

bool dedup_device::ResetOpenVolume()
{
  auto current_volume = OpenVolume();
  ASSERT(!!current_volume);
  // FIXME: support secure erase command
  try {
    current_volume->reset();
    return true;
  } catch (const std::exception& ex) {
    Emsg0(M_ERROR, 0,
          T_("Encountered error while trying to reset volume %s. ERR=%s\n"),
          current_volume->path(), ex.what());
    return false;
  }
}

REGISTER_SD_BACKEND(dedupable, dedup_device);

} /* namespace storagedaemon  */
