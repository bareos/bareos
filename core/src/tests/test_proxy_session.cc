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

#include "../webui-proxy/proxy_auth_session.h"
#include "../webui-proxy/director_connection.h"
#include "../webui-proxy/proxy_session.h"
#include "../webui-proxy/bareos_base64.h"

#include "lib/cram_md5.h"
#include "lib/ascii_control_characters.h"
#include "lib/bnet_protocol_signals.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <jansson.h>
#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/ssl.h>
#include <optional>
#include <string>
#include <string_view>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {

constexpr std::string_view kValidHandshakeRequest
    = "GET /ws HTTP/1.1\r\n"
      "Host: localhost\r\n"
      "Upgrade: websocket\r\n"
      "Connection: Upgrade\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
      "Sec-WebSocket-Version: 13\r\n\r\n";

class SocketPair {
 public:
  SocketPair() { EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds_), 0); }

  ~SocketPair()
  {
    if (fds_[0] >= 0) { close(fds_[0]); }
    if (fds_[1] >= 0) { close(fds_[1]); }
  }

  int local() const { return fds_[0]; }
  int peer() const { return fds_[1]; }

  int ReleaseLocal()
  {
    const int fd = fds_[0];
    fds_[0] = -1;
    return fd;
  }

  int ReleasePeer()
  {
    const int fd = fds_[1];
    fds_[1] = -1;
    return fd;
  }

 private:
  int fds_[2] = {-1, -1};
};

struct TcpListener {
  int fd{-1};
  uint16_t port{0};

  ~TcpListener()
  {
    if (fd >= 0) { close(fd); }
  }
};

void WriteAll(int fd, const void* data, size_t size, SSL* ssl = nullptr)
{
  const auto* ptr = static_cast<const char*>(data);
  size_t remaining = size;
  while (remaining > 0) {
    const auto written = ssl ? SSL_write(ssl, ptr, static_cast<int>(remaining))
                             : ::write(fd, ptr, remaining);
    ASSERT_GT(written, 0);
    ptr += written;
    remaining -= static_cast<size_t>(written);
  }
}

std::string ReadExact(int fd, size_t size, SSL* ssl = nullptr)
{
  std::string result(size, '\0');
  size_t offset = 0;
  while (offset < size) {
    const auto received
        = ssl ? SSL_read(ssl, result.data() + offset,
                         static_cast<int>(size - offset))
              : ::recv(fd, result.data() + offset, size - offset, 0);
    if (received <= 0) {
      ADD_FAILURE() << "recv() failed while reading " << size << " bytes";
      return {};
    }
    offset += static_cast<size_t>(received);
  }
  return result;
}

unsigned int MockPskServerCallback(SSL*,
                                   const char* identity,
                                   unsigned char* psk,
                                   unsigned int max_psk_len)
{
  if (!identity || GetTlsPskIdentityForDirector("PamConsole") != identity) {
    return 0;
  }
  const std::string key = MakeCramMd5Key("console-secret");
  if (key.size() > max_psk_len) { return 0; }
  std::memcpy(psk, key.data(), key.size());
  return static_cast<unsigned int>(key.size());
}

std::string ReadUntilMarker(int fd, std::string_view marker)
{
  std::string result;
  std::array<char, 256> buffer{};
  while (result.find(marker) == std::string::npos) {
    const auto received = ::recv(fd, buffer.data(), buffer.size(), 0);
    if (received <= 0) {
      ADD_FAILURE() << "recv() failed while reading HTTP response";
      return result;
    }
    result.append(buffer.data(), static_cast<size_t>(received));
  }
  return result;
}

std::string ReadUntilClosed(int fd)
{
  std::string result;
  std::array<char, 256> buffer{};
  while (true) {
    const auto received = ::recv(fd, buffer.data(), buffer.size(), 0);
    if (received < 0) {
      ADD_FAILURE() << "recv() failed while reading response";
      return result;
    }
    if (received == 0) { return result; }
    result.append(buffer.data(), static_cast<size_t>(received));
  }
}

std::string BuildMaskedFrame(uint8_t opcode,
                             std::string_view payload,
                             bool fin = true)
{
  std::string frame;
  frame.push_back(static_cast<char>((fin ? 0x80u : 0u) | (opcode & 0x0Fu)));

  constexpr std::array<unsigned char, 4> kMask = {0x01u, 0x02u, 0x03u, 0x04u};
  const size_t len = payload.size();
  if (len <= 125) {
    frame.push_back(static_cast<char>(0x80u | len));
  } else if (len <= 65535) {
    frame.push_back(static_cast<char>(0x80u | 126u));
    frame.push_back(static_cast<char>((len >> 8) & 0xFFu));
    frame.push_back(static_cast<char>(len & 0xFFu));
  } else {
    frame.push_back(static_cast<char>(0x80u | 127u));
    for (int i = 7; i >= 0; --i) {
      frame.push_back(static_cast<char>((len >> (i * 8)) & 0xFFu));
    }
  }

  frame.append(reinterpret_cast<const char*>(kMask.data()), kMask.size());
  for (size_t i = 0; i < payload.size(); ++i) {
    frame.push_back(static_cast<char>(payload[i] ^ kMask[i % kMask.size()]));
  }
  return frame;
}

