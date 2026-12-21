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

#include <boost/asio/awaitable.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/system/detail/error_code.hpp>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "DBusConnection.h"
#include "Log.h"

namespace cxxbus
{
  template <bool>
  class DBusConnectionImpl;

  template <bool SingleThreaded>
  class DBusServer
  {
   public:
    struct State
    {
      State(boost::asio::io_context& ioContext)
        : address{}
        , connections{}
        , onConnected{}
        , connectedChannel{ioContext, 10}
      {
      }

      std::string address;
      std::vector<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>> connections;
      std::function<void(std::shared_ptr<DBusConnectionImpl<SingleThreaded>> conn)> onConnected;
      boost::asio::experimental::channel<void(boost::system::error_code,
                                              std::shared_ptr<DBusConnectionImpl<SingleThreaded>>)>
          connectedChannel;
    };

   private:
    std::shared_ptr<State> m_state;

   private:
    boost::asio::awaitable<void> AcceptLoop(std::shared_ptr<DBusServer::State> state,
                                            boost::asio::io_context& ioContext);
    std::string GenerateRandomFile(std::string const& address);

   public:
    DBusServer(boost::asio::io_context& ioContext, std::string const& address);
    ~DBusServer();

    boost::asio::awaitable<void> Close();

    void SetOnConnected(std::function<void(std::shared_ptr<DBusConnectionImpl<SingleThreaded>>)> func);
    boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>> WaitOnConnection();

    std::string const& GetEndpoint() const;
  };

  template <bool SingleThreaded>
  DBusServer<SingleThreaded>::DBusServer(boost::asio::io_context& ioContext, std::string const& address)
    : m_state{std::make_shared<DBusServer::State>(ioContext)}
  {
    m_state->address = GenerateRandomFile(address);

    boost::asio::co_spawn(ioContext, AcceptLoop(m_state, ioContext),
                          [](std::exception_ptr p)
                          {
                            if (!p) return;

                            try
                            {
                              std::rethrow_exception(p);
                            }
                            catch (std::exception const& e)
                            {
                              LOG_ERROR(LOGGER, "Error while accepting connection: {}", e.what());
                            }
                          });
  }

  template <bool SingleThreaded>
  DBusServer<SingleThreaded>::~DBusServer()
  {
    std::filesystem::remove(m_state->address);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusServer<SingleThreaded>::Close()
  {
    for (std::shared_ptr<DBusConnectionImpl<SingleThreaded>> const& conn : m_state->connections)
    {
      co_await conn->Close();
    }
    m_state->connections.clear();
  }

  template <bool SingleThreaded>
  std::string const& DBusServer<SingleThreaded>::GetEndpoint() const
  {
    return m_state->address;
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<void> DBusServer<SingleThreaded>::AcceptLoop(std::shared_ptr<DBusServer::State> state,
                                                                      boost::asio::io_context& ioContext)
  {
    LOG_TRACE(LOGGER, "Unix Socket will be spawned at {}", state->address);

    boost::asio::local::stream_protocol::endpoint endpoint{state->address};
    boost::asio::local::stream_protocol::acceptor acceptor{ioContext, endpoint};

    auto socket = co_await acceptor.async_accept(boost::asio::use_awaitable);

    state->connections.push_back(
        co_await DBusConnectionImpl<SingleThreaded>::CreateServer(ioContext, std::move(socket)));
    if (state->onConnected)
    {
      state->onConnected(state->connections.back());
    }
    co_await state->connectedChannel.async_send(boost::system::error_code{}, state->connections.back(),
                                                boost::asio::use_awaitable);

    co_return;
  }

  template <bool SingleThreaded>
  void DBusServer<SingleThreaded>::SetOnConnected(
      std::function<void(std::shared_ptr<DBusConnectionImpl<SingleThreaded>>)> func)
  {
    m_state->onConnected = std::move(func);
  }

  template <bool SingleThreaded>
  boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>>
  DBusServer<SingleThreaded>::WaitOnConnection()
  {
    co_return co_await m_state->connectedChannel.async_receive(boost::asio::use_awaitable);
  }

  template <bool SingleThreaded>
  std::string DBusServer<SingleThreaded>::GenerateRandomFile(std::string const& address)
  {
    std::filesystem::path basepath{address};
    int index{1};
    while (true)
    {
      std::filesystem::path filename{std::format("cxxbus-socket-{}", index++)};
      if (!std::filesystem::exists(basepath / filename))
      {
        return basepath / filename;
      }
    }
  }
}  // namespace cxxbus
