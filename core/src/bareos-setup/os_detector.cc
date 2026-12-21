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
#include "os_detector.h"

#include "executable_path.h"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <sys/utsname.h>
#include <unistd.h>

const char* PackageManagerName(PackageManager package_manager)
{
  switch (package_manager) {
    case PackageManager::Unknown:
      return "unknown";
    case PackageManager::Apt:
      return "apt";
    case PackageManager::Dnf:
      return "dnf";
    case PackageManager::Yum:
      return "yum";
    case PackageManager::Zypper:
      return "zypper";
  }
  return "unknown";
}

static std::string_view Trim(std::string_view value)
{
  const auto is_space = [](unsigned char ch) { return std::isspace(ch) != 0; };
  while (!value.empty() && is_space(value.front())) value.remove_prefix(1);
  while (!value.empty() && is_space(value.back())) value.remove_suffix(1);
  return value;
}

/** Remove os-release quotes and interpret backslash escapes. */
static std::string Unquote(std::string_view value)
{
  value = Trim(value);
  char quote = '\0';
  if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'')
      && value.back() == value.front()) {
    quote = value.front();
    value.remove_prefix(1);
    value.remove_suffix(1);
  }
  if (quote == '\'') return std::string(value);

  std::string unescaped;
  unescaped.reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '\\' && i + 1 < value.size()) {
      const char next = value[i + 1];
      if (quote != '"' || next == '$' || next == '`' || next == '"'
          || next == '\\') {
        unescaped.push_back(next);
        ++i;
        continue;
      }
    }
    unescaped.push_back(value[i]);
  }
  return unescaped;
}

/** Split a whitespace separated os-release value list into its entries. */
static std::vector<std::string> SplitWords(std::string_view value)
{
  std::vector<std::string> words;
  size_t offset = 0;
  while (offset < value.size()) {
    while (offset < value.size()
           && std::isspace(static_cast<unsigned char>(value[offset])) != 0) {
      ++offset;
    }
    const size_t word_begin = offset;
    while (offset < value.size()
           && std::isspace(static_cast<unsigned char>(value[offset])) == 0) {
      ++offset;
    }
    if (word_begin != offset) {
      words.emplace_back(value.substr(word_begin, offset - word_begin));
    }
  }
  return words;
}

namespace {

enum class PackageManagerFamily
{
  Unknown,
  Apt,
  Rpm,
  Suse
};

PackageManagerFamily GetPackageManagerFamily(std::string_view distro)
{
  if (distro == "debian" || distro == "ubuntu") {
    return PackageManagerFamily::Apt;
  }
  if (distro == "fedora" || distro == "rhel" || distro == "centos"
      || distro == "almalinux" || distro == "rocky" || distro == "ol"
      || distro == "oracle" || distro == "openela" || distro == "amzn") {
    return PackageManagerFamily::Rpm;
  }
  if (distro == "sles" || distro == "sled" || distro == "suse"
      || distro == "opensuse" || distro == "opensuse-leap"
      || distro == "opensuse-tumbleweed" || distro == "opensuse-microos") {
    return PackageManagerFamily::Suse;
  }
  return PackageManagerFamily::Unknown;
}

}  // namespace

PackageManagerDetection DetectPackageManager(const OsInfo& os)
{
  auto family = GetPackageManagerFamily(os.distro);
  if (family == PackageManagerFamily::Unknown) {
    for (const auto& distro : os.id_like) {
      family = GetPackageManagerFamily(distro);
      if (family != PackageManagerFamily::Unknown) break;
    }
  }

  switch (family) {
    case PackageManagerFamily::Apt:
      return {FindExecutableInPath("apt-get") ? PackageManager::Apt
                                              : PackageManager::Unknown};
    case PackageManagerFamily::Rpm:
      if (FindExecutableInPath("dnf")) return {PackageManager::Dnf};
      if (FindExecutableInPath("yum")) return {PackageManager::Yum};
      return {};
    case PackageManagerFamily::Suse:
      return {FindExecutableInPath("zypper") ? PackageManager::Zypper
                                             : PackageManager::Unknown};
    case PackageManagerFamily::Unknown: {
      const bool apt = FindExecutableInPath("apt-get").has_value();
      const bool dnf = FindExecutableInPath("dnf").has_value();
      const bool yum = FindExecutableInPath("yum").has_value();
      const bool zypper = FindExecutableInPath("zypper").has_value();
      const int families = static_cast<int>(apt) + static_cast<int>(dnf || yum)
                           + static_cast<int>(zypper);
      if (families > 1) return {PackageManager::Unknown, true};
      if (apt) return {PackageManager::Apt};
      if (dnf) return {PackageManager::Dnf};
      if (yum) return {PackageManager::Yum};
      if (zypper) return {PackageManager::Zypper};
      return {};
    }
  }
  return {};
}

const char* PackageManagerDetectionError(const OsInfo& os)
{
  if (os.package_manager_ambiguous) {
    return "Multiple package manager families were found in PATH. Fix "
           "/etc/os-release or make only the intended family available "
           "on PATH.";
  }
  return "No supported package manager (apt-get, dnf, yum or zypper) "
         "could be determined for this system.";
}

OsInfo ParseOsRelease(const std::string& content)
{
  OsInfo info;
  std::istringstream stream(content);
  std::string line;
  while (std::getline(stream, line)) {
    const std::string_view trimmed_line = Trim(line);
    // os-release comment lines begin with '#'; blank lines have no '='.
    if (trimmed_line.empty() || trimmed_line.front() == '#') continue;
    const auto eq = trimmed_line.find('=');
    if (eq == std::string::npos) continue;
    auto key = Unquote(trimmed_line.substr(0, eq));
    auto val = Unquote(trimmed_line.substr(eq + 1));
    if (key == "ID")
      info.distro = val;
    else if (key == "ID_LIKE")
      info.id_like = SplitWords(val);
    else if (key == "VERSION_ID")
      info.version = val;
    else if (key == "VERSION_CODENAME")
      info.codename = val;
    else if (key == "PRETTY_NAME")
      info.pretty_name = val;
  }
  return info;
}

#ifndef BAREOS_SETUP_TEST_CLI
OsInfo DetectOs()
{
  OsInfo info;

  // A missing or unreadable os-release leaves the distribution fields empty
  // instead of failing.  The wizard then offers a manual repository choice.
  std::ifstream f("/etc/os-release");
  if (f) {
    std::ostringstream content;
    content << f.rdbuf();
    info = ParseOsRelease(content.str());
  }

  // Architecture via uname
  struct utsname uts {};
  if (uname(&uts) == 0) info.arch = uts.machine;

  const auto detection = DetectPackageManager(info);
  info.pkg_mgr = detection.manager;
  info.package_manager_ambiguous = detection.ambiguous;

  return info;
}
#endif