std::string ReadServerTextFrame(int fd)
{
  const auto header = ReadExact(fd, 2);
  const auto first = static_cast<unsigned char>(header[0]);
  const auto second = static_cast<unsigned char>(header[1]);
  EXPECT_EQ(first & 0x0Fu, 0x01u);
  EXPECT_EQ(second & 0x80u, 0u);

  uint64_t payload_size = second & 0x7Fu;
  if (payload_size == 126u) {
    const auto extended = ReadExact(fd, 2);
    payload_size
        = (static_cast<uint64_t>(static_cast<unsigned char>(extended[0])) << 8)
          | static_cast<unsigned char>(extended[1]);
  } else if (payload_size == 127u) {
    const auto extended = ReadExact(fd, 8);
    payload_size = 0;
    for (const char byte : extended) {
      payload_size = (payload_size << 8) | static_cast<unsigned char>(byte);
    }
  }

  return ReadExact(fd, static_cast<size_t>(payload_size));
}

std::array<uint8_t, 16> HmacMd5Digest(const std::string& key,
                                      const std::string& data)
{
  std::array<uint8_t, 16> out{};
  unsigned int len = 16;
  HMAC(EVP_md5(), key.data(), static_cast<int>(key.size()),
       reinterpret_cast<const uint8_t*>(data.data()), data.size(), out.data(),
       &len);
  return out;
}

TcpListener CreateMockDirectorListener()
{
  TcpListener listener;
  listener.fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listener.fd < 0) {
    throw std::runtime_error("failed to create mock director socket");
  }

  int reuse = 1;
  if (setsockopt(listener.fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse))
      != 0) {
    throw std::runtime_error("failed to configure mock director socket");
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (bind(listener.fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr))
      != 0) {
    throw std::runtime_error("failed to bind mock director socket");
  }

  socklen_t len = sizeof(addr);
  if (getsockname(listener.fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    throw std::runtime_error("failed to query mock director port");
  }
  listener.port = ntohs(addr.sin_port);

  if (listen(listener.fd, 1) != 0) {
    throw std::runtime_error("failed to listen on mock director socket");
  }

  return listener;
}

std::thread StartMockDirectorSession(
    const TcpListener& listener,
    std::string password,
    bool require_pam = false,
    bool json_mode = true,
    bool fail_command = false,
    bool tls_psk = false,
    std::string console_name = "admin",
    std::optional<std::string> rejected_pam_credentials = std::nullopt,
    int tls_version = TLS1_2_VERSION)
{
  return std::thread([fd = listener.fd, password = std::move(password),
                      require_pam, json_mode, fail_command, tls_psk,
                      tls_version, console_name = std::move(console_name),
                      rejected_pam_credentials
                      = std::move(rejected_pam_credentials)]() {
    const int peer = ::accept(fd, nullptr, nullptr);
    ASSERT_GE(peer, 0);

    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> tls_context(nullptr,
                                                                  SSL_CTX_free);
    std::unique_ptr<SSL, decltype(&SSL_free)> tls(nullptr, SSL_free);
    if (tls_psk) {
      tls_context.reset(SSL_CTX_new(TLS_server_method()));
      if (!tls_context
          || SSL_CTX_set_min_proto_version(tls_context.get(), tls_version) != 1
          || SSL_CTX_set_max_proto_version(tls_context.get(), tls_version) != 1
          || SSL_CTX_set_cipher_list(tls_context.get(), "PSK") != 1) {
        ADD_FAILURE() << "could not configure mock TLS-PSK director";
        ::close(peer);
        return;
      }
      SSL_CTX_set_psk_server_callback(tls_context.get(), MockPskServerCallback);
      tls.reset(SSL_new(tls_context.get()));
      if (!tls || SSL_set_fd(tls.get(), peer) != 1
          || SSL_accept(tls.get()) != 1) {
        ADD_FAILURE() << "could not complete mock TLS-PSK handshake";
        ::close(peer);
        return;
      }
    }

    SSL* ssl = tls.get();
    auto read_frame = [peer, ssl]() {
      const auto header = ReadExact(peer, 4, ssl);
      if (header.size() != 4) { return std::string(); }
      const auto size = static_cast<int32_t>(
          (static_cast<uint32_t>(static_cast<unsigned char>(header[0])) << 24)
          | (static_cast<uint32_t>(static_cast<unsigned char>(header[1])) << 16)
          | (static_cast<uint32_t>(static_cast<unsigned char>(header[2])) << 8)
          | static_cast<uint32_t>(static_cast<unsigned char>(header[3])));
      if (size <= 0) { return std::string(); }
      return ReadExact(peer, static_cast<size_t>(size), ssl);
    };

    auto write_frame = [peer, ssl](std::string_view payload) {
      const int32_t header = htonl(static_cast<int32_t>(payload.size()));
      WriteAll(peer, &header, sizeof(header), ssl);
      if (!payload.empty()) {
        WriteAll(peer, payload.data(), payload.size(), ssl);
      }
    };

    const std::string hello = read_frame();
    EXPECT_NE(hello.find("Hello " + console_name + " calling version "),
              std::string::npos);

    const std::string key = MakeCramMd5Key(password);
    const std::string director_challenge = "<director-challenge>";
    write_frame("auth cram-md5 " + director_challenge + " ssl=0\n");

    const std::string response = read_frame();
    auto expected_client_hmac = HmacMd5Digest(key, director_challenge);
    EXPECT_EQ(response, BareosBase64Encode(expected_client_hmac.data(),
                                           expected_client_hmac.size()));

    write_frame("1000 OK auth\n");

    const std::string challenge_msg = read_frame();
    const std::string prefix = "auth cram-md5c ";
    const auto challenge_begin = challenge_msg.find(prefix);
    EXPECT_NE(challenge_begin, std::string::npos);
    const auto challenge_end = challenge_msg.find(" ssl=", challenge_begin);
    EXPECT_NE(challenge_end, std::string::npos);
    const std::string challenge = challenge_msg.substr(
        challenge_begin + prefix.size(),
        challenge_end - (challenge_begin + prefix.size()));

    auto expected_director_hmac = HmacMd5Digest(key, challenge);
    write_frame(BareosBase64Encode(expected_director_hmac.data(),
                                   expected_director_hmac.size()));

    const std::string auth_ok = read_frame();
    EXPECT_EQ(auth_ok, "1000 OK auth\n");

    const std::string separator(1, AsciiControlCharacters::RecordSeparator());
    if (require_pam) {
      write_frame(std::string("1001") + separator + "PAM required");
      if (rejected_pam_credentials) {
        EXPECT_EQ(read_frame(), *rejected_pam_credentials);
        write_frame(std::string("1999") + separator + "Authorization failed");
      }
      EXPECT_EQ(read_frame(), "quit\n");
      const int32_t terminate = htonl(BNET_TERMINATE);
      WriteAll(peer, &terminate, sizeof(terminate), ssl);
      ::close(peer);
      return;
    }

    write_frame(std::string("1000") + separator
                + "OK: bareos-dir Version: 26.0.0\n");
    write_frame(std::string("1002") + separator + "additional info\n");
    if (json_mode) {
      EXPECT_EQ(read_frame(), ".api json\n");
      const int32_t main_prompt = htonl(BNET_MAIN_PROMPT);
      WriteAll(peer, &main_prompt, sizeof(main_prompt), ssl);
    }
    if (fail_command) {
      EXPECT_EQ(read_frame(), "list jobs\n");
      const int32_t terminate = htonl(BNET_TERMINATE);
      WriteAll(peer, &terminate, sizeof(terminate));
      EXPECT_EQ(read_frame(), "quit\n");
    }
    ::close(peer);
  });
}

