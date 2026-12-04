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

#include "../webui-proxy/pam_credentials.h"

#define private public
#include "../webui-proxy/director_connection.h"
#undef private

#include "../webui-proxy/bareos_base64.h"
#include "lib/cram_md5.h"
#include "lib/ascii_control_characters.h"
#include "lib/bnet_protocol_signals.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstring>
#include <latch>
#include <memory>
#include <netinet/in.h>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/ssl.h>

TEST(DirectorConnection, BashesSpacesInUsernameInHelloMessage)
{
  // Usernames containing spaces must have spaces encoded as \x01 so the
  // director's space-splitting Hello parser reconstructs the full name.
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  DirectorConnection connection;
  connection.fd_ = sockets[0];

  DirectorConfig cfg;
  cfg.username = "my console";  // space in name
  cfg.password = "secret";
  cfg.json_mode = false;

  std::thread director([peer = sockets[1]]() {
    int32_t header = 0;
    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));
    const auto hello_size = static_cast<size_t>(ntohl(header));
    std::string hello(hello_size, '\0');
    ASSERT_EQ(read(peer, hello.data(), hello.size()),
              static_cast<ssize_t>(hello.size()));

    // Space in username must be encoded as \x01, not a literal space.
    const std::string bashed
        = "my\x01"
          "console";
    EXPECT_NE(hello.find("Hello " + bashed + " calling version "),
              std::string::npos)
        << "Hello message was: " << hello;

    // Close without completing auth — we only care about the Hello content.
    close(peer);
  });

  // Authenticate will throw because we closed the socket early; that's fine.
  EXPECT_THROW(connection.Authenticate(cfg), std::runtime_error);

  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, FormatsTlsPskIdentityAsQualifiedConsoleName)
{
  // The proxy prepends the console resource name and the separator byte.
  const std::string identity = GetTlsPskIdentityForDirector("admin-tls");
  std::string expected = "R_CONSOLE";
  expected.push_back(AsciiControlCharacters::RecordSeparator());
  expected.append("admin-tls");

  EXPECT_EQ(identity, expected);
}

namespace {
class ScopedSigpipeIgnore {
 public:
  ScopedSigpipeIgnore() : previous_(std::signal(SIGPIPE, SIG_IGN))
  {
    EXPECT_NE(previous_, SIG_ERR);
  }
  ~ScopedSigpipeIgnore()
  {
    if (previous_ != SIG_ERR) {
      EXPECT_NE(std::signal(SIGPIPE, previous_), SIG_ERR);
    }
  }

