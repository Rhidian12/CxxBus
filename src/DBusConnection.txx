// MIT License
//
// Copyright (c) 2026 Rhidian De Wit
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <asm-generic/socket.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/as_tuple.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/detail/impl/socket_ops.ipp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/experimental/channel.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>
#include <boost/signals2/connection.hpp>
#include <boost/system/detail/error_code.hpp>
#include <boost/system/system_error.hpp>
#include <cerrno>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>

#include "DBus.h"
#include "DBusConnection.h"
#include "DBusHelpers.h"
#include "DBusMatchRule.h"
#include "DBusMessage.h"
#include "DBusNameCache.h"
#include "DBusServer.h"
#include "DBusTypes.h"
#include "IncomingDBusMessage.h"
#include "Log.h"

namespace cxxbus
{
  using namespace std::chrono_literals;

#ifndef CXX_BUS_EXIT_IF_EXPIRED
#define CXX_BUS_EXIT_IF_EXPIRED(var) \
  if ((var).expired())               \
  {                                  \
    co_return;                       \
  }
#endif  // CXX_BUS_EXIT_IF_EXPIRED

  inline void IOThread(std::shared_ptr<boost::asio::io_context> ioContext)
  {
    ioContext->run();
  }

  template <typename T>
  T WaitOnAsyncWork(boost::asio::strand<typename boost::asio::io_context::executor_type>& strand,
                    std::function<boost::asio::awaitable<T>()> work)
  {
    std::promise<T> promise;
    std::future<T> future = promise.get_future();

    if constexpr (!std::is_void_v<T>)
    {
      boost::asio::co_spawn(strand, work(),
                            [&promise](std::exception_ptr ptr, T res)
                            {
                              if (ptr)
                              {
                                promise.set_exception(ptr);
                              }
                              else
                              {
                                promise.set_value(std::move(res));
                              }
                            });
    }
    else
    {
      boost::asio::co_spawn(strand, work(),
                            [&promise](std::exception_ptr ptr)
                            {
                              if (ptr)
                              {
                                promise.set_exception(ptr);
                              }
                              else
                              {
                                promise.set_value();
                              }
                            });
    }

    future.wait();

    return future.get();
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>>
  DBusConnectionImpl<SingleThreaded>::ConnectToBus(boost::asio::io_context& userIOContext, BusType busType,
                                                   DBusConnectionOptions options /* = {} */)
  {
    std::shared_ptr<DBusConnectionImpl> conn{new DBusConnectionImpl(userIOContext)};

    if constexpr (SingleThreaded)
    {
      co_await conn->Connect(busType, std::move(options), std::nullopt);
    }
    else
    {
      co_await boost::asio::co_spawn(conn->m_state->activeContext,
                                     conn->Connect(busType, std::move(options), std::nullopt),
                                     boost::asio::use_awaitable);
    }

    co_return conn;
  }

  template <bool SingleThreaded>
  std::shared_ptr<DBusConnectionImpl<SingleThreaded>> DBusConnectionImpl<SingleThreaded>::ConnectToBusDetached(
      boost::asio::io_context& userIOContext, BusType busType,
      std::function<boost::asio::awaitable<void>()> onConnectedCallback, DBusConnectionOptions options /* = {} */)
  {
    std::shared_ptr<DBusConnectionImpl> conn{new DBusConnectionImpl(userIOContext)};

    boost::asio::co_spawn(conn->m_state->activeContext, conn->Connect(busType, std::move(options), std::nullopt),
                          [&userIOContext, cb = std::move(onConnectedCallback)](std::exception_ptr e)
                          {
                            if (e)
                            {
                              std::rethrow_exception(e);
                            }

                            if (cb)
                            {
                              boost::asio::co_spawn(userIOContext, std::move(cb), boost::asio::detached);
                            }
                          });

    return conn;
  }

  template <bool SingleThreaded>
  std::shared_ptr<DBusConnectionImpl<SingleThreaded>> DBusConnectionImpl<SingleThreaded>::ConnectToBusSync(
      boost::asio::io_context& ioService, BusType busType, DBusConnectionOptions options /* = {} */)
  {
    std::shared_ptr<DBusConnectionImpl> conn{new DBusConnectionImpl(ioService)};
    WaitOnAsyncWork<void>(*conn->m_state->strand,
                          [conn, busType, options = std::move(options)]() -> boost::asio::awaitable<void>
                          { return conn->Connect(busType, std::move(options), std::nullopt); });

    return conn;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>>
  DBusConnectionImpl<SingleThreaded>::CreateServer(boost::asio::io_context& ioContext,
                                                   boost::asio::local::stream_protocol::socket socket)
  {
    LOG_DEBUG(LOGGER, "Creating DBusConn for Server");
    std::shared_ptr<DBusConnectionImpl> conn{new DBusConnectionImpl(ioContext, std::move(socket))};

    // This is a server, so we don't have to explicitly connect
    // We do have to receive the authentication flow from our client
    LOG_DEBUG(LOGGER, "Ready to receive DBus Authentication flow");
    co_await conn->ReceiveDBusAuthImpl();

    conn->m_state->connectionReady = true;

    // Now that we're authenticated we must start the read loop
    LOG_DEBUG(LOGGER, "Starting Server's ReadLoop");
    boost::asio::co_spawn(conn->m_state->activeContext, conn->ReadLoop(), boost::asio::detached);

    co_return conn;
  }

  template <bool SingleThreaded>
  std::unique_ptr<DBusServer<SingleThreaded>> DBusConnectionImpl<SingleThreaded>::Listen(
      boost::asio::io_context& ioContext, std::string const& directory)
  {
    if (!IsAddressListenable(directory))
    {
      LOG_ERROR(LOGGER, "Can only spawn a server on a *listenable* address. '{}' is not a valid listenable address.");
      throw InvalidAddressError{directory + " is not a valid address"};
    }

    // DBusServer sets up an acceptor in its constructor which will be listening to connections
    return std::make_unique<DBusServer<SingleThreaded>>(ioContext, directory);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>>
  DBusConnectionImpl<SingleThreaded>::ConnectP2P(boost::asio::io_context& userIOContext, std::string address,
                                                 DBusConnectionOptions options /* = {} */)
  {
    std::shared_ptr<DBusConnectionImpl> conn{new DBusConnectionImpl(userIOContext)};

    if constexpr (SingleThreaded)
    {
      co_await conn->Connect(std::nullopt, std::move(options), std::move(address));
    }
    else
    {
      co_await boost::asio::co_spawn(conn->m_state->activeContext,
                                     conn->Connect(std::nullopt, std::move(options), std::move(address)),
                                     boost::asio::use_awaitable);
    }

    co_return conn;
  }

  template <bool SingleThreaded>
  DBusConnectionImpl<SingleThreaded>::DBusConnectionImpl(boost::asio::io_context& ioService)
    : m_state()
    , m_userIOContext(ioService)
  {
    std::shared_ptr<boost::asio::io_context> ioContext{std::make_shared<boost::asio::io_context>()};
    boost::asio::any_io_executor activeContext{m_userIOContext.get_executor()};

    std::unique_ptr<boost::asio::strand<typename boost::asio::io_context::executor_type>> strand;
    if constexpr (!SingleThreaded)
    {
      strand = std::make_unique<boost::asio::strand<typename boost::asio::io_context::executor_type>>(
          ioContext->get_executor());
      activeContext = *strand;
    }

    m_state = std::shared_ptr<InternalState>(new InternalState{
        .ioContext = ioContext,
        .replyChannels = {},
        .fallbackReplyChannels = {},
        .onIncomingSignal = {},
        .messageFilters = {},
        .messageFilterID = 0,
        .onDisconnected = {},
        .connectionReady = false,
        .connectionCompleted = boost::asio::experimental::channel<void(boost::system::error_code)>{activeContext},
        .nrOfWaiters = 0,
        .strand = std::move(strand),
        .socket = boost::asio::local::stream_protocol::socket(activeContext),
        .uniqueConnection = std::nullopt,
        .serial = 1,
        .matchRules = {},
        .nameCache = std::make_shared<DBusNameCache<SingleThreaded>>(*this),
        .objectPathHandlers = {},
        .mutex = {},
        .workGuard = nullptr,
        .ioThread = nullptr,
        .activeContext = activeContext,
        .shouldQuit = false,
        .readLoopFinished = boost::asio::experimental::channel<void(boost::system::error_code)>{activeContext}});

    if constexpr (!SingleThreaded)
    {
      m_state->workGuard =
          std::make_unique<boost::asio::executor_work_guard<typename boost::asio::io_context::executor_type>>(
              boost::asio::make_work_guard(*ioContext));
      m_state->ioThread = std::make_shared<std::thread>(&IOThread, ioContext);
    }

    for (int i{}; i < CXXBUS_MAX_CONCURRENT_MESSAGES; ++i)
    {
      m_state->replyChannels.emplace_back(
          boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>{
              m_state->activeContext, 1},
          0, true);
    }
  }

  template <bool SingleThreaded>
  DBusConnectionImpl<SingleThreaded>::DBusConnectionImpl(boost::asio::io_context& ioService,
                                                         boost::asio::local::stream_protocol::socket socket)
    : m_state()
    , m_userIOContext(ioService)
  {
    std::shared_ptr<boost::asio::io_context> ioContext{std::make_shared<boost::asio::io_context>()};
    boost::asio::any_io_executor activeContext{m_userIOContext.get_executor()};

    std::unique_ptr<boost::asio::strand<typename boost::asio::io_context::executor_type>> strand;
    if constexpr (!SingleThreaded)
    {
      strand = std::make_unique<boost::asio::strand<typename boost::asio::io_context::executor_type>>(
          ioContext->get_executor());
      activeContext = *strand;
    }

    m_state = std::shared_ptr<InternalState>(new InternalState{
        .ioContext = ioContext,
        .replyChannels = {},
        .fallbackReplyChannels = {},
        .onIncomingSignal = {},
        .messageFilters = {},
        .messageFilterID = 0,
        .onDisconnected = {},
        .connectionReady = false,
        .connectionCompleted = boost::asio::experimental::channel<void(boost::system::error_code)>{activeContext},
        .nrOfWaiters = 0,
        .strand = std::move(strand),
        .socket = boost::asio::local::stream_protocol::socket{activeContext, boost::asio::local::stream_protocol(),
                                                              socket.release()},
        .uniqueConnection = std::nullopt,
        .serial = 1,
        .matchRules = {},
        .nameCache = std::make_shared<DBusNameCache<SingleThreaded>>(*this),
        .objectPathHandlers = {},
        .mutex = {},
        .workGuard = nullptr,
        .ioThread = nullptr,
        .activeContext = activeContext,
        .shouldQuit = false,
        .readLoopFinished = boost::asio::experimental::channel<void(boost::system::error_code)>{activeContext}});

    if constexpr (!SingleThreaded)
    {
      m_state->workGuard =
          std::make_unique<boost::asio::executor_work_guard<typename boost::asio::io_context::executor_type>>(
              boost::asio::make_work_guard(*ioContext));
      m_state->ioThread = std::make_shared<std::thread>(&IOThread, ioContext);
    }

    for (int i{}; i < CXXBUS_MAX_CONCURRENT_MESSAGES; ++i)
    {
      m_state->replyChannels.emplace_back(
          boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>{
              m_state->activeContext, 1},
          0, true);
    }
  }

  template <bool SingleThreaded>
  DBusConnectionImpl<SingleThreaded>::~DBusConnectionImpl()
  {
    if constexpr (SingleThreaded)
    {
      CloseDataSync();
      // boost::asio::co_spawn(m_state->activeContext, Close(), boost::asio::detached);
    }
    else
    {
      CloseSync();
    }
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::CloseDataSync()
  {
    LOG_TRACE(LOGGER, "Closing channels and signals");
    m_state->onIncomingSignal.clear();
    m_state->objectPathHandlers.clear();
    m_state->shouldQuit = true;

    m_state->connectionReady = false;
    LOG_TRACE(LOGGER, "Closing socket");
    if (m_state->socket.is_open())
    {
      boost::system::error_code ec;
      std::ignore = m_state->socket.shutdown(boost::asio::local::stream_protocol::socket::shutdown_both, ec);
      ec = boost::system::error_code{};
      std::ignore = m_state->socket.close(ec);
    }
    LOG_TRACE(LOGGER, "Closed socket");
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::CloseData()
  {
    CloseDataSync();

    co_await m_state->readLoopFinished.async_receive(boost::asio::use_awaitable);
    LOG_TRACE(LOGGER, "Read loop has fully finished");

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::HandleConnectionLost()
  {
    std::weak_ptr<DBusConnectionImpl> weakThis{this->shared_from_this()};
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    if (m_state->shouldQuit)
    {
      co_return;
    }

    LOG_ERROR(LOGGER, "Connection to the dbus-daemon was lost");
    m_state->connectionReady = false;

    co_await Close(DONT_HOP);

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    boost::asio::co_spawn(
        m_userIOContext,
        [weakThis]() -> boost::asio::awaitable<void>
        {
          CXX_BUS_EXIT_IF_EXPIRED(weakThis)
          weakThis.lock()->m_state->onDisconnected();
          co_return;
        },
        boost::asio::detached);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::CloseImpl()
  {
    if (!m_state->socket.is_open())
    {
      // Already closed
      co_return;
    }

    LOG_TRACE(LOGGER, "Closing DBus Connection");

    if (m_state->connectionReady && m_state->uniqueConnection.has_value())
    {
      std::vector<MatchRuleInfo> rules{m_state->matchRules};
      for (MatchRuleInfo const& ruleInfo : rules)
      {
        co_await RemoveMatchRule(ruleInfo.rule, DONT_HOP);
      }

      std::vector<DBusWellKnownName> names{GetWellKnownNames()};
      // Release our well-known name from the dbus-daemon
      LOG_TRACE(LOGGER, "Releasing our well-known name");
      for (DBusWellKnownName name : names)
      {
        co_await ReleaseWellKnownName(name, DONT_HOP);
      }
    }

    co_await CloseData();
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::Close()
  {
    if constexpr (SingleThreaded)
    {
      co_return co_await CloseImpl();
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext, CloseImpl(), boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::Close(DontHopTag)
  {
    co_return co_await CloseImpl();
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::CloseSync()
  {
    if (!m_state->strand)
    {
      return;
    }

    if (m_state->strand->running_in_this_thread())
    {
      throw std::logic_error("CloseSync() cannot be called from the DBus IO thread");
    }

    if (!m_state->ioThread->joinable())  // thread already closed
    {
      return;
    }
    LOG_TRACE(LOGGER, "Synchronously closing the connection");
    WaitOnAsyncWork<void>(*m_state->strand, [this]() { return CloseImpl(); });

    LOG_TRACE(LOGGER, "Joining thread");
    m_state->workGuard.reset();
    m_state->ioThread->join();
    LOG_TRACE(LOGGER, "Joined thread");
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::AuthenticateDBusConnectionImpl(
      DBusConnectionOptions options)
  {
    std::weak_ptr<DBusConnectionImpl> weakThis{this->shared_from_this()};
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    std::shared_ptr<InternalState> state = m_state;

    // First send a single '\0' byte
    LOG_TRACE(LOGGER, "Sending a single null byte to start authentication flow");
    co_await state->socket.async_send(boost::asio::buffer("\0", 1), boost::asio::use_awaitable);
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    // Next we must authenticate ourselves, we use the EXTERNAL
    // authentication method
    LOG_DEBUG(LOGGER, "Authenticating ourself with the EXTERNAL method");
    std::string const auth = HexEncodeString(std::to_string(::getuid()));
    co_await state->socket.async_send(boost::asio::buffer(std::format("AUTH EXTERNAL {}\r\n", auth)),
                                      boost::asio::use_awaitable);
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    // Now we expect to see OK <guid>
    std::string reply{};
    co_await boost::asio::async_read_until(state->socket, boost::asio::dynamic_buffer(reply), "\r\n",
                                           boost::asio::use_awaitable);
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    if (!reply.starts_with("OK"))
    {
      LOG_ERROR(LOGGER, "Authentication failed!");
      throw std::runtime_error{"Authentication failed!"};
    }

    // Negotiate Unix FDs if the user so requested
    if (options.negotiateUnixFDs)
    {
      LOG_DEBUG(LOGGER, "Negotiating Unix FDs");

      // Tell the server we want to be able to send Unix FDs
      co_await state->socket.async_send(boost::asio::buffer("NEGOTIATE_UNIX_FD\r\n", 19), boost::asio::use_awaitable);

      CXX_BUS_EXIT_IF_EXPIRED(weakThis)

      // Server will now tell us 'AGREE_UNIX_FD' or 'ERROR'
      reply.clear();
      co_await boost::asio::async_read_until(state->socket, boost::asio::dynamic_buffer(reply), "\r\n",
                                             boost::asio::use_awaitable);

      CXX_BUS_EXIT_IF_EXPIRED(weakThis)

      if (reply != "AGREE_UNIX_FD\r\n")
      {
        // Uh oh ... No Unix FDs can be sent to this DBus server.
        // Log an error and let the user know this is not possible and abort the connection
        LOG_ERROR(LOGGER, "Unix FDs could not be negotiated with the server. Received error from server: {}", reply);
        throw std::runtime_error{
            std::format("Unix FDs could not be negotiated with the server. Received error from the server: {}", reply)};
      }

      LOG_DEBUG(LOGGER, "Unix FD negotiation succeeded!");
    }

    // Yippee! All worked, so now start our DBus Connection!
    co_await state->socket.async_send(boost::asio::buffer("BEGIN\r\n", 7), boost::asio::use_awaitable);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReceiveDBusAuthImpl()
  {
    std::vector<byte> data;

    std::weak_ptr<DBusConnectionImpl> weakThis{this->shared_from_this()};
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    // We first get a single '\0' byte
    co_await boost::asio::async_read(m_state->socket, boost::asio::dynamic_buffer(data, 1), boost::asio::use_awaitable);
    data.clear();
    LOG_TRACE(LOGGER, "Received first null byte. Starting authentication");

    // Next the client will authenticate using the `EXTERNAL` method.
    // TODO: Dont hardcode this to `EXTERNAL`
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)
    co_await boost::asio::async_read_until(m_state->socket, boost::asio::dynamic_buffer(data), "\r\n",
                                           boost::asio::use_awaitable);
    LOG_TRACE(LOGGER, "Received Authentication 'EXTERNAL' request");

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)
    // Client sends us their uid in hex. Check what UID the socket was made with and compare the two uids
    ucred cred{};
    socklen_t length{sizeof(cred)};
    ::getsockopt(m_state->socket.native_handle(), SOL_SOCKET, SO_PEERCRED, &cred, &length);
    std::string strCreds{std::to_string(cred.uid)};
    std::string reply{data.begin(), data.end()};
    std::string clientUID{reply.substr(reply.find_last_of(' ') + 1)};
    clientUID.erase(
        std::find_if(clientUID.rbegin(), clientUID.rend(), [](unsigned char c) { return !std::isspace(c); }).base(),
        clientUID.end());
    if (HexEncodeString(strCreds) != clientUID)
    {
      // IDs don't match! Reply with REJECTED
      LOG_ERROR(LOGGER, "Client UID '{}' does not match the socket's UID '{}'. Rejecting connection.", clientUID,
                HexEncodeString(strCreds));
      co_await m_state->socket.async_send(boost::asio::buffer("REJECTED\r\n", 10), boost::asio::use_awaitable);
    }
    else
    {
      // IDs match! Reply with OK and our UID
      LOG_DEBUG(LOGGER, "Client UID '{}' matches the socket's UID '{}'. Replying OK.", clientUID,
                HexEncodeString(strCreds));
      co_await m_state->socket.async_send(
          boost::asio::buffer(std::format("OK {}\r\n", HexEncodeString(std::to_string(::getuid())))),
          boost::asio::use_awaitable);
    }

    // And finally, our client will send a final `BEGIN\r\n` message to let us know we are ready to start the connection
    data.clear();
    CXX_BUS_EXIT_IF_EXPIRED(weakThis);
    co_await boost::asio::async_read_until(m_state->socket, boost::asio::dynamic_buffer(data), "\r\n",
                                           boost::asio::use_awaitable);

    LOG_TRACE(LOGGER, "Got 'BEGIN' message. Authentication completed");

    m_state->socket.native_non_blocking(true);

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::Connect(std::optional<BusType> busType,
                                                                           DBusConnectionOptions options,
                                                                           std::optional<std::string> address)
  {
    LOG_TRACE(LOGGER, "Starting connection coroutine");
    std::weak_ptr<DBusConnectionImpl> weakThis{this->shared_from_this()};
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    std::shared_ptr<InternalState> state = m_state;

    if (address.has_value())
    {
      co_await state->socket.async_connect(*address, boost::asio::as_tuple(boost::asio::use_awaitable));
    }
    else
    {
      if (!busType.has_value())
      {
        LOG_ERROR(LOGGER, "DBusConnection::ConnectToBus() must be provided with a BusType if no address is given");
        throw std::runtime_error{"No BusType or address were provided to DBusConnection::ConnectToBus()"};
      }

      // Connect to DBus daemon
      if (busType == BusType::SESSION)
      {
        boost::asio::local::stream_protocol::endpoint endpoint{ParseDBusAddress(*busType)};
        LOG_TRACE(LOGGER, "Connecting to {}", ParseDBusAddress(*busType));
        co_await state->socket.async_connect(endpoint, boost::asio::as_tuple(boost::asio::use_awaitable));
        LOG_DEBUG(LOGGER, "Connected to DBus Session bus");
      }
      else
      {
        std::string systemBusAddress = ParseDBusAddress(*busType);
        if (systemBusAddress.empty())
        {
          systemBusAddress = "/var/run/dbus/system_bus_socket";
        }
        boost::asio::local::stream_protocol::endpoint endpoint{systemBusAddress};
        LOG_TRACE(LOGGER, "Connecting to {}", systemBusAddress);
        co_await state->socket.async_connect(endpoint, boost::asio::as_tuple(boost::asio::use_awaitable));
        LOG_DEBUG(LOGGER, "Connected to DBus System bus");
      }
    }

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    co_await AuthenticateDBusConnectionImpl(options);

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    LOG_TRACE(LOGGER, "Connected to DBus-daemon. Starting Read loop");
    boost::asio::co_spawn(m_state->activeContext, ReadLoop(), boost::asio::detached);

    LOG_TRACE(LOGGER, "Read loop started. Starting connection handshake");

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    // Get our unique bus name
    if (busType.has_value())
    {
      std::optional<IncomingDBusMessage> reply =
          co_await SendMessageInternal(std::move(DBusMessage::Method("Hello", ObjectPath{"/org/freedesktop/DBus"})
                                                     .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                                     .Destination("org.freedesktop.DBus")));
      if (reply.has_value())
      {
        m_state->uniqueConnection = DBusUniqueConnectionName(reply->Get<std::string>());
      }

      LOG_INFO(LOGGER, "Unique Connection ID: {}", m_state->uniqueConnection->GetName());
    }

    LOG_TRACE(LOGGER, "Connection handshake completed.");

    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    m_state->connectionReady = true;
    if (m_state->nrOfWaiters > 0)
    {
      co_await m_state->connectionCompleted.async_send(boost::system::error_code{}, boost::asio::use_awaitable);
      CXX_BUS_EXIT_IF_EXPIRED(weakThis)
    }

    // We don't want to request names or look out for them if we're doing P2P
    if (!busType.has_value())
    {
      co_return;
    }

    LOG_TRACE(LOGGER, "Subscribing to NameOwnerChanged signal");
    co_await m_state->nameCache->SubscribeToNameChanges();
    CXX_BUS_EXIT_IF_EXPIRED(weakThis)

    // Now, request a well-known name from the dbus-daemon
    if (options.wellKnownNameToRequest.has_value())
    {
      co_await RequestWellKnownName(options.wellKnownNameToRequest.value(), WellKnownNameFlag::NONE);
      CXX_BUS_EXIT_IF_EXPIRED(weakThis)
    }

    m_state->socket.native_non_blocking(true);

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::HandleReadMessage(IncomingDBusMessage message)
  {
    std::shared_ptr<InternalState> state = m_state;
    DBusMessageHeader const& messageHeader = message.GetHeader();

    // We're dealing with a reply from a previously sent message
    if (messageHeader.GetReplySerial() != std::numeric_limits<uint32_t>::max())
    {
      uint32_t const replySerial{messageHeader.GetReplySerial()};
      LOG_TRACE(LOGGER, "Received reply to message with serial '{}'. Reply: '{}'", replySerial, message.GetInfo());

      // This can only be set to 'true' if we didn't send a message with this serial first
      // which should be impossible
      if (ChannelInfo& channInfo{state->replyChannels[replySerial % CXXBUS_MAX_CONCURRENT_MESSAGES]};
          channInfo.serial == replySerial && !channInfo.ready)
      {
        co_await channInfo.channel.async_send(boost::system::error_code{}, std::move(message),
                                              boost::asio::use_awaitable);
      }
      else if (auto it = state->fallbackReplyChannels.find(replySerial); it != state->fallbackReplyChannels.end())
      {
        co_await it->second->async_send({}, std::move(message), boost::asio::use_awaitable);
      }
      else
      {
        // It should not be possible to get a reply to a message we don't know
        LOG_FATAL(LOGGER,
                  "Received a reply with serial '{}' but we do not have the serial of "
                  "the original message",
                  replySerial);
        throw InternalError{"Internal error: Receiving reply to a message, but the serial is unknown to us"};
      }
    }
    // Simply an incoming message
    else
    {
      LOG_TRACE(LOGGER, "Received incoming message '{}'", message.GetInfo());

      if (messageHeader.GetMessageType() == DBusMessageType::SIGNAL)
      {
        LOG_TRACE(LOGGER, "Incoming message is signal, checking match rules");

        for (MatchRuleInfo const& info : state->matchRules)
        {
          if (info.rule.Matches(message,
                                state->nameCache->GetWellKnownNames(std::string{message.GetHeader().GetSender()})))
          {
            LOG_TRACE(LOGGER, "Rule '{}' matched incoming signal", info.rule.GetRule());
            boost::asio::io_context& ioContext{info.executeOnUserContext ? m_userIOContext : *m_state->ioContext};
            auto invokeSignalHandlers = []<typename TMsg>(MatchRuleInfo info,
                                                          TMsg message) -> boost::asio::awaitable<void>
            {
              for (std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> const& cb : info.callback)
              {
                co_await cb(message);
              }
              co_return;
            };

            if (!info.callback.empty())
            {
              // In `SingleThreaded` mode we're guaranteed to always run everything on the `m_userIOContext` so just
              // invoke our signal handlers
              if constexpr (SingleThreaded)
              {
                co_await invokeSignalHandlers(info, std::cref(message));
              }
              else
              {
                // We check the activeContext with the asked ioContext here because user signal handlers run on
                // `m_userIOContext` while the DBusNameCache wants things to run on our internal thread
                if (state->activeContext == ioContext.get_executor())
                {
                  co_await invokeSignalHandlers(info, std::cref(message));
                }
                else
                {
                  boost::asio::co_spawn(ioContext, invokeSignalHandlers(info, message.DeepCopy()),
                                        boost::asio::detached);
                }
              }
            }
          }
        }

        co_return;
      }

      for (auto const& [_, filter] : state->messageFilters)
      {
        if (co_await filter(message) == MessageHandled::YES)
        {
          co_return;
        }
      }

      std::string path = messageHeader.GetObjectPath().GetPath();

      if (state->objectPathHandlers.contains(path))
      {
        LOG_TRACE(LOGGER, "Message's ObjectPath matches a handler");

        auto invokeObjectPathHandlers = [](std::shared_ptr<InternalState> state, IncomingDBusMessage message,
                                           ObjectPath path) -> boost::asio::awaitable<void>
        {
          for (auto const& [handlerPath, handlers] : state->objectPathHandlers)
          {
            if (handlerPath == path)
            {
              for (std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> const& handler : handlers)
              {
                co_await handler(message);
              }
            }
          }
        };

        LOG_TRACE(LOGGER, "Invoking ObjectPath handler");
        if constexpr (SingleThreaded)
        {
          // In `SingleThreaded` mode we always run on `m_userIOContext` so just invoke our handlers immediately
          co_await invokeObjectPathHandlers(std::move(state), std::move(message), ObjectPath{std::move(path)});
        }
        else
        {
          // We always want to run them on `m_userIOContext` and we're guaranteed here to NOT be running on
          // `m_userIOContext` so enqueue them on `m_userIOContext`
          boost::asio::co_spawn(
              m_userIOContext,
              invokeObjectPathHandlers(std::move(state), std::move(message), ObjectPath{std::move(path)}),
              boost::asio::detached);
        }

        co_return;
      }

      if (!state->onIncomingSignal.empty())
      {
        LOG_TRACE(LOGGER, "OnIncoming has subscribers, so calling those");
        auto invokeOnIncomingHandlers = [](std::shared_ptr<InternalState> state,
                                           IncomingDBusMessage message) -> boost::asio::awaitable<MessageHandled>
        {
          for (std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)> const& signal :
               state->onIncomingSignal)
          {
            if (co_await signal(message) == MessageHandled::YES)
            {
              co_return MessageHandled::YES;
            }
          }
          co_return MessageHandled::NO;
        };

        if constexpr (SingleThreaded)
        {
          // In `SingleThreaded` mode we always run on `m_userIOContext` so just invoke our handlers immediately
          if (co_await invokeOnIncomingHandlers(std::move(state), message.DeepCopy()) == MessageHandled::YES)
          {
            co_return;
          }
        }
        else
        {
          // We always want to run them on `m_userIOContext` and we're guaranteed here to NOT be running on
          // `m_userIOContext` so enqueue them on `m_userIOContext`
          IncomingDBusMessage copiedMessage = message.DeepCopy();
          boost::asio::co_spawn(m_userIOContext, invokeOnIncomingHandlers(std::move(state), std::move(copiedMessage)),
                                [this, message = std::move(message)](std::exception_ptr, MessageHandled handled) -> void
                                {
                                  if (handled == MessageHandled::NO)
                                  {
                                    // If nothing handles our message then we return an error to the sender
                                    boost::asio::co_spawn(
                                        m_state->activeContext,
                                        SendMessageNoReply(DBusMessage::Error(
                                            message, DBusErrorName{"org.freedesktop.DBus.Error.UnknownMethod"},
                                            "The method called is not implemented by this connection")),
                                        boost::asio::detached);
                                  }
                                });

          co_return;
        }
      }

      // If nothing handles our message then we return an error to the sender
      LOG_TRACE(LOGGER, "Message did not get handled. Replying with UnknownMethod error");
      co_await SendMessageNoReply(DBusMessage::Error(message, DBusErrorName{"org.freedesktop.DBus.Error.UnknownMethod"},
                                                     "The method called is not implemented by this connection"));
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<std::optional<IncomingDBusMessage>> DBusConnectionImpl<SingleThreaded>::SendMessageInternal(
      DBusMessage&& message)
  {
    // 1st, if we're expecting a reply, store a channel so we can await a reply from the dbus-daemon
    bool const expectsReply{message.ExpectsReply()};
    uint32_t const serial = m_state->serial++;
    ChannelInfo& channInfo{m_state->replyChannels[serial % CXXBUS_MAX_CONCURRENT_MESSAGES]};
    boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>* channel{
        &channInfo.channel};
    bool newChannelUsed{};

    if (expectsReply)
    {
      if (!channInfo.ready) [[unlikely]]
      {
        // We're trying to get a channel but it's currently already in use by an earlier sent outstanding message.
        // We don't want to break the user's logic, so create a channel here as a fallback
        LOG_TRACE(LOGGER, "Message queue is full. Allocating new channel to use for this message with serial '{}'",
                  serial);
        std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>>
            newChannel{std::make_unique<
                boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>>(
                m_state->activeContext, 1)};
        channel = newChannel.get();
        m_state->fallbackReplyChannels.insert(std::make_pair(serial, std::move(newChannel)));
        newChannelUsed = true;
      }
      else
      {
        // Our channel is available, so mark it as unavailable
        channInfo.ready = false;
        channInfo.serial = serial;
      }
    }

    // Write our actual message

    if (std::vector<UnixFD> const& fds = message.GetUnixFDs(); !fds.empty())
    {
      // We support at most 'CXXBUS_MAX_NR_UNIX_FDS' of file descriptors per message
      if (fds.size() > CXXBUS_MAX_NR_UNIX_FDS)
      {
        LOG_ERROR(LOGGER, "CxxBus only supports a maximum of '{}' file descriptors per message being sent",
                  CXXBUS_MAX_NR_UNIX_FDS);
        throw WriteError{std::format("CxxBus only supports a maximum of '{}' file descriptors per message being sent",
                                     CXXBUS_MAX_NR_UNIX_FDS)};
      }

      // We have UnixFDs, we need to write these out-of-band, meaning we'll have to write these in a special way
      // https://think-async.com/Asio/asio-1.38.2/src/examples/cpp11/local/fd_passing_stream_server.cpp
      msghdr msg{};
      std::vector<uint8_t> buf{message.Serialize(serial)};
      std::vector<uint8_t> const& body{message.GetMessageBody()};
      iovec iov[2]{{.iov_base = buf.data(), .iov_len = buf.size()},
                   {.iov_base = const_cast<uint8_t*>(body.data()), .iov_len = body.size()}};
      msg.msg_iov = iov;
      msg.msg_iovlen = 2;

      // Buffer needs to be aligned to cmsghdr as CMSG_FIRSTHDR will be reusing this buffer as if it were
      // a 'cmsghdr' structure
      alignas(cmsghdr) char ancillaryDataBuff[CMSG_SPACE(CXXBUS_MAX_NR_UNIX_FDS * sizeof(int32_t))]{};
      msg.msg_control = ancillaryDataBuff;
      msg.msg_controllen = CMSG_SPACE(fds.size() * sizeof(int32_t));

      cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
      cmsg->cmsg_len = CMSG_LEN(fds.size() * sizeof(int32_t));
      cmsg->cmsg_level = SOL_SOCKET;
      cmsg->cmsg_type = SCM_RIGHTS;

      int32_t castFDs[CXXBUS_MAX_NR_UNIX_FDS]{};
      for (size_t i{}; i < fds.size(); ++i)
      {
        castFDs[i] = static_cast<int32_t>(fds[i]);
      }

      std::memcpy(CMSG_DATA(cmsg), castFDs, fds.size() * sizeof(int32_t));

      ssize_t sentBytes{};
      do
      {
        sentBytes = ::sendmsg(m_state->socket.native_handle(), &msg, 0);
        if (sentBytes == -1)
        {
          int error = errno;
          switch (error)
          {
            case EAGAIN:  // Socket wasn't ready to write data
#if EWOULDBLOCK != EAGAIN
            case EWOULDBLOCK:  // Same in many implementations as EAGAIN, but not always
#endif
              co_await m_state->socket.async_wait(boost::asio::local::stream_protocol::socket::wait_write,
                                                  boost::asio::use_awaitable);
              break;
            case EINTR:  // A signal occurred before any data was transmitted. Just try again
              continue;
            default:
              LOG_ERROR(LOGGER, "Failed to write data onto socket: {}", ::strerror(errno));
              throw WriteError{std::format("Failed to write data onto socket: {}", ::strerror(errno))};
          }
        }
      } while (sentBytes == -1);
    }
    else
    {
      co_await boost::asio::async_write(
          m_state->socket,
          std::array{boost::asio::buffer(message.Serialize(serial)), boost::asio::buffer(message.GetMessageBody())},
          [](boost::system::error_code const& ec, size_t) -> size_t { return ec ? 0 : 1 << 30; },
          boost::asio::use_awaitable);
    }

    LOG_TRACE(LOGGER, "Sent message '{}' with serial '{}'", message.GetInfo(), serial);

    // 4th, check if we're expecting a reply
    if (!expectsReply)
    {
      LOG_TRACE(LOGGER, "Not expecting reply, returning ...");
      co_return std::nullopt;
    }

    // 5th, wait for the reply to be sent back to us from the ReadLoop() coroutine
    IncomingDBusMessage reply = co_await channel->async_receive(boost::asio::use_awaitable);
    LOG_TRACE(LOGGER, "Got a reply for '{}'", reply.GetHeader().GetReplySerial());
    if (!newChannelUsed) [[likely]]
    {
      channInfo.ready = true;
    }
    else
    {
      m_state->fallbackReplyChannels.erase(serial);
    }

    if (reply.GetHeader().GetMessageType() == DBusMessageType::ERROR) [[unlikely]]
    {
      // We got an error, so throw an error here
      if (reply.GetHeader().GetErrorName().empty())
      {
        LOG_TRACE(LOGGER, "Incoming DBus Error did not specify the ERROR_NAME header field");
      }

      throw DBusError{
          !reply.GetHeader().GetErrorName().empty() ? std::string{reply.GetHeader().GetErrorName()} : "Missing",
          reply.HasArguments() && reply.GetHeader().GetSignature() == "s"
              ? reply.Get<std::string>()
              : "No error message was provided by the remote"};
    }

    co_return reply;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<IncomingDBusMessage> DBusConnectionImpl<SingleThreaded>::SendMessageImpl(DBusMessage message)
  {
    // Wait until our Connnection is ready
    if (!m_state->connectionReady) [[unlikely]]
    {
      LOG_TRACE(LOGGER, "Connection not ready yet, waiting for it to complete");
      m_state->nrOfWaiters++;
      co_await m_state->connectionCompleted.async_receive(boost::asio::use_awaitable);
    }

    if (!message.ExpectsReply()) [[unlikely]]
    {
      LOG_ERROR(LOGGER,
                "SendMessage() can only send messages that expect a reply. Use SendMessageNoReply() if you don't want "
                "to await a reply");
      throw std::runtime_error{
          "SendMessage() can only send messages that expect a reply. Use SendMessageNoReply() if you don't want "
          "to await a reply"};
    }

    std::optional<IncomingDBusMessage> reply = co_await SendMessageInternal(std::move(message));
    if (!reply.has_value()) [[unlikely]]
    {
      LOG_TRACE(LOGGER, "SendMessage() should not be able to return without having received a reply");
      throw InternalError{
          "Internal Error: SendMessage() should not be able to return without having received a "
          "reply"};
    }

    co_return std::move(reply).value();
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<IncomingDBusMessage> DBusConnectionImpl<SingleThreaded>::SendMessage(DBusMessage&& message)
  {
    if constexpr (SingleThreaded)
    {
      co_return co_await SendMessageImpl(std::move(message));
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext, SendMessageImpl(std::move(message)),
                                               boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<IncomingDBusMessage> DBusConnectionImpl<SingleThreaded>::SendMessage(
      DBusMessage const& message)
  {
    if constexpr (SingleThreaded)
    {
      co_return co_await SendMessageImpl(message);
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext, SendMessageImpl(message),
                                               boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<IncomingDBusMessage> DBusConnectionImpl<SingleThreaded>::SendMessage(DBusMessage message,
                                                                                              DontHopTag)
  {
    co_return co_await SendMessageImpl(std::move(message));
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::SendMessageNoReplyImpl(DBusMessage message)
  {
    // Wait until our Connnection is ready
    if (!m_state->connectionReady)
    {
      LOG_TRACE(LOGGER, "Connection not ready yet, waiting for it to complete");
      m_state->nrOfWaiters++;
      co_await m_state->connectionCompleted.async_receive(boost::asio::use_awaitable);
    }

    // Let's auto add the NO_REPLY_EXPECTED flag if it's not been added
    if (message.ExpectsReply())
    {
      message.Flag(DBusMessageFlags::NO_REPLY_EXPECTED);
    }

    std::ignore = co_await SendMessageInternal(std::move(message));

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::SendMessageNoReply(DBusMessage message)
  {
    if constexpr (SingleThreaded)
    {
      co_await SendMessageNoReplyImpl(std::move(message));
    }
    else
    {
      co_await boost::asio::co_spawn(m_state->activeContext, SendMessageNoReplyImpl(std::move(message)),
                                     boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  IncomingDBusMessage DBusConnectionImpl<SingleThreaded>::SendMessageSync(DBusMessage message)
  {
    std::optional<IncomingDBusMessage> reply = WaitOnAsyncWork<std::optional<IncomingDBusMessage>>(
        *m_state->strand, [this, msg = std::move(message)]() mutable { return SendMessageInternal(std::move(msg)); });

    if (!reply.has_value())
    {
      LOG_FATAL(LOGGER, "SendMessageSync() should not be able to return without having received a reply");
      throw InternalError{
          "Internal Error: SendMessageSync() should not be able to return without having received a "
          "reply"};
    }

    return std::move(reply).value();
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::SendMessageNoReplySync(DBusMessage message)
  {
    // Let's auto add the NO_REPLY_EXPECTED flag if it's not been added
    if (message.ExpectsReply()) [[unlikely]]
    {
      message.Flag(DBusMessageFlags::NO_REPLY_EXPECTED);
    }

    std::ignore = WaitOnAsyncWork<std::optional<IncomingDBusMessage>>(
        *m_state->strand, [this, msg = std::move(message)]() mutable { return SendMessageInternal(std::move(msg)); });
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::AddMatchRuleImpl(
      DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback,
      bool executeOnUserContext)
  {
    LOG_TRACE(LOGGER, "Adding match rule '{}'", rule.GetRule());

    co_await SendMessage(DBusMessage::Method("AddMatch", ObjectPath{"/org/freedesktop/DBus"})
                             .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                             .Destination("org.freedesktop.DBus")
                             .Parameter(rule.GetRule()),
                         DONT_HOP);

    auto const it =
        std::ranges::find_if(m_state->matchRules, [&rule](MatchRuleInfo const& elem) { return elem.rule == rule; });
    if (it != m_state->matchRules.end())
    {
      it->callback.push_back(std::move(callback));
    }
    else
    {
      m_state->matchRules.emplace_back(std::move(rule), std::vector{std::move(callback)}, executeOnUserContext);
    }

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::AddMatchRule(
      DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback,
      bool executeOnUserContext)
  {
    if constexpr (SingleThreaded)
    {
      co_await AddMatchRuleImpl(std::move(rule), std::move(callback), executeOnUserContext);
    }
    else
    {
      co_return co_await boost::asio::co_spawn(
          m_state->activeContext, AddMatchRuleImpl(std::move(rule), std::move(callback), executeOnUserContext),
          boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::AddMatchRule(
      DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback)
  {
    if constexpr (SingleThreaded)
    {
      co_await AddMatchRuleImpl(std::move(rule), std::move(callback), true);
    }
    else
    {
      co_await boost::asio::co_spawn(m_state->activeContext,
                                     AddMatchRuleImpl(std::move(rule), std::move(callback), true),
                                     boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::AddMatchRule(
      DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback, DontHopTag)
  {
    co_return co_await AddMatchRuleImpl(std::move(rule), std::move(callback), true);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RemoveMatchRuleImpl(DBusMatchRule rule)
  {
    LOG_TRACE(LOGGER, "Removing match rule '{}'", rule.GetRule());

    co_await SendMessage(DBusMessage::Method("RemoveMatch", ObjectPath{"/org/freedesktop/DBus"})
                             .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                             .Destination("org.freedesktop.DBus")
                             .Parameter(rule.GetRule()),
                         DONT_HOP);

    auto const it =
        std::ranges::find_if(m_state->matchRules, [&rule](MatchRuleInfo const& elem) { return elem.rule == rule; });
    if (it != m_state->matchRules.end())
    {
      m_state->matchRules.erase(it);
    }

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RemoveMatchRule(DBusMatchRule rule)
  {
    if constexpr (SingleThreaded)
    {
      co_await RemoveMatchRuleImpl(std::move(rule));
    }
    else
    {
      co_await boost::asio::co_spawn(m_state->activeContext, RemoveMatchRuleImpl(std::move(rule)),
                                     boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RemoveMatchRule(DBusMatchRule rule, DontHopTag)
  {
    co_return co_await RemoveMatchRuleImpl(std::move(rule));
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::AddMatchRuleSync(
      DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback)
  {
    WaitOnAsyncWork<void>(*m_state->strand,
                          [this, rule = std::move(rule), callback = std::move(callback)] -> boost::asio::awaitable<void>
                          { co_return co_await AddMatchRuleImpl(std::move(rule), std::move(callback), true); });
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::RemoveMatchRuleSync(DBusMatchRule rule)
  {
    WaitOnAsyncWork<void>(*m_state->strand, [this, rule = std::move(rule)] -> boost::asio::awaitable<void>
                          { co_return co_await RemoveMatchRuleImpl(std::move(rule)); });
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RegisterObjectPathHandlerImpl(
      ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback)
  {
    if (auto it = m_state->objectPathHandlers.find(path.GetPath()); it != m_state->objectPathHandlers.end())
    {
      it->second.push_back(std::move(callback));
    }
    else
    {
      m_state->objectPathHandlers.emplace(path.GetPath(), std::vector{std::move(callback)});
    }

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RegisterObjectPathHandler(
      ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback)
  {
    if constexpr (SingleThreaded)
    {
      co_await RegisterObjectPathHandlerImpl(std::move(path), std::move(callback));
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext,
                                               RegisterObjectPathHandlerImpl(std::move(path), std::move(callback)),
                                               boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::RegisterObjectPathHandlerSync(
      ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback)
  {
    WaitOnAsyncWork<void>(*m_state->strand,
                          [this, path = std::move(path), callback = std::move(callback)] -> boost::asio::awaitable<void>
                          { co_return co_await RegisterObjectPathHandlerImpl(std::move(path), std::move(callback)); });
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::UnregisterObjectPathHandlerImpl(ObjectPath path)
  {
    m_state->objectPathHandlers.erase(path.GetPath());
    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::UnregisterObjectPathHandler(ObjectPath path)
  {
    if constexpr (SingleThreaded)
    {
      co_await UnregisterObjectPathHandlerImpl(std::move(path));
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext, UnregisterObjectPathHandlerImpl(std::move(path)),
                                               boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::UnregisterObjectPathHandlerSync(ObjectPath path)
  {
    WaitOnAsyncWork<void>(*m_state->strand, [this, path = std::move(path)] -> boost::asio::awaitable<void>
                          { co_return co_await UnregisterObjectPathHandlerImpl(std::move(path)); });
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<RequestNameResult> DBusConnectionImpl<SingleThreaded>::RequestWellKnownNameImpl(
      DBusWellKnownName name, WellKnownNameFlag flags)
  {
    {
      if (std::ranges::contains(GetWellKnownNames(), name))
      {
        throw std::runtime_error{std::format("This connection already owns the name '{}'", name.GetName())};
      }
    }

    IncomingDBusMessage reply = co_await SendMessage(
        DBusMessage::Method("RequestName", ObjectPath{"/org/freedesktop/DBus"})
            .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
            .Destination("org.freedesktop.DBus")
            .Parameter(MultipleCompleteTypes<std::string, uint32_t>{name.GetName(), static_cast<uint32_t>(flags)}),
        DONT_HOP);

    switch (reply.Get<uint32_t>())
    {
      case 1:
        LOG_DEBUG(LOGGER, "Successfully acquired well-known name '{}'", name.GetName());
        co_return RequestNameResult::ACQUIRED;
      case 2:
        LOG_DEBUG(LOGGER,
                  "Well-known name '{}' is already owned by another connection, so our name request has been queued",
                  name.GetName());
        co_return RequestNameResult::QUEUED;
      case 3:
        LOG_ERROR(LOGGER,
                  "The well-known name '{}' already has an owner and the current owner has not set "
                  "DBUS_NAME_FLAG_ALLOW_REPLACEMENT",
                  name.GetName());
        co_return RequestNameResult::NOT_QUEUED_NOT_RECEIVED;
      case 4:
        LOG_DEBUG(LOGGER, "We're already owner of our well-known name");
        co_return RequestNameResult::ALREADY_OWNER;
      default:
        LOG_ERROR(LOGGER, "Unknown return value from 'RequestName()': {}", reply.Get<uint32_t>());
        throw InternalError{std::format("Unknown return value from 'RequestName()': {}", reply.Get<uint32_t>())};
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<RequestNameResult> DBusConnectionImpl<SingleThreaded>::RequestWellKnownName(
      DBusWellKnownName name, WellKnownNameFlag flags)
  {
    if constexpr (SingleThreaded)
    {
      co_return co_await RequestWellKnownNameImpl(std::move(name), flags);
    }
    else
    {
      co_return co_await boost::asio::co_spawn(m_state->activeContext, RequestWellKnownNameImpl(std::move(name), flags),
                                               boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::RequestWellKnownName(DBusWellKnownName name,
                                                                                        DontHopTag)
  {
    co_return co_await RequestWellKnownNameImpl(std::move(name));
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReleaseWellKnownNameImpl(DBusWellKnownName name)
  {
    if (!std::ranges::contains(GetWellKnownNames(), name))
    {
      throw std::runtime_error{std::format("This connection does not own the name '{}'", name.GetName())};
    }

    LOG_TRACE(LOGGER, "Releasing our well-known name '{}'", name.GetName());
    IncomingDBusMessage const ret =
        co_await SendMessage(DBusMessage::Method("ReleaseName", ObjectPath{"/org/freedesktop/DBus"})
                                 .Destination("org.freedesktop.DBus")
                                 .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                 .Parameter(name.GetName()),
                             DONT_HOP);

    uint32_t const res = ret.Get<uint32_t>();
    switch (res)
    {
      case 1:
        LOG_DEBUG(LOGGER, "Successfully released well-known name '{}'", name.GetName());
        break;
      case 2:
        LOG_ERROR(LOGGER, "Well-known name '{}' is not owned by the dbus-daemon", name.GetName());
        break;
      case 3:
        LOG_ERROR(LOGGER, "Well-known name '{}' is not owned by this connection", name.GetName());
        break;
      default:
        LOG_ERROR(LOGGER, "Unknown return value from 'ReleaseName()': {}", res);
        break;
    }

    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReleaseWellKnownName(DBusWellKnownName name)
  {
    if constexpr (SingleThreaded)
    {
      co_await ReleaseWellKnownNameImpl(std::move(name));
    }
    else
    {
      co_await boost::asio::co_spawn(m_state->activeContext, ReleaseWellKnownNameImpl(std::move(name)),
                                     boost::asio::use_awaitable);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReleaseWellKnownName(DBusWellKnownName name,
                                                                                        DontHopTag)
  {
    co_return co_await ReleaseWellKnownNameImpl(std::move(name));
  }

  template <bool SingleThreaded>
  RequestNameResult DBusConnectionImpl<SingleThreaded>::RequestWellKnownNameSync(DBusWellKnownName name,
                                                                                 WellKnownNameFlag flags)
  {
    return WaitOnAsyncWork<RequestNameResult>(
        *m_state->strand, [this, name = std::move(name), flags] -> boost::asio::awaitable<RequestNameResult>
        { co_return co_await RequestWellKnownNameImpl(std::move(name), flags); });
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::ReleaseWellKnownNameSync(DBusWellKnownName name)
  {
    WaitOnAsyncWork<void>(*m_state->strand,
                          [this, name = std::move(name)] { return ReleaseWellKnownNameImpl(std::move(name)); });
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<uint32_t> DBusConnectionImpl<SingleThreaded>::RegisterMessageFilter(
      std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)> callback)
  {
    uint32_t filterID = m_state->messageFilterID++;
    m_state->messageFilters.emplace(filterID, std::move(callback));
    co_return filterID;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::UnregisterMessageFilter(uint32_t filterID)
  {
    m_state->messageFilters.erase(filterID);
    co_return;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReceiveIncomingMessages(
      std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)> callback)
  {
    m_state->onIncomingSignal.push_back(std::move(callback));
    co_return;
  }

  template <bool SingleThreaded>
  std::vector<DBusWellKnownName> DBusConnectionImpl<SingleThreaded>::GetWellKnownNames() const
  {
    auto vec{m_state->nameCache->GetWellKnownNames(m_state->uniqueConnection.value().GetName())};
    vec.erase(vec.begin());
    std::vector<DBusWellKnownName> wellKnownNames;
    std::ranges::transform(vec, std::back_inserter(wellKnownNames),
                           [](std::string const& str) { return DBusWellKnownName{str}; });
    return wellKnownNames;
  }

  template <bool SingleThreaded>
  bool DBusConnectionImpl<SingleThreaded>::IsConnected() const
  {
    return m_state->connectionReady;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<boost::signals2::connection> DBusConnectionImpl<SingleThreaded>::OnDisconnected(
      std::function<void()> callback)
  {
    co_return m_state->onDisconnected.connect(std::move(callback));
  }

  template <bool SingleThreaded>
  void DBusConnectionImpl<SingleThreaded>::SimulateConnectionLoss()
  {
    LOG_TRACE(LOGGER, "Simulating loss of the connection to the dbus-daemon");

    if (m_state->socket.is_open())
    {
      boost::asio::co_spawn(
          m_state->activeContext,
          [this]() -> boost::asio::awaitable<void>
          {
            // Hard shutdown the socket, this should cause the HandleConnectionLost() function to get called
            boost::system::error_code ec;
            std::ignore = m_state->socket.shutdown(boost::asio::local::stream_protocol::socket::shutdown_both, ec);
            co_return;
          },
          boost::asio::detached);
    }
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusConnectionImpl<SingleThreaded>::ReadLoop()
  {
    struct Buffer
    {
      MessageBuffer data;
      std::optional<MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t, uint32_t>>
          currentHeader;
      uint32_t currSize;
      uint32_t nrOfRequiredBytesForFullMessage;
      uint32_t nrOfPaddingBytesAfterHeader;
      uint32_t currCapacity;

      Buffer()
        : currSize()
        , nrOfRequiredBytesForFullMessage()
        , currCapacity(4096)
      {
        data = AllocateMessageBuffer(currCapacity, currCapacity);
      }

      // Checks if we have enough bytes to parse a full message.
      // This is done by parsing the first 16 bytes (if available and not already parsed),
      // calculating the amount of bytes required and then returning true or false
      bool ReadyToParse()
      {
        // We need at least 16 bytes (FIRST_HEADER_PART_SIZE) to know how many bytes this message contains
        // We need the first u32 for the messageLength + final u32 for the header field length
        if (currSize < FIRST_HEADER_PART_SIZE)
        {
          return false;
        }

        if (!currentHeader.has_value())
        {
          currentHeader = UnmarshalDBusType<
              MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t, uint32_t>>(
              std::span<byte const>{data.get(), FIRST_HEADER_PART_SIZE}, "yyyyuuu");

          // fullHeaderLength is array length + first 16 bytes + padding to actual message
          uint32_t fullHeaderLength{currentHeader->GetType<6>() + FIRST_HEADER_PART_SIZE};
          nrOfPaddingBytesAfterHeader = AddPaddingToSize(fullHeaderLength, DBUS_MESSAGE_BODY_ALIGNMENT);

          // Full message length is full header + padding + message length u32
          nrOfRequiredBytesForFullMessage = currentHeader->GetType<4>() + fullHeaderLength;
        }

        if (currCapacity < nrOfRequiredBytesForFullMessage)
        {
          MessageBuffer newBuff = AllocateMessageBuffer(nrOfRequiredBytesForFullMessage, currCapacity);
          std::memcpy(newBuff.get(), data.get(), currSize);
          data = std::move(newBuff);
          return false;
        }

        // Do we have enough bytes in our buffer to parse a full message?
        return currSize >= nrOfRequiredBytesForFullMessage;
      }

      MessageBuffer ReleaseBuffer()
      {
        MessageBuffer buffToReturn;
        uint32_t remainingBuffSize{currSize - nrOfRequiredBytesForFullMessage};

        if (remainingBuffSize == 0)
        {
          buffToReturn = std::move(data);
          currCapacity = 4096;
          data = AllocateMessageBuffer(currCapacity, currCapacity);
          currSize = 0;
        }
        else
        {
          currCapacity = remainingBuffSize;
          currSize = remainingBuffSize;
          MessageBuffer newData{AllocateMessageBuffer(currCapacity, currCapacity)};
          std::memcpy(newData.get(), data.get() + nrOfRequiredBytesForFullMessage, currSize);

          buffToReturn = std::move(data);
          data = std::move(newData);
        }

        return buffToReturn;
      }

      void ResetBuffer()
      {
        currentHeader.reset();
        nrOfRequiredBytesForFullMessage = 0;
        nrOfPaddingBytesAfterHeader = 0;
      }
    };

    struct EOFReached
    {
    };

    std::shared_ptr<InternalState> state = m_state;
    Buffer buffer;
    bool shouldWait = false;

    while (!state->shouldQuit)
    {
      try
      {
        std::vector<UnixFD> unixFDs{};

        // Keep reading in data from the socket until we've read at least 1 full message
        while (!buffer.ReadyToParse())
        {
          iovec iov{.iov_base = buffer.data.get() + buffer.currSize, .iov_len = buffer.currCapacity - buffer.currSize};
          // Buffer needs to be aligned to cmsghdr as CMSG_FIRSTHDR will be reusing this buffer as if it were
          // a 'cmsghdr' structure
          alignas(cmsghdr) char ancillaryDataBuff[CXXBUS_MAX_NR_UNIX_FDS * CMSG_SPACE(sizeof(int32_t))];

          msghdr msg{};
          msg.msg_iov = &iov;
          msg.msg_iovlen = 1;
          msg.msg_control = ancillaryDataBuff;
          msg.msg_controllen = sizeof(ancillaryDataBuff);

          ssize_t readBytes{};

          // Read data from the socket.
          while (true)
          {
            if (shouldWait)
            {
              co_await state->socket.async_wait(boost::asio::local::stream_protocol::socket::wait_read,
                                                boost::asio::use_awaitable);
              shouldWait = false;
            }

            readBytes = ::recvmsg(state->socket.native_handle(), &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
            if (readBytes > 0)
            {
              // We read data, we can quit this inner loop
              break;
            }

            if (readBytes == 0)
            {
              // Socket is closed
              throw EOFReached{};  // Not ideal ... Named loops would be great here
            }

            // 'readBytes' is '-1', so something went wrong

            if (errno == EINTR)
            {
              // the receive was interrupted by a signal
              continue;
            }

            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
              // No data available, wait until we have something to do
              shouldWait = true;
              continue;
            }

            LOG_ERROR(LOGGER, "Failed to read data from the socket: {}", ::strerror(errno));
            throw ReadError{std::format("Failed to read data from the socket: {}", ::strerror(errno))};
          }  // End of inner loop that reads any amount of data from the socket

          // If we read less data than we have available in our buffer that means we currently exhausted
          // all data on the socket, so we should wait until we get more data
          shouldWait = static_cast<size_t>(readBytes) < iov.iov_len;

          // Update our buffer pointer
          buffer.currSize += readBytes;

          int32_t fds[CXXBUS_MAX_NR_UNIX_FDS]{};
          size_t nrOfFDs{};
          // Collect any ancillary data if there is any
          cmsghdr* header{CMSG_FIRSTHDR(&msg)};
          while (header != nullptr)
          {
            if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS)
            {
              // Ancillary data
              // Calculate the amount of Unix FDs in the CMSG data structure
              // 'cmsg_len' is the length of the ENTIRE control message (cmsg) including:
              //    the 'cmsghdr'
              //    any potential padding
              //    the actual data
              // So to get the actual amount of data we need to use the 'CMSG_LEN' macro as that would give us the
              // 'cmsg_len' value, but if we put in '0' then we have no data, so we'll know exactly how much data we
              // have if we subtract our full size - a size with no data finally, we divide by 'sizeof(int)' as our FDs
              // are integers
              nrOfFDs = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int32_t);
              std::memcpy(fds, CMSG_DATA(header), nrOfFDs * sizeof(int32_t));
            }

            // Check the next header
            header = CMSG_NXTHDR(&msg, header);
          }

          for (size_t i{}; i < nrOfFDs; ++i)
          {
            unixFDs.push_back(UnixFD{fds[i]});
          }
        }  // End of the loop that reads data from the socket until we have a full message

        // We have a full message to parse!

        uint32_t headerFieldArrLength = buffer.currentHeader->template GetType<6>();

        MessageBuffer fullMessage{buffer.ReleaseBuffer()};
        std::span<byte const> headerPart{fullMessage.get(),
                                         fullMessage.get() + FIRST_HEADER_PART_SIZE + headerFieldArrLength};

        IncomingDBusMessage message{
            DBusMessageHeader{headerPart, buffer.currentHeader->template GetType<5>(),
                              static_cast<DBusMessageType>(buffer.currentHeader->template GetType<1>()),
                              headerFieldArrLength, buffer.currentHeader->template GetType<4>()},
            std::move(fullMessage), FIRST_HEADER_PART_SIZE + headerFieldArrLength + buffer.nrOfPaddingBytesAfterHeader,
            std::move(unixFDs)};

        boost::asio::co_spawn(state->activeContext, HandleReadMessage(std::move(message)), boost::asio::detached);

        buffer.ResetBuffer();
      }
      catch (boost::system::system_error const& ex)
      {
        if (state->shouldQuit)
        {
          break;
        }

        if ((ex.code().category().name() == std::string{"asio.channel"} && ex.code().value() == 1) ||
            (ex.code().category().name() == std::string{"system"} && ex.code().value() == 125) ||
            (ex.code().category().name() == std::string{"asio.misc"} && ex.code().value() == 2))
        {
          // Channel closed, exit the loop
          // Operation cancelled. Exit the loop
          // EOF. Exit the loop
        }
        else
        {
          LOG_ERROR(LOGGER, "Read loop lost connection to dbus-daemon: {}", ex.what());
        }

        boost::asio::co_spawn(state->activeContext, HandleConnectionLost(), boost::asio::detached);
        break;
      }
      catch (EOFReached const&)
      {
        // EOF. Exit the loop
        boost::asio::co_spawn(state->activeContext, HandleConnectionLost(), boost::asio::detached);
        break;
      }
      catch (std::exception const& ex)
      {
        LOG_ERROR(LOGGER, "Error occured in message read loop: {}", ex.what());
      }
    }

    LOG_TRACE(LOGGER, "Read Loop is quitting gracefully");
    state->readLoopFinished.async_send(boost::system::error_code{}, boost::asio::detached);
  }

  inline constexpr WellKnownNameFlag operator|(WellKnownNameFlag a, WellKnownNameFlag b) noexcept
  {
    return static_cast<WellKnownNameFlag>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
  }
}  // namespace cxxbus