std::string GetJsonStringField(std::string_view text, const char* key)
{
  json_error_t error{};
  json_t* root = json_loadb(text.data(), text.size(), 0, &error);
  if (!root) {
    ADD_FAILURE() << "failed to parse JSON response";
    return {};
  }
  std::unique_ptr<json_t, decltype(&json_decref)> guard(root, &json_decref);
  const char* value = json_string_value(json_object_get(root, key));
  if (!value) {
    ADD_FAILURE() << "missing JSON string field: " << key;
    return {};
  }
  return value ? std::string(value) : std::string();
}

bool GetJsonBoolField(std::string_view text, const char* key)
{
  json_error_t error{};
  json_t* root = json_loadb(text.data(), text.size(), 0, &error);
  if (!root) {
    ADD_FAILURE() << "failed to parse JSON response";
    return false;
  }
  std::unique_ptr<json_t, decltype(&json_decref)> guard(root, &json_decref);
  const json_t* value = json_object_get(root, key);
  if (!json_is_boolean(value)) {
    ADD_FAILURE() << "missing JSON boolean field: " << key;
    return false;
  }
  return json_is_true(value);
}

std::vector<std::string> GetJsonStringArrayField(std::string_view text,
                                                 const char* key)
{
  json_error_t error{};
  json_t* root = json_loadb(text.data(), text.size(), 0, &error);
  if (!root) {
    ADD_FAILURE() << "failed to parse JSON response";
    return {};
  }
  std::unique_ptr<json_t, decltype(&json_decref)> guard(root, &json_decref);
  json_t* array = json_object_get(root, key);
  if (!json_is_array(array)) {
    ADD_FAILURE() << "missing JSON string array field: " << key;
    return {};
  }

  std::vector<std::string> values;
  values.reserve(json_array_size(array));
  size_t index = 0;
  json_t* entry = nullptr;
  json_array_foreach(array, index, entry)
  {
    const char* value = json_string_value(entry);
    if (!value) {
      ADD_FAILURE() << "non-string JSON array element at index " << index;
      return {};
    }
    values.emplace_back(value);
  }
  return values;
}

std::string BuildWsHandshakeRequest(std::string_view cookie_header = {})
{
  std::string request(kValidHandshakeRequest);
  if (!cookie_header.empty()) {
    request.insert(
        request.size() - 2,
        std::string("Cookie: ") + std::string(cookie_header) + "\r\n");
  }
  return request;
}

