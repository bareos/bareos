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
   along with this program; if not, write to the Free Software Foundation,
   Inc., 51 Franklin Street, Fifth Floor, Boston, MA
   02110-1301, USA.
*/

#include "http_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <future>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>

namespace {

uint16_t ReserveLoopbackPort()
{
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) { throw std::runtime_error("socket() failed"); }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
    close(fd);
    throw std::runtime_error("bind() failed");
  }

  socklen_t address_size = sizeof(address);
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &address_size)
      < 0) {
    close(fd);
    throw std::runtime_error("getsockname() failed");
  }
  close(fd);
  return ntohs(address.sin_port);
}

int ConnectToLoopback(uint16_t port)
{
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = htons(port);

  for (int attempt = 0; attempt < 100; ++attempt) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { throw std::runtime_error("socket() failed"); }
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address))
        == 0) {
      timeval timeout{1, 0};
      setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
      return fd;
    }
    close(fd);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  throw std::runtime_error("HTTP server did not start listening");
}

class RunningHttpServer {
 public:
  explicit RunningHttpServer(WsHandler handler = {})
      : port_(ReserveLoopbackPort())
      , thread_([this, handler = std::move(handler)] {
        try {
          RunHttpServer(
              "127.0.0.1", port_, "expected-token",
              [this, &handler](int fd, bool loopback, std::string headers,
                               std::string pending) {
                handler_called_ = true;
                if (handler) {
                  handler(fd, loopback, std::move(headers), std::move(pending));
                }
              });
        } catch (...) {
          error_ = std::current_exception();
        }
      })
  {
  }

  ~RunningHttpServer() { Shutdown(); }

  int Connect() { return ConnectToLoopback(port_); }

  void Stop()
  {
    Shutdown();
    if (error_) { std::rethrow_exception(error_); }
  }

  bool handler_called() const { return handler_called_; }
  uint16_t port() const { return port_; }

 private:
  void Shutdown()
  {
    if (thread_.joinable()) {
      RequestHttpServerShutdown();
      thread_.join();
    }
  }

  uint16_t port_;
  std::atomic_bool handler_called_{false};
  std::exception_ptr error_;
  std::thread thread_;
};

class RunningSetupCli {
 public:
  explicit RunningSetupCli(uint16_t port)
  {
    int output[2];
    if (pipe(output) < 0) { throw std::runtime_error("pipe() failed"); }
    const auto port_string = std::to_string(port);
    pid_ = fork();
    if (pid_ < 0) {
      close(output[0]);
      close(output[1]);
      throw std::runtime_error("fork() failed");
    }
    if (pid_ == 0) {
      close(output[0]);
      if (dup2(output[1], STDOUT_FILENO) < 0
          || dup2(output[1], STDERR_FILENO) < 0) {
        _exit(127);
      }
      close(output[1]);
      execl(BAREOS_SETUP_TEST_EXECUTABLE, "bareos-setup", "--dry",
            "--no-browser", "--listen", "127.0.0.1", "--port",
            port_string.c_str(), static_cast<char*>(nullptr));
      _exit(127);
    }
    close(output[1]);
    output_ = output[0];
  }

  ~RunningSetupCli()
  {
    close(output_);
    kill(pid_, SIGTERM);
    while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
  }

  std::string ReadStartup()
  {
    std::string text;
    const auto deadline
        = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      pollfd descriptor{output_, POLLIN, 0};
      const auto remaining
          = std::chrono::duration_cast<std::chrono::milliseconds>(
              deadline - std::chrono::steady_clock::now());
      const int ready
          = poll(&descriptor, 1, static_cast<int>(remaining.count()));
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) break;
      char buffer[1024];
      const auto count = read(output_, buffer, sizeof(buffer));
      if (count <= 0) break;
      text.append(buffer, static_cast<size_t>(count));
      const auto url = text.find("/?token=");
      if (url != std::string::npos && text.find('\n', url) != std::string::npos)
        break;
    }
    return text;
  }

 private:
  pid_t pid_;
  int output_;
};

void WriteAll(int fd, std::string_view data)
{
  size_t written = 0;
  while (written < data.size()) {
    const auto result
        = send(fd, data.data() + written, data.size() - written, MSG_NOSIGNAL);
    if (result <= 0) { throw std::runtime_error("send() failed"); }
    written += static_cast<size_t>(result);
  }
}

}  // namespace