 private:
  using SignalHandler = void (*)(int);
  SignalHandler previous_;
};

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

void WriteFrame(int fd, std::string_view data)
{
  const int32_t header = htonl(static_cast<int32_t>(data.size()));
  ASSERT_EQ(write(fd, &header, sizeof(header)), sizeof(header));
  if (!data.empty()) {
    ASSERT_EQ(write(fd, data.data(), data.size()),
              static_cast<ssize_t>(data.size()));
  }
}

bool ReadTestBytes(int fd, void* buffer, size_t size)
{
  auto* output = static_cast<char*>(buffer);
  while (size > 0) {
    const ssize_t bytes_read = read(fd, output, size);
    if (bytes_read <= 0) { return false; }
    output += bytes_read;
    size -= static_cast<size_t>(bytes_read);
  }
  return true;
}

bool ReadTestFrame(int fd, std::string& frame)
{
  int32_t header = 0;
  if (!ReadTestBytes(fd, &header, sizeof(header))) { return false; }
  const int32_t size = ntohl(header);
  if (size < 0) { return false; }
  frame.assign(static_cast<size_t>(size), '\0');
  return ReadTestBytes(fd, frame.data(), frame.size());
}

bool CompleteCramMd5Handshake(int peer, const DirectorConfig& cfg)
{
  auto read_frame = [peer](std::string& frame) {
    if (ReadTestFrame(peer, frame)) { return true; }
    ADD_FAILURE() << "proxy closed before completing the CRAM-MD5 handshake";
    return false;
  };

  std::string hello;
  if (!read_frame(hello)) { return false; }
  EXPECT_NE(hello.find("Hello " + cfg.username + " calling version "),
            std::string::npos);

  WriteFrame(peer, "auth cram-md5 <director-challenge> ssl=0\n");
  std::string response;
  if (!read_frame(response)) { return false; }
  const std::string key = MakeCramMd5Key(cfg.password);
  auto expected_client_hmac = HmacMd5Digest(key, "<director-challenge>");
  EXPECT_EQ(response, BareosBase64Encode(expected_client_hmac.data(),
                                         expected_client_hmac.size()));

  WriteFrame(peer, "1000 OK auth\n");
  std::string challenge_message;
  if (!read_frame(challenge_message)) { return false; }
  const std::string prefix = "auth cram-md5c ";
  const auto challenge_begin = challenge_message.find(prefix);
  if (challenge_begin == std::string::npos) {
    ADD_FAILURE() << "proxy did not send its CRAM-MD5 challenge";
    return false;
  }
  const auto challenge_end = challenge_message.find(" ssl=", challenge_begin);
  if (challenge_end == std::string::npos) {
    ADD_FAILURE() << "proxy CRAM-MD5 challenge did not include ssl state";
    return false;
  }
  const std::string challenge = challenge_message.substr(
      challenge_begin + prefix.size(),
      challenge_end - (challenge_begin + prefix.size()));
  auto expected_director_hmac = HmacMd5Digest(key, challenge);
  WriteFrame(peer, BareosBase64Encode(expected_director_hmac.data(),
                                      expected_director_hmac.size()));

  std::string auth_ok;
  if (!read_frame(auth_ok)) { return false; }
  EXPECT_EQ(auth_ok, "1000 OK auth\n");
  return true;
}

void WriteSignal(int fd, int32_t signal)
{
  const int32_t header = htonl(signal);
  ASSERT_EQ(write(fd, &header, sizeof(header)), sizeof(header));
}

unsigned int TestPskServerCallback(SSL*,
                                   const char* identity,
                                   unsigned char* psk,
                                   unsigned int max_psk_len)
{
  if (!identity || GetTlsPskIdentityForDirector("pam-console") != identity) {
    return 0;
  }
  const std::string key = MakeCramMd5Key("console-secret");
  if (key.size() > max_psk_len) { return 0; }
  std::memcpy(psk, key.data(), key.size());
  return static_cast<unsigned int>(key.size());
}

void AcknowledgeTlsQuit(SSL* ssl)
{
  std::array<char, 9> frame{};
  size_t offset = 0;
  while (offset < frame.size()) {
    const int received = SSL_read(ssl, frame.data() + offset,
                                  static_cast<int>(frame.size() - offset));
    if (received <= 0) { return; }
    offset += static_cast<size_t>(received);
  }
  const int32_t terminate = htonl(BNET_TERMINATE);
  EXPECT_EQ(SSL_write(ssl, &terminate, sizeof(terminate)), sizeof(terminate));
}
}  // namespace

TEST(PamCredentials, RejectsInvalidValuesWithoutLeakingSecrets)
{
  const std::string separator(1, AsciiControlCharacters::RecordSeparator());
  const std::string nul(1, '\0');
  for (const auto& [username, password] :
       {std::pair{std::string(), std::string("private-secret")},
        std::pair{std::string("pam-user"), std::string()},
        std::pair{"bad" + separator + "user", std::string("private-secret")},
        std::pair{std::string("pam-user"), "bad" + separator + "secret"},
        std::pair{"bad" + nul + "user", std::string("private-secret")},
        std::pair{std::string("pam-user"), "bad" + nul + "secret"}}) {
    try {
      PamCredentials credentials{username, password};
      ADD_FAILURE() << "expected invalid credentials to be rejected";
    } catch (const std::invalid_argument& error) {
      EXPECT_EQ(std::string(error.what()).find("private-secret"),
                std::string::npos);
    }
  }
}

TEST(PamCredentials, RetainsValidValuesAfterMove)
{
  PamCredentials original{"pam-user", "pam-secret"};
  PamCredentials moved{std::move(original)};
  EXPECT_EQ(moved.username(), "pam-user");
  EXPECT_EQ(moved.password(), "pam-secret");
  EXPECT_EQ(original.username(), "pam-user");
  EXPECT_EQ(original.password(), "pam-secret");
}