std::string ExchangeWsSession(const ProxyConfig& config,
                              std::string_view cookie_header,
                              std::string_view session_message)
{
  SocketPair sockets;
  const int server_fd = sockets.ReleaseLocal();
  std::thread session([server_fd, &config]() {
    RunProxySession(server_fd, "test-peer", config);
  });

  const auto request = BuildWsHandshakeRequest(cookie_header);
  WriteAll(sockets.peer(), request.data(), request.size());
  const auto handshake = ReadUntilMarker(sockets.peer(), "\r\n\r\n");
  if (handshake.find("HTTP/1.1 101 Switching Protocols") == std::string::npos) {
    ::close(sockets.ReleasePeer());
    session.join();
    return handshake;
  }

  const auto frame = BuildMaskedFrame(0x1u, session_message);
  WriteAll(sockets.peer(), frame.data(), frame.size());

  const auto response = ReadServerTextFrame(sockets.peer());
  ::close(sockets.ReleasePeer());
  session.join();
  return response;
}

std::string ExchangeHttpRequest(const ProxyConfig& config,
                                std::string_view request_text)
{
  SocketPair sockets;
  const int server_fd = sockets.ReleaseLocal();
  std::thread session([server_fd, &config]() {
    RunProxySession(server_fd, "test-peer", config);
  });

  WriteAll(sockets.peer(), request_text.data(), request_text.size());
  const auto response = ReadUntilClosed(sockets.peer());
  session.join();
  return response;
}

std::string HttpBody(std::string_view response)
{
  const auto header_end = response.find("\r\n\r\n");
  if (header_end == std::string_view::npos) {
    ADD_FAILURE() << "missing HTTP header terminator";
    return {};
  }
  return std::string(response.substr(header_end + 4));
}

std::string HttpStatusLine(std::string_view response)
{
  const auto line_end = response.find("\r\n");
  if (line_end == std::string_view::npos) {
    ADD_FAILURE() << "missing HTTP status line";
    return {};
  }
  return std::string(response.substr(0, line_end));
}

std::vector<std::string> GetAuthenticatedDirectors(std::string_view text)
{
  json_error_t error{};
  json_t* root = json_loadb(text.data(), text.size(), 0, &error);
  if (!root) {
    ADD_FAILURE() << "failed to parse JSON response";
    return {};
  }
  std::unique_ptr<json_t, decltype(&json_decref)> guard(root, &json_decref);
  json_t* array = json_object_get(root, "authenticatedDirectors");
  if (!json_is_array(array)) {
    ADD_FAILURE() << "missing authenticatedDirectors";
    return {};
  }

  std::vector<std::string> directors;
  size_t index = 0;
  json_t* entry = nullptr;
  json_array_foreach(array, index, entry)
  {
    const char* director
        = json_string_value(json_object_get(entry, "director"));
    if (!director) {
      ADD_FAILURE() << "missing director entry";
      return {};
    }
    directors.emplace_back(director);
  }
  return directors;
}

}  // namespace

TEST(ProxySession, TrimsWhitespaceAroundCommands)
{
  EXPECT_EQ(NormalizeRawConsoleCommand("  list jobs \r\n"), "list jobs");
}

TEST(ProxySession, PreservesTrailingTabForCompletion)
{
  EXPECT_EQ(NormalizeRawConsoleCommand("  list cl\t \r\n"), "list cl\t");
}

TEST(ProxySession, PreservesStandaloneTabCompletion)
{
  EXPECT_EQ(NormalizeRawConsoleCommand("\t"), "\t");
}

TEST(ProxySession, TreatsQuitAsExpectedMainPromptExit)
{
  EXPECT_TRUE(IsExpectedConsoleExitCommand(true, "quit"));
  EXPECT_TRUE(IsExpectedConsoleExitCommand(true, "exit"));
  EXPECT_TRUE(IsExpectedConsoleExitCommand(true, ".quit"));
  EXPECT_TRUE(IsExpectedConsoleExitCommand(true, ".exit"));
}

TEST(ProxySession, DoesNotTreatSubPromptExitAsConsoleClose)
{
  EXPECT_FALSE(IsExpectedConsoleExitCommand(false, "quit"));
  EXPECT_FALSE(IsExpectedConsoleExitCommand(false, "exit"));
  EXPECT_FALSE(IsExpectedConsoleExitCommand(true, "done"));
}

TEST(ProxySession, SuppressesOutOfBandMessagesNotification)
{
  EXPECT_TRUE(
      ShouldSuppressRawConsoleChunk("messages", "You have messages.\n"));
  EXPECT_TRUE(ShouldSuppressRawConsoleChunk("mess", "You have messages.\n"));
  EXPECT_TRUE(ShouldSuppressRawConsoleChunk("MESSAGE", "You have messages.\n"));
  EXPECT_FALSE(ShouldSuppressRawConsoleChunk("help", "You have messages.\n"));
  EXPECT_FALSE(ShouldSuppressRawConsoleChunk("mes", "You have messages.\n"));
  EXPECT_FALSE(
      ShouldSuppressRawConsoleChunk("messages", "You have no messages.\n"));
}