TEST(BareosSetupCli, DryRunWebModeServesTheAdvertisedUrl)
{
  const auto port = ReserveLoopbackPort();
  RunningSetupCli process(port);
  const auto startup = process.ReadStartup();
  const std::string prefix
      = "http://127.0.0.1:" + std::to_string(port) + "/?token=";
  const auto url = startup.find(prefix);
  ASSERT_NE(url, std::string::npos) << startup;
  const auto token_begin = url + prefix.size();
  const auto token_end = startup.find('\n', token_begin);
  ASSERT_NE(token_end, std::string::npos) << startup;
  const auto token = startup.substr(token_begin, token_end - token_begin);
  ASSERT_FALSE(token.empty());

  const auto request = [&](const std::string& path) {
    const int client = ConnectToLoopback(port);
    WriteAll(client, "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    std::string response;
    char buffer[1024];
    ssize_t received;
    while ((received = recv(client, buffer, sizeof(buffer), 0)) > 0) {
      response.append(buffer, static_cast<size_t>(received));
    }
    close(client);
    if (received < 0) { throw std::runtime_error("recv() failed"); }
    return response;
  };
  const auto index = request("/?token=" + token);
  EXPECT_TRUE(index.starts_with("HTTP/1.1 200 OK\r\n"));
  EXPECT_NE(index.find("Content-Type: text/html; charset=utf-8\r\n"),
            std::string::npos);
  EXPECT_NE(index.find("Content-Encoding: gzip\r\n"), std::string::npos);
  EXPECT_TRUE(request("/ws?token=" + token).starts_with("HTTP/1.1 200 OK\r\n"));
}

TEST(BareosSetupHttpServer, RejectsWebSocketUpgradeWithInvalidToken)
{
  RunningHttpServer server;
  const int client = server.Connect();
  ASSERT_GE(client, 0);

  const std::string origin
      = "http://127.0.0.1:" + std::to_string(server.port());
  const std::string request
      = "GET /ws?token=wrong HTTP/1.1\r\n"
        "Host: 127.0.0.1:"
        + std::to_string(server.port())
        + "\r\nOrigin: " + origin
        + "\r\nUpgrade: websocket\r\n"
          "Connection: Upgrade\r\n"
          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
          "Sec-WebSocket-Version: 13\r\n\r\n";
  WriteAll(client, request);

  char response[512]{};
  const auto received = recv(client, response, sizeof(response), 0);
  EXPECT_GT(received, 0);
  EXPECT_NE(std::string(response, static_cast<size_t>(received))
                .find("HTTP/1.1 403 Forbidden"),
            std::string::npos);
  close(client);

  server.Stop();
  EXPECT_FALSE(server.handler_called());
}

TEST(BareosSetupHttpServer, WebSocketUpgradeRequiresMatchingOrigin)
{
  RunningHttpServer server([](int fd, bool, std::string, std::string) {
    WriteAll(fd, "HTTP/1.1 200 OK\r\n\r\n");
  });
  const std::string port = std::to_string(server.port());
  for (const auto& [host, origin, allowed] :
       {std::tuple{std::string{"127.0.0.1:"} + port,
                   std::string{"http://127.0.0.1:"} + port, true},
        std::tuple{std::string{"localhost:"} + port,
                   std::string{"http://localhost:"} + port, true},
        std::tuple{std::string{"[::1]:"} + port,
                   std::string{"http://[::1]:"} + port, true},
        std::tuple{std::string{"192.168.1.5:"} + port,
                   std::string{"http://192.168.1.5:"} + port, true},
        std::tuple{std::string{"localhost:"} + port,
                   std::string{"https://localhost:"} + port, false},
        std::tuple{std::string{"localhost:"} + port,
                   std::string{"http://localhost:"} + port + "0", false},
        std::tuple{std::string{"localhost:"} + port, std::string{}, false},
        std::tuple{std::string{}, std::string{"http://localhost:"} + port,
                   false}}) {
    const int client = server.Connect();
    ASSERT_GE(client, 0);
    WriteAll(client, "GET /ws?token=expected-token HTTP/1.1\r\nHost: " + host
                         + "\r\nOrigin: " + origin
                         + "\r\nUpgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                           "Sec-WebSocket-Version: 13\r\n\r\n");
    char response[512]{};
    const auto received = recv(client, response, sizeof(response), 0);
    close(client);
    ASSERT_GT(received, 0);
    EXPECT_TRUE(std::string_view(response, static_cast<size_t>(received))
                    .starts_with(allowed ? "HTTP/1.1 200 OK"
                                         : "HTTP/1.1 403 Forbidden"))
        << "host=" << host << " origin=" << origin;
  }
  server.Stop();
}

TEST(BareosSetupHttpServer, ShutdownWakesAndJoinsConnectionWorkers)
{
  std::promise<void> idle_started;
  std::promise<void> close_requested;
  auto idle_ready = idle_started.get_future();
  auto close_ready = close_requested.get_future();
  std::atomic_int calls{0};
  std::atomic_bool idle_finished{false};
  std::atomic_bool shutdown_observed{false};
  std::atomic_bool response_sent{false};
  RunningHttpServer server([&](int fd, bool, std::string, std::string) {
    if (calls.fetch_add(1) == 0) {
      idle_started.set_value();
      char byte;
      (void)recv(fd, &byte, 1, 0);
      shutdown_observed = HttpServerShutdownRequested();
      response_sent = send(fd, "x", 1, MSG_NOSIGNAL) == 1;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      idle_finished = true;
    } else {
      RequestHttpServerShutdown();
      close_requested.set_value();
    }
  });
  const auto upgrade = [&](int fd) {
    const auto host = "127.0.0.1:" + std::to_string(server.port());
    WriteAll(fd, "GET /ws?token=expected-token HTTP/1.1\r\nHost: " + host
                     + "\r\nOrigin: http://" + host
                     + "\r\nUpgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                       "Sec-WebSocket-Version: 13\r\n\r\n");
  };
  const int idle_client = server.Connect();
  std::promise<void> cancel_watchdog;
  auto cancel_watchdog_future = cancel_watchdog.get_future();
  std::atomic_bool watchdog_fired{false};
  std::jthread watchdog(
      [idle_client, &watchdog_fired,
       cancel_watchdog_future = std::move(cancel_watchdog_future)]() mutable {
        if (cancel_watchdog_future.wait_for(std::chrono::seconds(2))
            == std::future_status::timeout) {
          watchdog_fired = true;
          shutdown(idle_client, SHUT_RDWR);
        }
      });
  upgrade(idle_client);
  ASSERT_EQ(idle_ready.wait_for(std::chrono::seconds(1)),
            std::future_status::ready);
  EXPECT_FALSE(HttpServerShutdownRequested());
  const int closing_client = server.Connect();
  upgrade(closing_client);
  ASSERT_EQ(close_ready.wait_for(std::chrono::seconds(1)),
            std::future_status::ready);
  server.Stop();
  cancel_watchdog.set_value();
  watchdog.join();
  EXPECT_TRUE(idle_finished);
  EXPECT_TRUE(shutdown_observed);
  EXPECT_TRUE(response_sent);
  EXPECT_FALSE(watchdog_fired);
  char response = '\0';
  EXPECT_EQ(recv(idle_client, &response, 1, 0), 1);
  EXPECT_EQ(response, 'x');
  close(closing_client);
  close(idle_client);
}

TEST(BareosSetupHttpServer, ReportsTokenValidityWithoutWebSocketUpgrade)
{
  RunningHttpServer server;
  for (const auto& [query, status] :
       {std::pair{"", "403 Forbidden"},
        std::pair{"?token=wrong", "403 Forbidden"},
        std::pair{"?not-token=expected-token", "403 Forbidden"},
        std::pair{"?token=expected-token-extra", "403 Forbidden"},
        std::pair{"?other=x&token=expected%2Dtoken&tail=y", "200 OK"},
        std::pair{"?token=wrong&token=expected-token", "200 OK"},
        std::pair{"?token=expected-token", "200 OK"}}) {
    const int client = server.Connect();
    ASSERT_GE(client, 0);
    WriteAll(client, "GET /ws" + std::string(query)
                         + " HTTP/1.1\r\nHost: 127.0.0.1:"
                         + std::to_string(server.port()) + "\r\n\r\n");
    char response[512]{};
    const auto received = recv(client, response, sizeof(response), 0);
    close(client);
    ASSERT_GT(received, 0);
    EXPECT_NE(std::string(response, static_cast<size_t>(received))
                  .find("HTTP/1.1 " + std::string(status)),
              std::string::npos);
  }
  server.Stop();
  EXPECT_FALSE(server.handler_called());
}

TEST(BareosSetupHttpServer, ServesEmbeddedIndex)
{
  RunningHttpServer server;
  const int client = server.Connect();
  ASSERT_GE(client, 0);
  WriteAll(client, "GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n");

  std::string response;
  char buffer[1024];
  ssize_t received;
  while ((received = recv(client, buffer, sizeof(buffer), 0)) > 0) {
    response.append(buffer, static_cast<size_t>(received));
  }
  close(client);
  server.Stop();

  ASSERT_EQ(received, 0);
  EXPECT_TRUE(response.starts_with("HTTP/1.1 200 OK\r\n"));
  EXPECT_NE(response.find("Content-Type: text/html; charset=utf-8\r\n"),
            std::string::npos);
  EXPECT_NE(response.find("Content-Encoding: gzip\r\n"), std::string::npos);
  const auto body = response.find("\r\n\r\n");
  ASSERT_NE(body, std::string::npos);
  ASSERT_GE(response.size() - body - 4, 2);
  EXPECT_EQ(response.substr(body + 4, 2), "\x1f\x8b");
  EXPECT_FALSE(server.handler_called());
}
