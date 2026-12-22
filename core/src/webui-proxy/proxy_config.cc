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
#include "proxy_config.h"

#include "proxy_log.h"
#include "lib/bsys.h"
#include "lib/raii_fd.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

struct stat ConfigMetadata(int fd, const std::string& path)
{
  struct stat metadata{};
  if (fstat(fd, &metadata) != 0) {
    throw ProxyConfigFileError(
        "Proxy config: cannot inspect permissions of '" + path
        + "': " + std::error_code(errno, std::generic_category()).message());
  }
  return metadata;
}

std::ostringstream ConfigPermissionError(const char* type,
                                         const std::string& path,
                                         const struct stat& metadata)
{
  std::ostringstream error;
  error << "Proxy config: unsafe configuration " << type << " '" << path
        << "' (mode " << std::oct << std::setw(4) << std::setfill('0')
        << (metadata.st_mode & 07777) << std::dec << ", uid=" << metadata.st_uid
        << ", gid=" << metadata.st_gid << "): ";
  return error;
}

void CheckConfigDirectory(int fd, const std::string& path)
{
  const auto metadata = ConfigMetadata(fd, path);
  const bool safe_owner = metadata.st_uid == 0 || metadata.st_uid == geteuid();
  const mode_t forbidden = S_IWGRP | S_IWOTH | S_ISUID | S_ISGID | S_ISVTX;
  if (!S_ISDIR(metadata.st_mode) || !safe_owner
      || (metadata.st_mode & forbidden)) {
    auto error = ConfigPermissionError("directory", path, metadata);
    if (!S_ISDIR(metadata.st_mode)) {
      error << "expected a directory";
    } else if (!safe_owner) {
      error << "owner must be root (uid 0) or service uid " << geteuid();
    } else {
      error << "group/other write and special mode bits are forbidden";
    }
    error << "; use mode 0755 or stricter (chmod 0755), root or service uid "
          << geteuid() << " as owner";
    throw ProxyConfigFileError(error.str());
  }
}

void CheckConfigFile(int fd, const std::string& path)
{
  const auto metadata = ConfigMetadata(fd, path);
  const bool safe_owner = metadata.st_uid == 0 || metadata.st_uid == geteuid();
  const bool safe_group
      = !(metadata.st_mode & S_IRWXG) || metadata.st_gid == getegid();
  const mode_t forbidden
      = S_IWGRP | S_IRWXO | S_IXUSR | S_IXGRP | S_ISUID | S_ISGID | S_ISVTX;
  if (!S_ISREG(metadata.st_mode) || !safe_owner || !safe_group
      || (metadata.st_mode & forbidden)) {
    auto error = ConfigPermissionError("file", path, metadata);
    if (!S_ISREG(metadata.st_mode)) {
      error << "expected a regular file";
    } else if (!safe_owner) {
      error << "owner must be root (uid 0) or service uid " << geteuid();
    } else if (!safe_group) {
      error << "group access requires service gid " << getegid();
    } else {
      error << "other-user access, group write, file execute permissions, "
               "and special mode bits are forbidden";
    }
    error << "; use mode 0640 or stricter (chmod 0640), root or service uid "
          << geteuid() << " as owner, and service gid " << getegid()
          << " when group access is enabled";
    throw ProxyConfigFileError(error.str());
  }
}