TEST(ProxySession, FiltersMessagesNotificationFromCommandOutput)
{
  EXPECT_EQ(FilterRawConsoleChunk("messages", "You have messages.\n"), "");
  EXPECT_EQ(FilterRawConsoleChunk(
                "messages", "You have no messages.\nYou have messages.\n"),
            "You have no messages.\n");
  EXPECT_EQ(FilterRawConsoleChunk("messages", "You have messages."), "");
  EXPECT_EQ(FilterRawConsoleChunk("help", "You have messages.\n"),
            "You have messages.\n");
}

TEST(ProxySession, NormalizesConsoleTextForJson)
{
  std::string invalid_utf8 = "media ";
  invalid_utf8.push_back(static_cast<char>(0xC3));
  invalid_utf8.push_back('(');
  invalid_utf8.push_back('\0');
  invalid_utf8 += "name";
  EXPECT_EQ(NormalizeJsonText(invalid_utf8), "media \xEF\xBF\xBD( name");
}

TEST(ProxySession, ListsConfiguredDirectors)
{
  ProxyConfig config;
  config.configured_directors.emplace(
      "bareos-dir",
      DirectorTargetConfig{
          .address = "prod.example.test", .port = 19101, .name = "bareos-dir"});
  config.configured_directors.emplace(
      "site-b",
      DirectorTargetConfig{
          .address = "dr.example.test", .port = 29101, .name = "bareos-dir"});

  const auto response = ExchangeHttpRequest(config,
                                            "GET /api/directors HTTP/1.1\r\n"
                                            "Host: localhost\r\n\r\n");

  EXPECT_EQ(GetJsonStringField(HttpBody(response), "type"), "director_list");
  EXPECT_EQ(GetJsonStringArrayField(HttpBody(response), "directors"),
            std::vector<std::string>({"bareos-dir", "site-b"}));
  EXPECT_FALSE(
      GetJsonBoolField(HttpBody(response), "hide_subscription_notices"));
}

TEST(ProxySession, ReportsHiddenSubscriptionNotices)
{
  ProxyConfig config;
  config.hide_subscription_notices = true;

  const auto response = ExchangeHttpRequest(config,
                                            "GET /api/directors HTTP/1.1\r\n"
                                            "Host: localhost\r\n\r\n");

  EXPECT_TRUE(
      GetJsonBoolField(HttpBody(response), "hide_subscription_notices"));
}

TEST(ProxySession, RejectsWsWithoutSessionCookie)
{
  const auto response
      = ExchangeHttpRequest(ProxyConfig{},
                            "GET /ws HTTP/1.1\r\n"
                            "Host: localhost\r\n"
                            "Upgrade: websocket\r\n"
                            "Connection: Upgrade\r\n"
                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                            "Sec-WebSocket-Version: 13\r\n\r\n");

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 401 Unauthorized");
}

TEST(ProxySession, ConnectsWsWithSessionCookie)
{
  const auto listener = CreateMockDirectorListener();

  ProxyConfig config;
  config.configured_directors.emplace(
      "bareos-dir",
      DirectorTargetConfig{.address = "127.0.0.1",
                           .port = static_cast<int>(listener.port),
                           .name = "bareos-dir",
                           .tls_psk_disable = true});
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
  ASSERT_TRUE(ProxyAuthSessionStore::StoreDirectorCredentials(
      session_id, "bareos-dir", "admin", "secret"));

  auto director = StartMockDirectorSession(listener, "secret");
  const auto response = ExchangeWsSession(
      config, std::string("bareos_proxy_session=") + session_id,
      R"({"type":"session","director":"bareos-dir","mode":"json"})");

  director.join();
  EXPECT_EQ(GetJsonStringField(response, "type"), "auth_ok");
  EXPECT_EQ(GetJsonStringField(response, "director"), "bareos-dir");
  ProxyAuthSessionStore::RemoveSession(session_id);
}

TEST(ProxySession, RejectsUnsupportedWsMode)
{
  ProxyConfig config;
  config.configured_directors.emplace(
      "bareos-dir",
      DirectorTargetConfig{
          .address = "127.0.0.1", .port = 19101, .name = "bareos-dir"});
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
  ASSERT_TRUE(ProxyAuthSessionStore::StoreDirectorCredentials(
      session_id, "bareos-dir", "admin", "secret"));

  const auto response = ExchangeWsSession(
      config, std::string("bareos_proxy_session=") + session_id,
      R"({"type":"session","director":"bareos-dir","mode":"private-mode"})");

  EXPECT_EQ(GetJsonStringField(response, "type"), "auth_error");
  EXPECT_EQ(GetJsonStringField(response, "message"), "Invalid session setup");
  EXPECT_EQ(response.find("private-mode"), std::string::npos);
  ProxyAuthSessionStore::RemoveSession(session_id);
}

