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

#include "DBusServer.h"

#include <boost/asio/awaitable.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/system/detail/error_code.hpp>
#include <exception>
#include <filesystem>

#include "DBusConnection.h"
#include "Log.h"

namespace cxxbus
{
  namespace
  {
    std::string GenerateRandomFile(std::string const& address)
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
  }  // namespace

  DBusServer::DBusServer(boost::asio::io_context& ioContext, std::string const& address)
    : m_state{std::make_shared<DBusServer::State>()}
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

  DBusServer::~DBusServer()
  {
    std::filesystem::remove(m_state->address);
  }

  boost::asio::awaitable<void> DBusServer::Close()
  {
    for (std::variant<std::shared_ptr<DBusConnectionImpl<true>>, std::shared_ptr<DBusConnectionImpl<false>>> const&
             conn : m_state->connections)
    {
      co_await std::visit([](auto const& c) -> boost::asio::awaitable<void> { return c->Close(); }, conn);
    }
    m_state->connections.clear();
  }

  std::string const& DBusServer::GetEndpoint() const
  {
    return m_state->address;
  }

  boost::asio::awaitable<void> DBusServer::AcceptLoop(std::shared_ptr<DBusServer::State> state,
                                                      boost::asio::io_context& ioContext)
  {
    LOG_TRACE(LOGGER, "Unix Socket will be spawned at {}", state->address);

    boost::asio::local::stream_protocol::endpoint endpoint{state->address};
    boost::asio::local::stream_protocol::acceptor acceptor{ioContext, endpoint};

    auto socket = co_await acceptor.async_accept(boost::asio::use_awaitable);

    // TODO: Forward a template here
    state->connections.push_back(co_await DBusConnectionImpl<true>::CreateServer(ioContext, std::move(socket)));
    co_return;
  }

}  // namespace cxxbus
