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
#include <string>
#include <variant>
#include <vector>

namespace cxxbus
{
  template <bool>
  class DBusConnectionImpl;

  // TODO: Make this also templated like DBusConnection
  class DBusServer
  {
   public:
    struct State
    {
      std::string address;
      std::vector<std::variant<std::shared_ptr<DBusConnectionImpl<true>>, std::shared_ptr<DBusConnectionImpl<false>>>>
          connections;
    };

   private:
    std::shared_ptr<State> m_state;

   private:
    boost::asio::awaitable<void> AcceptLoop(std::shared_ptr<DBusServer::State> state,
                                            boost::asio::io_context& ioContext);

   public:
    DBusServer(boost::asio::io_context& ioContext, std::string const& address);
    ~DBusServer();

    boost::asio::awaitable<void> Close();

    std::string const& GetEndpoint() const;
  };
}  // namespace cxxbus