TEST(ProxySession, LoginErrorsDoNotExposeExceptionDetails)
{
  const std::string non_object_body = R"(["admin","secret"])";
  const std::string missing_username = R"({"password":"secret"})";
  const std::string missing_password = R"({"username":"admin"})";
  const std::string extra_field
      = R"({"username":"admin","password":"secret","remember":true})";
  const std::string valid_credentials
      = R"({"username":"admin","password":"secret"})";
  for (const auto& [body, expected_status, expected_message] :
       {std::tuple{non_object_body, "HTTP/1.1 400 Bad Request",
                   "Invalid argument"},
        std::tuple{missing_username, "HTTP/1.1 400 Bad Request",
                   "Invalid argument"},
        std::tuple{missing_password, "HTTP/1.1 400 Bad Request",
                   "Invalid argument"},
        std::tuple{extra_field, "HTTP/1.1 400 Bad Request", "Invalid argument"},
        std::tuple{valid_credentials, "HTTP/1.1 502 Bad Gateway",
                   "Connection error"}}) {
    const std::string request
        = "POST /api/session/directors/private-director/login HTTP/1.1\r\n"
          "Host: localhost\r\nContent-Type: application/json\r\n"
          "Content-Length: "
          + std::to_string(body.size()) + "\r\n\r\n" + body;
    const auto response = ExchangeHttpRequest(ProxyConfig{}, request);
    EXPECT_EQ(HttpStatusLine(response), expected_status);
    EXPECT_EQ(GetJsonStringField(HttpBody(response), "message"),
              expected_message);
    EXPECT_EQ(response.find("private-director"), std::string::npos);
  }
}

TEST(ProxySession, CommandErrorsDoNotExposeExceptionDetails)
{
  for (const bool json_mode : {true, false}) {
    const auto listener = CreateMockDirectorListener();
    ProxyConfig config;
    config.configured_directors.emplace(
        "bareos-dir", DirectorTargetConfig{.address = "127.0.0.1",
                                           .port = listener.port,
                                           .name = "bareos-dir",
                                           .tls_psk_disable = true});
    const auto session_id
        = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
    auto director
        = StartMockDirectorSession(listener, "secret", false, json_mode, true);
    SocketPair sockets;
    const int server_fd = sockets.ReleaseLocal();
    std::thread session([server_fd, &config]() {
      RunProxySession(server_fd, "test-peer", config);
    });

    const auto request
        = BuildWsHandshakeRequest("bareos_proxy_session=" + session_id);
    WriteAll(sockets.peer(), request.data(), request.size());
    EXPECT_NE(ReadUntilMarker(sockets.peer(), "\r\n\r\n")
                  .find("HTTP/1.1 101 Switching Protocols"),
              std::string::npos);
    const auto setup = BuildMaskedFrame(
        0x1u,
        json_mode
            ? R"({"type":"session","director":"bareos-dir","mode":"json"})"
            : R"({"type":"session","director":"bareos-dir","mode":"raw"})");
    WriteAll(sockets.peer(), setup.data(), setup.size());
    EXPECT_EQ(GetJsonStringField(ReadServerTextFrame(sockets.peer()), "type"),
              "auth_ok");
    const auto command
        = BuildMaskedFrame(0x1u, R"({"type":"command","command":"list jobs"})");
    WriteAll(sockets.peer(), command.data(), command.size());
    if (!json_mode) {
      EXPECT_EQ(
          GetJsonStringField(ReadServerTextFrame(sockets.peer()), "status"),
          "running");
      const auto failed = ReadServerTextFrame(sockets.peer());
      EXPECT_EQ(GetJsonStringField(failed, "status"), "failed");
      EXPECT_EQ(GetJsonStringField(failed, "message"),
                "Director command failed");
    }
    const auto error = ReadServerTextFrame(sockets.peer());
    EXPECT_EQ(GetJsonStringField(error, "message"), "Director command failed");
    EXPECT_EQ(error.find("BNET_TERMINATE"), std::string::npos);
    ::close(sockets.ReleasePeer());
    session.join();
    director.join();
    ProxyAuthSessionStore::RemoveSession(session_id);
  }
}

TEST(ProxySession, RejectsSeparatePamCredentialFields)
{
  for (const std::string fields :
       {R"("pam_username":"pam-user")", R"("pam_password":"pam-secret")",
        R"("pam_username":null,"pam_password":"pam-secret")",
        R"("pam_username":"pam-user","pam_password":42)",
        R"("pam_username":"","pam_password":"pam-secret")",
        R"("pam_username":"pam-user","pam_password":"")",
        R"("pam_username":"bad\u001euser","pam_password":"pam-secret")",
        R"("pam_username":"pam-user","pam_password":"bad\u0000secret")"}) {
    const std::string body
        = R"({"username":"admin","password":"console-secret",)" + fields + "}";
    const std::string request
        = "POST /api/session/directors/bareos-dir/login HTTP/1.1\r\n"
          "Host: localhost\r\nContent-Type: "
          "application/json\r\nContent-Length: "
          + std::to_string(body.size()) + "\r\n\r\n" + body;
    const auto response = ExchangeHttpRequest(ProxyConfig{}, request);
    EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 400 Bad Request");
    EXPECT_EQ(response.find("Set-Cookie:"), std::string::npos);
    EXPECT_EQ(response.find("pam-secret"), std::string::npos);
    EXPECT_EQ(response.find("console-secret"), std::string::npos);
  }
}