TEST(DirectorConnection, CompletesPamAuthenticationBeforeFirstCommand)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  DirectorConnection connection;
  connection.fd_ = sockets[0];
  connection.tls_psk_active_ = true;
  connection.json_mode_ = false;
  DirectorConfig cfg;
  cfg.username = "pam-console";
  cfg.password = "console-secret";
  cfg.json_mode = false;
  cfg.pam_credentials = PamCredentials{"pam-user", "pam-password"};

  std::thread director([peer = sockets[1], cfg]() {
    if (!CompleteCramMd5Handshake(peer, cfg)) {
      close(peer);
      return;
    }
    const std::string separator(1, AsciiControlCharacters::RecordSeparator());
    WriteFrame(peer, std::string("1001") + separator + "PAM required");
    std::string credentials;
    if (!ReadTestFrame(peer, credentials)) {
      close(peer);
      return;
    }
    EXPECT_EQ(credentials, std::string("4002") + separator + "pam-user"
                               + separator + "pam-password");
    WriteFrame(peer, std::string("1000") + separator + "OK: bareos-dir");
    WriteFrame(peer, std::string("1002") + separator + "additional info");
    std::string command;
    if (!ReadTestFrame(peer, command)) {
      close(peer);
      return;
    }
    EXPECT_EQ(command, "whoami\n");
    WriteFrame(peer, "pam-user\n");
    WriteSignal(peer, BNET_MAIN_PROMPT);
    close(peer);
  });

  try {
    connection.Authenticate(cfg);
    EXPECT_EQ(connection.Call("whoami").text, "pam-user\n");
  } catch (const std::exception& ex) {
    ADD_FAILURE() << ex.what();
  }
  shutdown(connection.fd_, SHUT_RDWR);
  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, RejectsUnsafeOrFailedPamWithoutLeakingCredentials)
{
  struct Scenario {
    bool tls;
    std::optional<PamCredentials> credentials;
    std::string final_message;
    bool sends_credentials;
    int32_t final_signal = 0;
    bool sends_pam_request = true;
    std::string expected_error;
    bool expected_director_auth_error = true;
  };
  const std::string separator(1, AsciiControlCharacters::RecordSeparator());
  const Scenario scenarios[]{
      {false,
       PamCredentials{"pam-user", "pam-secret"},
       {},
       false,
       0,
       true,
       "TLS is required"},
      {false, std::nullopt, {}, false, 0, true, "TLS is required"},
      {true, std::nullopt, {}, false, 0, true, "credentials required"},
      {true, PamCredentials{"pam-user", "pam-secret"},
       std::string("1999") + separator + "Authorization failed", true, 0, true,
       "Director rejected PAM credentials"},
      {true,
       PamCredentials{"pam-user", "pam-secret"},
       {},
       true,
       0,
       true,
       "failed to read welcome after PAM credentials"},
      {true,
       PamCredentials{"pam-user", "pam-secret"},
       {},
       true,
       BNET_TERMINATE,
       true,
       "Director terminated PAM authentication"},
      {true,
       PamCredentials{"pam-user", "pam-secret"},
       {},
       false,
       0,
       false,
       "connection closed",
       false},
  };
  for (const auto& scenario : scenarios) {
    int sockets[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    std::latch pam_request_written{1};
    DirectorConnection connection;
    connection.fd_ = sockets[0];
    connection.tls_psk_active_ = scenario.tls;
    DirectorConfig cfg;
    cfg.username = "pam-console";
    cfg.password = "console-secret";
    cfg.json_mode = false;
    cfg.pam_credentials = scenario.credentials;
    std::thread director(
        [peer = sockets[1], cfg, scenario, separator, &pam_request_written]() {
          if (!CompleteCramMd5Handshake(peer, cfg)) {
            pam_request_written.count_down();
            close(peer);
            return;
          }
          if (scenario.sends_pam_request) {
            WriteFrame(peer, std::string("1001") + separator + "PAM required");
          } else {
            shutdown(peer, SHUT_WR);
          }
          pam_request_written.count_down();
          if (scenario.sends_credentials) {
            std::string credentials;
            if (!ReadTestFrame(peer, credentials)) {
              ADD_FAILURE() << "proxy did not send PAM credentials";
              close(peer);
              return;
            }
            EXPECT_EQ(credentials, std::string("4002") + separator + "pam-user"
                                       + separator + "pam-secret");
          }
          if (!scenario.final_message.empty()) {
            WriteFrame(peer, scenario.final_message);
          }
          if (scenario.final_signal) {
            WriteSignal(peer, scenario.final_signal);
          }
          if (scenario.sends_pam_request) { shutdown(peer, SHUT_WR); }
          if (!scenario.sends_credentials) {
            char buffer[256]{};
            EXPECT_EQ(recv(peer, buffer, sizeof(buffer), 0), 0);
          }
          close(peer);
        });

    try {
      connection.Authenticate(cfg);
      ADD_FAILURE() << "PAM should have failed";
    } catch (const DirectorAuthenticationError& error) {
      EXPECT_TRUE(scenario.expected_director_auth_error);
      const std::string message = error.what();
      if (scenario.credentials) {
        EXPECT_NE(dynamic_cast<const PamAuthenticationError*>(&error), nullptr);
      } else {
        EXPECT_EQ(dynamic_cast<const PamAuthenticationError*>(&error), nullptr);
      }
      EXPECT_NE(message.find(scenario.expected_error), std::string::npos);
      EXPECT_EQ(message.find("pam-secret"), std::string::npos);
      if (!scenario.credentials && scenario.tls) {
        EXPECT_EQ(message,
                  "Director: PAM authentication failed: credentials "
                  "required");
      }
    } catch (const std::exception& error) {
      EXPECT_FALSE(scenario.expected_director_auth_error);
      EXPECT_NE(std::string(error.what()).find(scenario.expected_error),
                std::string::npos);
    }
    pam_request_written.wait();
    shutdown(connection.fd_, SHUT_RDWR);
    director.join();
    close(connection.fd_);
    connection.fd_ = -1;
  }
}

TEST(DirectorConnection, RejectsCertificateAuthenticatedTlsForPam)
{
  ScopedSigpipeIgnore ignore_sigpipe;
  struct Listener {
    int fd{-1};
    ~Listener()
    {
      if (fd >= 0) { close(fd); }
    }
  } listener{socket(AF_INET, SOCK_STREAM, 0)};
  ASSERT_GE(listener.fd, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ASSERT_EQ(
      bind(listener.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)),
      0);
  socklen_t address_size = sizeof(address);
  ASSERT_EQ(getsockname(listener.fd, reinterpret_cast<sockaddr*>(&address),
                        &address_size),
            0);
  ASSERT_EQ(listen(listener.fd, 1), 0);

  const std::string certificate = std::string(WEBUI_PROXY_TEST_TLS_DIR)
                                  + "/bareos-dir.bareos.org-cert.pem";
  const std::string private_key = std::string(WEBUI_PROXY_TEST_TLS_DIR)
                                  + "/bareos-dir.bareos.org-key.pem";
  std::latch client_disconnected{1};
  std::thread director([listener_fd = listener.fd, certificate, private_key,
                        &client_disconnected]() {
    const int peer = accept(listener_fd, nullptr, nullptr);
    if (peer < 0) {
      ADD_FAILURE() << "could not accept TLS test connection";
      return;
    }

    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(
        SSL_CTX_new(TLS_server_method()), SSL_CTX_free);
    if (!context
        || SSL_CTX_set_min_proto_version(context.get(), TLS1_3_VERSION) != 1
        || SSL_CTX_set_max_proto_version(context.get(), TLS1_3_VERSION) != 1
        || SSL_CTX_use_certificate_chain_file(context.get(),
                                              certificate.c_str())
               != 1
        || SSL_CTX_use_PrivateKey_file(context.get(), private_key.c_str(),
                                       SSL_FILETYPE_PEM)
               != 1
        || SSL_CTX_check_private_key(context.get()) != 1) {
      ADD_FAILURE() << "could not configure certificate-authenticated TLS";
      close(peer);
      return;
    }

    std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()),
                                                  SSL_free);
    if (!ssl || SSL_set_fd(ssl.get(), peer) != 1
        || SSL_accept(ssl.get()) != 1) {
      ADD_FAILURE() << "could not complete certificate-authenticated TLS";
    } else {
      AcknowledgeTlsQuit(ssl.get());
    }
    client_disconnected.wait();
    close(peer);
  });

  DirectorConfig cfg;
  cfg.host = "127.0.0.1";
  cfg.port = ntohs(address.sin_port);
  cfg.username = "pam-console";
  cfg.password = "console-secret";
  cfg.pam_credentials = PamCredentials{"pam-user", "pam-secret"};
  bool rejected_non_psk = false;
  try {
    auto connection = DirectorConnection::Connect(cfg);
    ADD_FAILURE() << "certificate-authenticated TLS was accepted as PSK";
  } catch (const DirectorAuthenticationError& error) {
    EXPECT_NE(std::string(error.what())
                  .find("configured PSK was not "
                        "negotiated"),
              std::string::npos);
    rejected_non_psk = true;
  } catch (const std::exception& error) {
    ADD_FAILURE() << "unexpected TLS failure: " << error.what();
  }
  EXPECT_TRUE(rejected_non_psk);

  client_disconnected.count_down();
  director.join();
}

