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
#ifndef BAREOS_LIB_RAII_FD_H_
#define BAREOS_LIB_RAII_FD_H_

#include <utility>

#if defined(_WIN32)
#  include <io.h>
#else
#  include <unistd.h>
#endif

class raii_fd {
 public:
  raii_fd() = default;
  explicit raii_fd(int fd) noexcept : fd_{fd} {}
  raii_fd(const raii_fd&) = delete;
  raii_fd& operator=(const raii_fd&) = delete;
  raii_fd(raii_fd&& other) noexcept : fd_{std::exchange(other.fd_, -1)} {}
  raii_fd& operator=(raii_fd&& other) noexcept
  {
    std::swap(fd_, other.fd_);
    return *this;
  }

  int fileno() const noexcept { return fd_; }
  int release() noexcept { return std::exchange(fd_, -1); }
  explicit operator bool() const noexcept { return fd_ >= 0; }

  ~raii_fd()
  {
    if (fd_ >= 0) {
#if defined(_WIN32)
      _close(fd_);
#else
      close(fd_);
#endif
    }
  }

 private:
  int fd_{-1};
};

#endif  // BAREOS_LIB_RAII_FD_H_