TEST(ProxySession, RejectsInvalidLoginSchema)
{
  for (const std::string body :
       {R"({"username":"admin","password":"secret","unexpected":true})",
        R"({"username":"admin","username":"other","password":"secret"})",
        R"({"username":"admin","password":"secret","password":"other"})",
        R"({"username":"admin","password":42})", R"({"username":"admin"})",
        R"(["admin","secret"])"}) {
    const std::string request
        = "POST /api/session/directors/bareos-dir/login HTTP/1.1\r\n"
          "Host: localhost\r\nContent-Type: application/json\r\n"
          "Content-Length: "
          + std::to_string(body.size()) + "\r\n\r\n" + body;
    const auto response = ExchangeHttpRequest(ProxyConfig{}, request);
    EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 400 Bad Request") << body;
    EXPECT_EQ(response.find("Set-Cookie:"), std::string::npos);
  }
}

TEST(ProxySession, AcceptsExactLoginSchema)
{
  const auto listener = CreateMockDirectorListener();
  ProxyConfig config;
  config.configured_directors.emplace(
      "bareos-dir", DirectorTargetConfig{.address = "127.0.0.1",
                                         .port = listener.port,
                                         .name = "bareos-dir",
                                         .tls_psk_disable = true});
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
  auto director = StartMockDirectorSession(listener, "secret");
  const std::string body = R"({"password":"secret","username":"admin"})";
  const std::string request
      = "POST /api/session/directors/bareos-dir/login HTTP/1.1\r\n"
        "Host: localhost\r\nContent-Type: application/json\r\n"
        "Cookie: bareos_proxy_session="
        + session_id + "\r\nContent-Length: " + std::to_string(body.size())
        + "\r\n\r\n" + body;
  const auto response = ExchangeHttpRequest(config, request);
  director.join();
  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 200 OK");
  ProxyAuthSessionStore::RemoveSession(session_id);
}

TEST(ProxySession, PamFailureDoesNotReplaceExistingDirectorCredentials)
{
  for (const int tls_version : {TLS1_2_VERSION, TLS1_3_VERSION}) {
    SCOPED_TRACE(tls_version);
    const auto listener = CreateMockDirectorListener();
    ProxyConfig config;
    config.configured_directors.emplace(
        "bareos-dir", DirectorTargetConfig{.address = "127.0.0.1",
                                           .port = listener.port,
                                           .name = "bareos-dir",
                                           .tls_psk_disable = false,
                                           .pam_console = PamConsoleConfig{
                                               .name = "PamConsole",
                                               .password = "console-secret"}});
    const auto session_id = ProxyAuthSessionStore::CreateSession(
        "original-console", "original-secret", "bareos-dir");
    const std::string separator(1, AsciiControlCharacters::RecordSeparator());
    const std::string rejected_pam_credentials
        = "4002" + separator + "admin" + separator + "secret";
    auto director = StartMockDirectorSession(
        listener, "console-secret", true, true, false, true, "PamConsole",
        rejected_pam_credentials, tls_version);
    const std::string body = R"({"username":"admin","password":"secret"})";
    const std::string request
        = "POST /api/session/directors/bareos-dir/login HTTP/1.1\r\n"
          "Host: localhost\r\nContent-Type: application/json\r\nCookie: "
          "bareos_proxy_session="
          + session_id + "\r\nContent-Length: " + std::to_string(body.size())
          + "\r\n\r\n" + body;
    const auto response = ExchangeHttpRequest(config, request);
    director.join();
    EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 401 Unauthorized");
    EXPECT_EQ(response.find("Set-Cookie:"), std::string::npos);
    EXPECT_EQ(response.find("pam-secret"), std::string::npos);
    const auto session = ProxyAuthSessionStore::LookupSession(session_id);
    ASSERT_TRUE(session);
    EXPECT_EQ(session->directors.at("bareos-dir").username, "original-console");
    EXPECT_EQ(session->directors.at("bareos-dir").password, "original-secret");
    ProxyAuthSessionStore::RemoveSession(session_id);
  }
}

TEST(ProxySession, RejectsMalformedPamUserCredentialsBeforeConnecting)
{
  ProxyConfig config;
  config.configured_directors.emplace(
      "pam-target", DirectorTargetConfig{.name = "bareos-dir",
                                         .pam_console = PamConsoleConfig{
                                             "PamConsole", "console-secret"}});
  for (const std::string body :
       {R"({"username":"","password":"pam-secret"})",
        R"({"username":"pam-user","password":""})",
        R"({"username":"bad\u001euser","password":"pam-secret"})",
        R"({"username":"pam-user","password":"bad\u0000secret"})"}) {
    const std::string request
        = "POST /api/session/directors/pam-target/login HTTP/1.1\r\n"
          "Host: localhost\r\nContent-Type: "
          "application/json\r\nContent-Length: "
          + std::to_string(body.size()) + "\r\n\r\n" + body;
    const auto response = ExchangeHttpRequest(config, request);
    EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 400 Bad Request");
    EXPECT_EQ(response.find("Set-Cookie:"), std::string::npos);
    EXPECT_EQ(response.find("pam-secret"), std::string::npos);
    EXPECT_EQ(response.find("console-secret"), std::string::npos);
  }
}