TEST(DirectorConnection, NegotiatesConfiguredPskAcrossTlsVersions)
{
  ScopedSigpipeIgnore ignore_sigpipe;
  for (const int version : {TLS1_2_VERSION, TLS1_3_VERSION}) {
    for (const bool correct_password : {true, false}) {
      SCOPED_TRACE(version);
      SCOPED_TRACE(correct_password);
      int sockets[2] = {-1, -1};
      ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
      std::latch client_disconnected{1};
      std::thread director([peer = sockets[1], version, correct_password,
                            &client_disconnected]() {
        std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(
            SSL_CTX_new(TLS_server_method()), SSL_CTX_free);
        if (!context
            || SSL_CTX_set_min_proto_version(context.get(), version) != 1
            || SSL_CTX_set_max_proto_version(context.get(), version) != 1
            || SSL_CTX_set_cipher_list(context.get(), "PSK") != 1) {
          ADD_FAILURE() << "could not configure TLS-PSK test server";
          close(peer);
          return;
        }
        SSL_CTX_set_psk_server_callback(context.get(), TestPskServerCallback);
        std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()),
                                                      SSL_free);
        if (!ssl || SSL_set_fd(ssl.get(), peer) != 1) {
          ADD_FAILURE() << "could not create TLS-PSK test session";
          close(peer);
          return;
        }
        const bool accepted = SSL_accept(ssl.get()) == 1;
        EXPECT_EQ(accepted, correct_password);
        if (accepted) { AcknowledgeTlsQuit(ssl.get()); }
        client_disconnected.wait();
        close(peer);
      });

      DirectorConnection connection;
      connection.fd_ = sockets[0];
      connection.tls_psk_identity_
          = GetTlsPskIdentityForDirector("pam-console");
      connection.tls_psk_secret_
          = MakeCramMd5Key(correct_password ? "console-secret" : "wrong");
      DirectorConfig cfg;
      cfg.host = "localhost";
      if (correct_password) {
        EXPECT_NO_THROW(connection.ConnectTlsPsk(cfg));
        if (connection.tls_psk_active_) {
          EXPECT_EQ(SSL_version(connection.ssl_), version);
        }
      } else {
        EXPECT_THROW(connection.ConnectTlsPsk(cfg),
                     DirectorAuthenticationError);
        EXPECT_FALSE(connection.tls_psk_active_);
      }
      connection.Disconnect();
      client_disconnected.count_down();
      director.join();
    }
  }
}

