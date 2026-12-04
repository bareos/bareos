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
#ifndef BAREOS_WEBUI_PROXY_PAM_CREDENTIALS_H_
#define BAREOS_WEBUI_PROXY_PAM_CREDENTIALS_H_

#include "lib/ascii_control_characters.h"
#include <stdexcept>
#include <string>
#include <utility>

class PamCredentials {
 public:
  PamCredentials(std::string username, std::string password)
      : username_(std::move(username)), password_(std::move(password))
  {
    // The Director splits fields on record separators and reads C strings.
    // Empty values cause it to select interactive PAM instead.
    const auto valid = [](const std::string& value) {
      return !value.empty() && value.find('\0') == std::string::npos
             && value.find(AsciiControlCharacters::RecordSeparator())
                    == std::string::npos;
    };
    if (!valid(username_) || !valid(password_)) {
      throw std::invalid_argument(
          "PAM username and password must be nonempty and contain no NUL or "
          "record separator");
    }
  }

  // Copy on move so the source remains valid.
  PamCredentials(const PamCredentials&) = default;
  PamCredentials& operator=(const PamCredentials&) = default;

  const std::string& username() const { return username_; }
  const std::string& password() const { return password_; }

 private:
  std::string username_;
  std::string password_;
};

#endif  // BAREOS_WEBUI_PROXY_PAM_CREDENTIALS_H_