TEST(ProxySession, NeverReturnsStoredPamCredentialsInSessionInfo)
{
  const auto session_id = ProxyAuthSessionStore::CreateSession(
      "pam-user", "pam-secret", "bareos-dir");
  const std::string request
      = "GET /api/session HTTP/1.1\r\nHost: localhost\r\nCookie: "
        "bareos_proxy_session="
        + session_id + "\r\n\r\n";
  const auto response = ExchangeHttpRequest(ProxyConfig{}, request);
  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 200 OK");
  EXPECT_NE(response.find("pam-user"), std::string::npos);
  EXPECT_EQ(response.find("pam-secret"), std::string::npos);
  EXPECT_EQ(response.find("console-secret"), std::string::npos);
  ProxyAuthSessionStore::RemoveSession(session_id);
}

TEST(ProxySession, RejectsLoginWithExpiredSessionCookie)
{
  // Simulate an expired session: cookie is present but session is gone.
  const std::string body = R"({"username":"admin","password":"secret"})";
  const std::string request
      = std::string(
            "POST /api/session/directors/bareos-dir/login HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Content-Type: application/json\r\n"
            "Cookie: bareos_proxy_session=nonexistent-session-id\r\n"
            "Content-Length: ")
        + std::to_string(body.size()) + "\r\n\r\n" + body;
  const auto response = ExchangeHttpRequest(ProxyConfig{}, request);

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 401 Unauthorized");
  EXPECT_NE(response.find("Max-Age=0"), std::string::npos);
}

TEST(ProxySession, ReturnsNotFoundForNonWsTargets)
{
  const auto response = ExchangeHttpRequest(
      ProxyConfig{}, "GET /not-ws HTTP/1.1\r\nHost: localhost\r\n\r\n");

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 404 Not Found");
}

TEST(ProxySession, RequiresWebSocketUpgradeForWsTarget)
{
  const auto response = ExchangeHttpRequest(
      ProxyConfig{}, "GET /ws HTTP/1.1\r\nHost: localhost\r\n\r\n");

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 426 Upgrade Required");
  EXPECT_NE(response.find("Upgrade: websocket"), std::string::npos);
}

TEST(ProxySession, ReturnsMultiDirectorSessionInfoOverHttp)
{
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
  ASSERT_TRUE(ProxyAuthSessionStore::StoreDirectorCredentials(
      session_id, "site-b", "ops", "site-secret"));

  const std::string request = std::string(
                                  "GET /api/session HTTP/1.1\r\n"
                                  "Host: localhost\r\n"
                                  "Cookie: bareos_proxy_session=")
                              + session_id + "\r\n\r\n";
  const auto response = ExchangeHttpRequest(ProxyConfig{}, request);

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 200 OK");
  EXPECT_EQ(GetAuthenticatedDirectors(HttpBody(response)),
            std::vector<std::string>({"bareos-dir", "site-b"}));

  ProxyAuthSessionStore::RemoveSession(session_id);
}

TEST(ProxySession, DeleteSessionEndsTheWholeSession)
{
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");

  const std::string request = std::string(
                                  "DELETE /api/session HTTP/1.1\r\n"
                                  "Host: localhost\r\n"
                                  "Cookie: bareos_proxy_session=")
                              + session_id + "\r\n\r\n";
  const auto response = ExchangeHttpRequest(ProxyConfig{}, request);

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 204 No Content");
  EXPECT_NE(response.find("Max-Age=0"), std::string::npos);
  EXPECT_FALSE(ProxyAuthSessionStore::LookupSession(session_id));
}

TEST(ProxySession, ReuseEndpointReportsAlreadyAuthenticatedDirectors)
{
  const auto session_id
      = ProxyAuthSessionStore::CreateSession("admin", "secret", "bareos-dir");
  ASSERT_TRUE(ProxyAuthSessionStore::StoreDirectorCredentials(
      session_id, "site-b", "admin", "secret"));

  const std::string body
      = R"({"directors":[null,42,"","site-b"],"sourceDirector":"bareos-dir"})";
  const std::string request = std::string(
                                  "POST /api/session/reuse HTTP/1.1\r\n"
                                  "Host: localhost\r\n"
                                  "Content-Type: application/json\r\n"
                                  "Cookie: bareos_proxy_session=")
                              + session_id + "\r\nContent-Length: "
                              + std::to_string(body.size()) + "\r\n\r\n" + body;
  const auto response = ExchangeHttpRequest(ProxyConfig{}, request);

  EXPECT_EQ(HttpStatusLine(response), "HTTP/1.1 200 OK");
  EXPECT_NE(HttpBody(response).find("\"already_authenticated\""),
            std::string::npos);
  std::unique_ptr<json_t, decltype(&json_decref)> result(
      json_loads(HttpBody(response).c_str(), 0, nullptr), &json_decref);
  ASSERT_TRUE(result);
  EXPECT_EQ(json_array_size(json_object_get(result.get(), "results")), 1U);

  ProxyAuthSessionStore::RemoveSession(session_id);
}