TEST(DirectorConnection, RejectsPamLoginWhenConsoleDoesNotRequirePam)
{
  const std::string separator(1, AsciiControlCharacters::RecordSeparator());
  for (const std::string& welcome :
       std::vector<std::string>{std::string("1000") + separator + "OK",
                                std::string("10001") + separator + "wrong",
                                "invalid 1000", "1000invalid"}) {
    int sockets[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    WriteFrame(sockets[1], welcome);
    close(sockets[1]);
    DirectorConnection connection;
    connection.fd_ = sockets[0];
    connection.tls_psk_active_ = true;
    try {
      connection.AuthenticateViaPam(PamCredentials{"pam-user", "pam-secret"});
      ADD_FAILURE()
          << "PAM authentication should fail when PAM is not requested";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(dynamic_cast<const PamAuthenticationError*>(&error), nullptr);
      if (welcome.find(separator) != std::string::npos) {
        EXPECT_STREQ(
            error.what(),
            "Director: PAM authentication failed: Console did not request "
            "PAM");
      } else {
        EXPECT_NE(std::string(error.what())
                      .find("invalid authentication response ID"),
                  std::string::npos);
      }
    }
    close(connection.fd_);
    connection.fd_ = -1;
  }
}

TEST(DirectorConnection, ExplainsInvalidAuthenticationResponseFormat)
{
  const std::string separator(1, AsciiControlCharacters::RecordSeparator());
  for (const std::string& response : std::vector<std::string>{
           "1000 private-detail", "1000\nprivate-detail",
           std::string("1000\0private-detail", 19), "1000", separator,
           "-1" + separator, "4294967296" + separator, "1000bad" + separator,
           ""}) {
    int sockets[2] = {-1, -1};
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
    DirectorConnection connection;
    connection.fd_ = sockets[0];
    DirectorConfig cfg;
    cfg.json_mode = false;
    WriteFrame(sockets[1], response);
    WriteFrame(sockets[1], std::string("1002") + separator + "info");
    try {
      connection.FinishAuthenticationWithoutPam(cfg);
      ADD_FAILURE() << "expected an invalid authentication response";
    } catch (const std::runtime_error& error) {
      const std::string message = error.what();
      EXPECT_NE(message.find("unsigned 32-bit decimal ID"), std::string::npos);
      EXPECT_NE(message.find("followed by a record separator"),
                std::string::npos);
      EXPECT_EQ(message.find("space, newline"), std::string::npos);
      EXPECT_EQ(message.find("private-detail"), std::string::npos);
    }
    close(sockets[1]);
    close(connection.fd_);
    connection.fd_ = -1;
  }
}

TEST(DirectorConnection, AcceptsRecordSeparatedAuthenticationResponses)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
  DirectorConnection connection;
  connection.fd_ = sockets[0];
  DirectorConfig cfg;
  cfg.json_mode = false;
  const std::string separator(1, AsciiControlCharacters::RecordSeparator());
  WriteFrame(sockets[1], std::string("1000") + separator);
  WriteFrame(sockets[1], std::string("1002") + separator + "info");
  EXPECT_NO_THROW(connection.FinishAuthenticationWithoutPam(cfg));
  close(sockets[1]);
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, KeepsRestoreTreePromptDataWithSameCommand)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  DirectorConnection connection;
  connection.fd_ = sockets[0];
  connection.json_mode_ = false;

  std::thread director([peer = sockets[1]]() {
    int32_t header = 0;
    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));

    const auto payload_size = static_cast<size_t>(ntohl(header));
    std::string payload(payload_size, '\0');
    ASSERT_EQ(read(peer, payload.data(), payload.size()),
              static_cast<ssize_t>(payload.size()));
    EXPECT_EQ(payload, "find *\n");

    WriteFrame(peer, "selection ready\n");
    WriteSignal(peer, BNET_START_RTREE);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    WriteFrame(peer, "cwd is: /\n$ ");
    WriteSignal(peer, BNET_SUB_PROMPT);
    close(peer);
  });

  const auto result = connection.Call("find *");

  EXPECT_EQ(result.text, "selection ready\ncwd is: /\n$ ");
  EXPECT_EQ(result.prompt, DirectorPrompt::Sub);

  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, StreamsChunksWithoutAccumulatingInCallStreamed)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  DirectorConnection connection;
  connection.fd_ = sockets[0];
  connection.json_mode_ = false;

  std::thread director([peer = sockets[1]]() {
    int32_t header = 0;
    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));

    const auto payload_size = static_cast<size_t>(ntohl(header));
    std::string payload(payload_size, '\0');
    ASSERT_EQ(read(peer, payload.data(), payload.size()),
              static_cast<ssize_t>(payload.size()));
    EXPECT_EQ(payload, "status dir\n");

    WriteFrame(peer, "first chunk\n");
    WriteFrame(peer, "second chunk\n");
    WriteSignal(peer, BNET_MAIN_PROMPT);
    close(peer);
  });

  std::string streamed;
  const auto prompt = connection.CallStreamed(
      "status dir", [&](std::string_view chunk) { streamed.append(chunk); });

  EXPECT_EQ(streamed, "first chunk\nsecond chunk\n");
  EXPECT_EQ(prompt, DirectorPrompt::Main);

  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, UsesCompatibleDirectorIdentityResponse)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  DirectorConnection connection;
  connection.fd_ = sockets[0];

  DirectorConfig cfg;
  cfg.username = "admin";
  cfg.password = "secret";
  cfg.json_mode = false;

  std::thread director([peer = sockets[1], cfg]() {
    if (!CompleteCramMd5Handshake(peer, cfg)) {
      close(peer);
      return;
    }

    const std::string separator(1, AsciiControlCharacters::RecordSeparator());
    WriteFrame(peer, std::string("1000") + separator
                         + "OK: bareos-dir Version: 26.0.0\n");
    WriteFrame(peer, std::string("1002") + separator + "additional info\n");
    WriteSignal(peer, BNET_EOD);
    close(peer);
  });

  EXPECT_NO_THROW(connection.Authenticate(cfg));

  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}

