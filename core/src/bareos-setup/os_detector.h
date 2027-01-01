/*
   BAREOS® - Backup Archiving REcovery Open Sourced

   Copyright (C) 2024-2026 Bareos GmbH & Co. KG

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
 * OS detection: reads /etc/os-release and probes the package manager.
 */
#ifndef BAREOS_BAREOS_SETUP_OS_DETECTOR_H_
#define BAREOS_BAREOS_SETUP_OS_DETECTOR_H_

#include <string>
#include <vector>

enum class PackageManager
{
  Unknown,
  Apt,
  Dnf,
  Yum,
  Zypper
};

struct PackageManagerDetection {
  PackageManager manager{PackageManager::Unknown};
  bool ambiguous{false};
};

const char* PackageManagerName(PackageManager package_manager);

struct OsInfo {
  std::string distro;       // ID from os-release, e.g. "ubuntu"
  std::string version;      // VERSION_ID, e.g. "24.04"
  std::string codename;     // VERSION_CODENAME, e.g. "noble"
  std::string pretty_name;  // PRETTY_NAME
  std::string arch;         // uname machine, e.g. "x86_64"
  PackageManager pkg_mgr{PackageManager::Unknown};

  // ID_LIKE from os-release, split on whitespace, e.g. {"rhel", "centos"}.
  // Derivatives use this to declare the family they are compatible with.
  std::vector<std::string> id_like;
  bool package_manager_ambiguous{false};
};

/**
 * Parse the contents of an os-release file.
 *
 * Only fills the os-release derived fields; the architecture and the package
 * manager are probed separately by DetectOs().
 */
OsInfo ParseOsRelease(const std::string& content);

/**
 * Select the package manager expected by the distribution, or the only
 * available family when the distribution is unknown.
 */
PackageManagerDetection DetectPackageManager(const OsInfo& os);

/** Describe why package-manager detection could not select a manager. */
const char* PackageManagerDetectionError(const OsInfo& os);

/**
 * Detect the host OS.
 *
 * A missing or unreadable /etc/os-release is not an error: the returned
 * OsInfo simply has an empty distro.  The setup wizard needs to keep working
 * on such systems so that it can offer a manual repository selection.
 */
OsInfo DetectOs();

#endif  // BAREOS_BAREOS_SETUP_OS_DETECTOR_H_
