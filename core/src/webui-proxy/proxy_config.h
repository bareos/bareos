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
#ifndef BAREOS_WEBUI_PROXY_PROXY_CONFIG_H_
#define BAREOS_WEBUI_PROXY_PROXY_CONFIG_H_

#include "proxy_log.h"

#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

class ProxyConfigError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

class ProxyConfigFileError : public ProxyConfigError {
 public:
  using ProxyConfigError::ProxyConfigError;
};

class ProxyConfigParseError : public ProxyConfigError {
 public:
  using ProxyConfigError::ProxyConfigError;
};

class ProxyConfigQuotedValueError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigInvalidCharacterError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigInvalidBooleanError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigInvalidIntegerError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigDuplicateSectionError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigUnknownSectionError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigUnknownKeyError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigMissingDirectorSectionError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

class ProxyConfigMissingListenSectionError : public ProxyConfigParseError {
 public:
  using ProxyConfigParseError::ProxyConfigParseError;
};

struct PamConsoleConfig {
  std::string name;
  std::string password;
};

struct DirectorTargetConfig {
  std::string address{"localhost"};
  int port{9101};
  std::string name;
  bool tls_psk_disable{false};
  std::optional<PamConsoleConfig> pam_console{std::nullopt};
};

struct ProxyConfig {
  std::string bind_address{"localhost"};
  int port{9104};
  // Session idle timeout in minutes (default 30)
  int session_idle_timeout_minutes{30};
  // Session absolute lifetime in hours (default 8)
  int session_absolute_lifetime_hours{8};
  // Maximum number of concurrent unauthenticated connections (default 100)
  int max_unauthenticated_connections{100};
  // Minimum log level (default Info); overridden by --log-level CLI flag
  ProxyLogLevel log_level{ProxyLogLevel::Info};
  // [webui]: hide the unsupported build notices and subscription offerings
  bool hide_subscription_notices{false};
  // Keys are client-visible selectors; target.name is the Bareos director name.
  std::map<std::string, DirectorTargetConfig> configured_directors;
};

ProxyConfig LoadProxyConfigFile(const std::string& path);
ProxyConfig LoadProxyConfigFromString(const std::string& ini);
ProxyConfig LoadBuiltInDefaultProxyConfig();

#endif  // BAREOS_WEBUI_PROXY_PROXY_CONFIG_H_