TEST(DirectorConnection, RejectsUnexpectedPostAuthInfoFrame)
{
  int sockets[2] = {-1, -1};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);

  DirectorConnection connection;
  connection.fd_ = sockets[0];

  DirectorConfig cfg;
  cfg.username = "admin";
  cfg.password = "secret";
  cfg.json_mode = false;

  std::thread director([peer = sockets[1], cfg]() {
    int32_t header = 0;

    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));
    const auto hello_size = static_cast<size_t>(ntohl(header));
    std::string hello(hello_size, '\0');
    ASSERT_EQ(read(peer, hello.data(), hello.size()),
              static_cast<ssize_t>(hello.size()));

    WriteFrame(peer, "auth cram-md5 <director-challenge> ssl=0\n");

    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));
    const auto response_size = static_cast<size_t>(ntohl(header));
    std::string response(response_size, '\0');
    ASSERT_EQ(read(peer, response.data(), response.size()),
              static_cast<ssize_t>(response.size()));

    const std::string key = MakeCramMd5Key(cfg.password);
    auto expected_client_hmac = HmacMd5Digest(key, "<director-challenge>");
    ASSERT_EQ(expected_client_hmac.size(), 16U);
    EXPECT_EQ(response, BareosBase64Encode(expected_client_hmac.data(),
                                           expected_client_hmac.size()));

    WriteFrame(peer, "1000 OK auth\n");

    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));
    const auto challenge_size = static_cast<size_t>(ntohl(header));
    std::string challenge_msg(challenge_size, '\0');
    ASSERT_EQ(read(peer, challenge_msg.data(), challenge_msg.size()),
              static_cast<ssize_t>(challenge_msg.size()));

    const std::string prefix = "auth cram-md5c ";
    const auto challenge_begin = challenge_msg.find(prefix);
    ASSERT_NE(challenge_begin, std::string::npos);
    const auto challenge_end = challenge_msg.find(" ssl=", challenge_begin);
    ASSERT_NE(challenge_end, std::string::npos);
    const std::string challenge = challenge_msg.substr(
        challenge_begin + prefix.size(),
        challenge_end - (challenge_begin + prefix.size()));

    auto expected_director_hmac = HmacMd5Digest(key, challenge);
    ASSERT_EQ(expected_director_hmac.size(), 16U);
    WriteFrame(peer, BareosBase64Encode(expected_director_hmac.data(),
                                        expected_director_hmac.size()));

    ASSERT_EQ(read(peer, &header, sizeof(header)), sizeof(header));
    const auto auth_ok_size = static_cast<size_t>(ntohl(header));
    std::string auth_ok(auth_ok_size, '\0');
    ASSERT_EQ(read(peer, auth_ok.data(), auth_ok.size()),
              static_cast<ssize_t>(auth_ok.size()));
    EXPECT_EQ(auth_ok, "1000 OK auth\n");

    const std::string separator(1, AsciiControlCharacters::RecordSeparator());
    WriteFrame(peer, std::string("1000") + separator
                         + "OK: bareos-dir Version: 26.0.0\n");
    WriteFrame(peer,
               std::string("1999") + separator + "unexpected trailing frame\n");
    close(peer);
  });

  try {
    connection.Authenticate(cfg);
    FAIL() << "expected Authenticate to fail";
  } catch (const std::runtime_error& error) {
    const std::string message = error.what();
    EXPECT_NE(message.find("expected info message (ID 1002), received ID 1999"),
              std::string::npos);
    EXPECT_EQ(message.find("unexpected trailing frame"), std::string::npos);
  }

  director.join();
  close(connection.fd_);
  connection.fd_ = -1;
}
