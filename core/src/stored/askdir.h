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
#ifndef BAREOS_STORED_ASKDIR_H_
#define BAREOS_STORED_ASKDIR_H_

#include "lib/jcr.h"

namespace storagedaemon {
// deletes all null jobmedia records from the current job (jcr->job)
// a null jobmedia record is a record with firstindex = 0 and lastindex = 0
bool DeleteNullJobmediaRecords(JobControlRecord* jcr);

/* Volumes with data whose JobMedia record did not reach the catalog. A
 * resumed job does not cut such a volume off if that data is of another
 * session, as the catalog cannot tell where it is. Kept until the storage
 * daemon ends. */
void NoteUnpublishedWrites(int64_t media_id,
                           uint32_t session_id,
                           uint32_t session_time);
bool OtherSessionHasUnpublishedWrites(int64_t media_id,
                                      uint32_t session_id,
                                      uint32_t session_time);
}  // namespace storagedaemon

#endif  // BAREOS_STORED_ASKDIR_H_
