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
#include "executable_path.h"

#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

std::optional<std::string> FindExecutableInPath(std::string_view name)
{
  const char* path_env = std::getenv("PATH");
  if (path_env == nullptr) return std::nullopt;

  std::string_view path(path_env);
  while (!path.empty()) {
    const size_t separator = path.find(':');
    const auto directory = path.substr(0, separator);
    if (!directory.empty()) {
      const std::string candidate
          = std::string(directory) + "/" + std::string(name);
      struct stat status{};
      if (stat(candidate.c_str(), &status) == 0 && S_ISREG(status.st_mode)
          && access(candidate.c_str(), X_OK) == 0)
        return candidate;
    }
    if (separator == std::string_view::npos) break;
    path.remove_prefix(separator + 1);
  }
  return std::nullopt;
}