class ConfigDirectory {
 public:
  explicit ConfigDirectory(const std::filesystem::path& path)
      : directory_(
            open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW))
  {
    if (!directory_) {
      throw ProxyConfigFileError(
          "Proxy config: cannot open configuration directory '" + path.string()
          + "': " + std::error_code(errno, std::generic_category()).message()
          + "; check service directory read/search permissions; the immediate "
            "directory must not be a symbolic link");
    }
    CheckConfigDirectory(directory_.fileno(), path.string());
  }

  raii_fd OpenFile(const std::filesystem::path& path) const
  {
    raii_fd input{openat(directory_.fileno(), path.filename().c_str(),
                         O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    if (!input) {
      throw ProxyConfigFileError(
          "Proxy config: cannot load '" + path.string() + "': "
          + std::error_code(errno, std::generic_category()).message()
          + "; check service file read permissions; symbolic links are not allowed");
    }
    CheckConfigFile(input.fileno(), path.string());
    return input;
  }

 private:
  raii_fd directory_;
};

std::string Trim(std::string value)
{
  auto is_space = [](unsigned char ch) { return std::isspace(ch) != 0; };
  value.erase(value.begin(),
              std::find_if_not(value.begin(), value.end(), is_space));
  value.erase(std::find_if_not(value.rbegin(), value.rend(), is_space).base(),
              value.end());
  return value;
}

std::string_view StripComment(std::string_view line)
{
  bool quoted = false;
  for (size_t i = 0; i < line.size(); ++i) {
    // Escape sequences are only supported inside quoted values.
    if (quoted && line[i] == '\\') {
      ++i;
      continue;
    }
    if (line[i] == '"') {
      quoted = !quoted;
    } else if (!quoted && (line[i] == '#' || line[i] == ';')) {
      return line.substr(0, i);
    }
  }
  return line;
}

std::string FormatConfigError(size_t line_number, const std::string& message)
{
  return "Proxy config line " + std::to_string(line_number) + ": " + message;
}

std::string FormatUnknownKeyError(std::string_view section,
                                  const std::string& key,
                                  size_t line_number)
{
  return FormatConfigError(
      line_number,
      "unknown key in [" + std::string(section) + "]: '" + key + "'");
}

std::string ParseValue(std::string value, size_t line_number)
{
  value = Trim(std::move(value));
  if (value.empty() || value.front() != '"') {
    if (value.find('"') != std::string::npos) {
      throw ProxyConfigQuotedValueError(FormatConfigError(
          line_number, "unquoted value must not contain double quotes"));
    }
    return value;
  }

  std::string parsed;
  for (size_t i = 1; i < value.size(); ++i) {
    if (value[i] == '"') {
      const auto rest = Trim(value.substr(i + 1));
      if (!rest.empty() && rest.front() != '#' && rest.front() != ';') {
        throw ProxyConfigQuotedValueError(FormatConfigError(
            line_number, "unexpected text after quoted value"));
      }
      return parsed;
    } else if (value[i] != '\\') {
      parsed.push_back(value[i]);
      continue;
    }
    ++i;
    if (i >= value.size()) {
      throw ProxyConfigQuotedValueError(FormatConfigError(
          line_number, "quoted value ends with an incomplete escape"));
    }
    switch (value[i]) {
      case '"':
      case '\\':
        parsed.push_back(value[i]);
        break;
      default:
        throw ProxyConfigQuotedValueError(FormatConfigError(
            line_number, "quoted value contains an invalid escape"));
    }
  }
  throw ProxyConfigQuotedValueError(
      FormatConfigError(line_number, "quoted value must use matching quotes"));
}

void EnsurePrintableAscii(std::string_view value,
                          std::string_view what,
                          size_t line_number)
{
  const auto is_printable_ascii
      = [](unsigned char ch) { return ch >= 0x20 && ch <= 0x7e; };
  if (std::all_of(value.begin(), value.end(), is_printable_ascii)) { return; }
  throw ProxyConfigInvalidCharacterError(FormatConfigError(
      line_number, std::string(what) + " must contain only printable ASCII"));
}

bool ParseBool(const std::string& value,
               const std::string& key,
               size_t line_number)
{
  if (Bstrcasecmp(value.c_str(), "yes")) { return true; }
  if (Bstrcasecmp(value.c_str(), "no")) { return false; }
  throw ProxyConfigInvalidBooleanError(
      FormatConfigError(line_number, "'" + key + "' must be a boolean"));
}

int ParseInteger(const std::string& value,
                 const std::string& key,
                 size_t line_number)
{
  try {
    size_t pos = 0;
    const int parsed = std::stoi(value, &pos, 10);
    if (pos != value.size()) { throw std::invalid_argument("trailing"); }
    return parsed;
  } catch (const std::exception&) {
    throw ProxyConfigInvalidIntegerError(
        FormatConfigError(line_number, "'" + key + "' must be an integer"));
  }
}

void ApplyProxySetting(ProxyConfig& cfg,
                       const std::string& key,
                       const std::string& value,
                       size_t line_number)
{
  if (key == "address") {
    cfg.bind_address = value;
  } else if (key == "port") {
    cfg.port = ParseInteger(value, key, line_number);
  } else if (key == "session_idle_timeout_minutes") {
    cfg.session_idle_timeout_minutes = ParseInteger(value, key, line_number);
  } else if (key == "session_absolute_lifetime_hours") {
    cfg.session_absolute_lifetime_hours = ParseInteger(value, key, line_number);
  } else if (key == "max_unauthenticated_connections") {
    cfg.max_unauthenticated_connections = ParseInteger(value, key, line_number);
  } else if (key == "log_level") {
    if (!ParseProxyLogLevel(value, cfg.log_level)) {
      throw ProxyConfigParseError("line " + std::to_string(line_number)
                                  + ": invalid log_level value '" + value
                                  + "' (expected: debug, info, warn, error)");
    }
  } else {
    throw ProxyConfigUnknownKeyError(
        FormatUnknownKeyError("listen", key, line_number));
  }
}

void ApplyWebuiSetting(ProxyConfig& cfg,
                       const std::string& key,
                       const std::string& value,
                       size_t line_number)
{
  if (key == "hide_subscription_notices") {
    cfg.hide_subscription_notices = ParseBool(value, key, line_number);
  } else {
    throw ProxyConfigUnknownKeyError(
        FormatUnknownKeyError("webui", key, line_number));
  }
}

void ApplyDirectorSetting(DirectorTargetConfig& cfg,
                          std::string_view section_name,
                          const std::string& key,
                          const std::string& value,
                          size_t line_number)
{
  if (key == "address") {
    cfg.address = value;
  } else if (key == "port") {
    cfg.port = ParseInteger(value, key, line_number);
  } else if (key == "director_name") {
    cfg.name = value;
  } else if (key == "tls_psk_disable") {
    cfg.tls_psk_disable = ParseBool(value, key, line_number);
  } else if (key == "pam_console_name" || key == "pam_console_password") {
    if (!cfg.pam_console) { cfg.pam_console.emplace(); }
    if (key == "pam_console_name") {
      cfg.pam_console->name = value;
    } else {
      cfg.pam_console->password = value;
    }
  } else {
    throw ProxyConfigUnknownKeyError(
        FormatUnknownKeyError(section_name, key, line_number));
  }
}

ProxyConfig ParseProxyConfig(const std::string& ini)
{
  ProxyConfig cfg;
  enum class SectionKind
  {
    kUnknown,
    kListen,
    kWebui,
    kDirector
  };

  std::istringstream input(ini);
  std::string line;
  std::string current_section;
  std::string current_director_selector;
  SectionKind current_section_kind = SectionKind::kUnknown;
  size_t line_number = 0;
  std::map<std::string, size_t> seen_sections;
  std::map<std::string, DirectorTargetConfig> parsed_directors;
  bool seen_listen = false;

  while (std::getline(input, line)) {
    ++line_number;
    line = Trim(std::string(StripComment(line)));
    if (line.empty()) { continue; }

    if (line.front() == '[') {
      if (line.back() != ']' || line.find('"') != std::string::npos) {
        throw ProxyConfigParseError(
            FormatConfigError(line_number, "invalid line"));
      }
      current_section = Trim(line.substr(1, line.size() - 2));
      EnsurePrintableAscii(current_section, "section name", line_number);
      if (current_section.empty()) {
        throw ProxyConfigParseError(
            FormatConfigError(line_number, "section name must not be empty"));
      }
      if (!seen_sections.emplace(current_section, line_number).second) {
        throw ProxyConfigDuplicateSectionError(FormatConfigError(
            line_number, "duplicate section '" + current_section + "'"));
      }

      current_director_selector.clear();
      if (Bstrcasecmp(current_section.c_str(), "listen")) {
        current_section_kind = SectionKind::kListen;
        seen_listen = true;
      } else if (Bstrcasecmp(current_section.c_str(), "webui")) {
        current_section_kind = SectionKind::kWebui;
      } else {
        current_section_kind = SectionKind::kDirector;
        current_director_selector = current_section;
      }
      continue;
    }

    const auto eq_pos = line.find('=');
    if (eq_pos == std::string::npos) {
      throw ProxyConfigParseError(
          FormatConfigError(line_number, "invalid line"));
    }

    const std::string key = Trim(line.substr(0, eq_pos));
    const std::string value = ParseValue(line.substr(eq_pos + 1), line_number);
    EnsurePrintableAscii(key, "key", line_number);
    EnsurePrintableAscii(value, "value", line_number);

    switch (current_section_kind) {
      case SectionKind::kListen:
        ApplyProxySetting(cfg, key, value, line_number);
        continue;
      case SectionKind::kWebui:
        ApplyWebuiSetting(cfg, key, value, line_number);
        continue;
      case SectionKind::kDirector: {
        auto [it, inserted] = parsed_directors.emplace(
            current_director_selector, DirectorTargetConfig{});
        if (inserted) { it->second.name = current_director_selector; }
        ApplyDirectorSetting(it->second, current_section, key, value,
                             line_number);
        continue;
      }
      case SectionKind::kUnknown:
        break;
    }

    throw ProxyConfigUnknownSectionError(FormatConfigError(
        line_number, "unknown section '" + current_section + "'"));
  }

  if (!seen_listen) {
    throw ProxyConfigMissingListenSectionError(
        "Proxy config: a [listen] section is required");
  }

  if (parsed_directors.empty()) {
    throw ProxyConfigMissingDirectorSectionError(
        "Proxy config: at least one director section is required");
  }

  for (const auto& [selector, director] : parsed_directors) {
    if (!director.pam_console) { continue; }
    if (director.pam_console->name.empty()
        || director.pam_console->password.empty()) {
      throw ProxyConfigParseError(
          "Proxy config [" + selector
          + "]: PAM requires nonempty pam_console_name and pam_console_password");
    }
    if (director.tls_psk_disable) {
      throw ProxyConfigParseError("Proxy config [" + selector
                                  + "]: PAM requires TLS-PSK");
    }
  }
  cfg.configured_directors = std::move(parsed_directors);
  return cfg;
}

}  // namespace

ProxyConfig LoadProxyConfigFile(const std::string& path)
{
  const std::filesystem::path config_path(path);
  const auto parent = config_path.has_parent_path()
                          ? config_path.parent_path()
                          : std::filesystem::path(".");
  ConfigDirectory directory{parent};
  raii_fd input = directory.OpenFile(config_path);
  std::string contents;
  char buffer[4096];
  while (true) {
    const auto count = read(input.fileno(), buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR) { continue; }
    if (count < 0) {
      throw ProxyConfigFileError(
          "Proxy config: cannot read '" + path
          + "': " + std::error_code(errno, std::generic_category()).message());
    }
    if (count == 0) { break; }
    contents.append(buffer, static_cast<size_t>(count));
  }
  return ParseProxyConfig(contents);
}

ProxyConfig LoadProxyConfigFromString(const std::string& ini)
{
  return ParseProxyConfig(ini);
}

ProxyConfig LoadBuiltInDefaultProxyConfig()
{
  ProxyConfig cfg;
  DirectorTargetConfig director_cfg;
  director_cfg.name = "bareos-dir";
  cfg.configured_directors.emplace("bareos-dir", std::move(director_cfg));
  return cfg;
}
