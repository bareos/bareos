/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2018-2026 Bareos GmbH & Co. KG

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

#ifndef BAREOS_STORED_WAIT_H_
#define BAREOS_STORED_WAIT_H_

#include <chrono>

#include "stored/device_wait_policy.h"

namespace storagedaemon {

//  return values for WaitForSysop()
enum
{
  W_ERROR = 1,
  W_TIMEOUT,
  W_POLL,
  W_MOUNT,
  W_WAKE
};

int WaitForSysop(DeviceControlRecord* dcr);

/* Wait for a device-release notification or timeout, at most max_wait.
 *
 * Returns true if the caller should look for a device again. A wake-up allows
 * one rescan even if it consumes the remaining wait budget. Returns false
 * when a timed-out wait exhausts the total budget. */
bool WaitForDevice(JobControlRecord* jcr,
                   int& retries,
                   std::chrono::seconds max_wait = kDefaultDeviceWait);
void ReleaseDeviceCond();

} /* namespace storagedaemon */

#endif  // BAREOS_STORED_WAIT_H_
