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

#include <sys/types.h>
#include <unistd.h>

#include <boost/asio.hpp>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/experimental/channel.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/strand.hpp>
#include <boost/signals2.hpp>
#include <boost/system/detail/error_code.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "DBusMatchRule.h"
#include "DBusMessage.h"
#include "DBusNameCache.h"
#include "DBusTypes.h"
#include "IncomingDBusMessage.h"

namespace cxxbus
{
#ifndef CXXBUS_MAX_CONCURRENT_MESSAGES
#define CXXBUS_MAX_CONCURRENT_MESSAGES 56
#endif

  enum class MessageHandled
  {
    YES,
    NO
  };

  enum class WellKnownNameFlag : uint8_t
  {
    NONE = 0x00,

    // If this flag is specified when requesting a new well-known name, then another application can take over ownership
    // of our acquired well-known name
    // if they set the REPLACE_EXISTING flag
    ALLOW_REPLACEMENT = 0x01,

    // When requesting a new name, try to replace the current owner of the name if there is one. If this flag is not
    // set and there is a current owner of the requested name, then our request gets put in a queue.
    // Using this flag results in jumping the queue and immediatelly grabbing the name if it becomes available.
    REPLACE_EXISTING = 0x02,

    // Without this flag, if a name is requested that is already owned, the requesting application will be placed in a
    // queue to own the name
    // when the current owner gives it up.
    // If this flag is not specified, the application will not be put in the queue, and the name request will simply
    // fail
    DO_NOT_QUEUE = 0x04,
  };

  enum class RequestNameResult : uint8_t
  {
    // The requested name has been acquired, replacing any previous owner (if any).
    // Per DBus Spec, the conventional name is DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER
    ACQUIRED = 0x01,

    // The requested name already has an owner. 'DO_NOT_QUEUE' was specified by us and either we did not specify
    // 'REPLACE_EXISTING' or the current owner did not specify 'ALLOW_REPLACEMENT'.
    // Per DBus Spec, the conventional name is DBUS_REQUEST_NAME_REPLY_IN_QUEUE
    QUEUED = 0x02,

    // The requested name already has an owner. 'DO_NOT_QUEUE' was specified by us and either 'ALLOW_REPLACEMENT' was
    // not specified by the current owner or we did not specify 'REPLACE_EXISTING'
    // Per DBus Spec, the conventional name is DBUS_REQUEST_NAME_REPLY_EXISTS
    NOT_QUEUED_NOT_RECEIVED = 0x03,

    // We're already the owner of this name.
    // Per DBus Spec, the conventional name is DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER
    ALREADY_OWNER = 0x04
  };

  class InvalidAddressError : public std::runtime_error
  {
   public:
    using std::runtime_error::runtime_error;
  };

  template <bool>
  class DBusServer;

  template <bool SingleThreaded /* = true */>
  class DBusConnectionImpl : public std::enable_shared_from_this<DBusConnectionImpl<SingleThreaded>>
  {
   private:
    friend class DBusNameCache<SingleThreaded>;
    friend class DBusServer<SingleThreaded>;

   public:
    struct MatchRuleInfo
    {
      DBusMatchRule rule;
      std::vector<std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)>> callback;
      bool executeOnUserContext;
    };

    struct ChannelInfo
    {
      boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)> channel;
      uint32_t serial;
      bool ready;
    };

    struct DontHopTag
    {
    };
    constexpr static DontHopTag DONT_HOP{};

   private:
    struct InternalState
    {
      std::shared_ptr<boost::asio::io_context> ioContext;

      // Store channels to make our 'SendMessage' be awaitable
      std::vector<ChannelInfo> replyChannels;
      std::unordered_map<
          uint32_t,
          std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)>>>
          fallbackReplyChannels;

      std::vector<std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)>> onIncomingSignal;
      std::unordered_map<uint32_t, std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)>>
          messageFilters;
      uint32_t messageFilterID;

      boost::signals2::signal<void()> onDisconnected;

      bool connectionReady;
      boost::asio::experimental::channel<void(boost::system::error_code)> connectionCompleted;
      int nrOfWaiters;  // Number of coroutines waiting for the connection to be ready

      std::unique_ptr<boost::asio::strand<typename boost::asio::io_context::executor_type>> strand;
      boost::asio::local::stream_protocol::socket socket;
      std::optional<DBusUniqueConnectionName> uniqueConnection;
      uint32_t serial;
      std::vector<MatchRuleInfo> matchRules;
      std::shared_ptr<DBusNameCache<SingleThreaded>> nameCache;
      std::unordered_map<std::string,
                         std::vector<std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)>>>
          objectPathHandlers;
      boost::asio::experimental::channel<void(boost::system::error_code, IncomingDBusMessage)> messageProducer;

      // Thread Info
      std::mutex mutex;
      std::unique_ptr<boost::asio::executor_work_guard<typename boost::asio::io_context::executor_type>> workGuard;
      std::shared_ptr<std::thread> ioThread;

      boost::asio::any_io_executor activeContext;

      bool shouldQuit;
      boost::asio::experimental::channel<void(boost::system::error_code)> readLoopFinished;
    };

   private:
    std::shared_ptr<InternalState> m_state;
    boost::asio::io_context& m_userIOContext;

   private:
    boost::asio::awaitable<void> AuthenticateDBusConnectionImpl();
    boost::asio::awaitable<void> ReceiveDBusAuthImpl();
    boost::asio::awaitable<void> Connect(std::optional<BusType> busType,
                                         std::optional<DBusWellKnownName> wellKnownNameToRequest,
                                         std::optional<std::string> address);
    boost::asio::awaitable<void> SetupServer();
    boost::asio::awaitable<void> SendLoop();
    boost::asio::awaitable<void> ReadLoop();
    boost::asio::awaitable<void> HandleReadMessage(IncomingDBusMessage message);
    boost::asio::awaitable<void> HandleReply(IncomingDBusMessage message);

    boost::asio::awaitable<void> CloseData();
    void CloseDataSync();

    boost::asio::awaitable<void> HandleConnectionLost();

    boost::asio::awaitable<void> ConsumeMessages();

   private:
    DBusConnectionImpl(boost::asio::io_context& ioService);
    DBusConnectionImpl(boost::asio::io_context& ioService, boost::asio::local::stream_protocol::socket socket);

    static boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl<SingleThreaded>>> CreateServer(
        boost::asio::io_context& ioContext, boost::asio::local::stream_protocol::socket socket);

    // Does not wait for the connection to be ready -> Can be used internally to set up the connection.
    // Prefer 'SendMessage()' whenever possible
    boost::asio::awaitable<std::optional<IncomingDBusMessage>> SendMessageInternal(DBusMessage&& message);

    boost::asio::awaitable<IncomingDBusMessage> SendMessageImpl(DBusMessage message);
    boost::asio::awaitable<void> SendMessageNoReplyImpl(DBusMessage message);
    boost::asio::awaitable<RequestNameResult> RequestWellKnownNameImpl(DBusWellKnownName name, WellKnownNameFlag flags);
    boost::asio::awaitable<void> ReleaseWellKnownNameImpl(DBusWellKnownName name);
    boost::asio::awaitable<void> AddMatchRuleImpl(
        DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback,
        bool executeOnUserContext);
    boost::asio::awaitable<void> RemoveMatchRuleImpl(DBusMatchRule rule);
    boost::asio::awaitable<void> CloseImpl();
    boost::asio::awaitable<void> RegisterObjectPathHandlerImpl(
        ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback);
    boost::asio::awaitable<void> UnregisterObjectPathHandlerImpl(ObjectPath path);

    boost::asio::awaitable<IncomingDBusMessage> SendMessage(DBusMessage message, DontHopTag);
    boost::asio::awaitable<void> AddMatchRule(
        DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback,
        DontHopTag);
    boost::asio::awaitable<void> AddMatchRule(
        DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback,
        bool executeOnUserContext);
    boost::asio::awaitable<void> RemoveMatchRule(DBusMatchRule rule, DontHopTag);
    boost::asio::awaitable<void> RequestWellKnownName(DBusWellKnownName name, DontHopTag);
    boost::asio::awaitable<void> ReleaseWellKnownName(DBusWellKnownName name, DontHopTag);
    boost::asio::awaitable<void> Close(DontHopTag);

   public:
    ~DBusConnectionImpl();
    boost::asio::awaitable<void> Close();
    void CloseSync();

    // Creates a DBus Connection to the dbus-daemon on either the Session Bus or the System Bus.
    // if `wellKnownName` is provided the connection will automatically request that name from the dbus-daemon
    // after connecting.
    // The environment variables 'DBUS_SESSION_BUS_ADDRESS' or 'DBUS_SYSTEM_BUS_ADDRESS' are read out depending on the
    // provided `busType` parameter AND whether or not the `address` parameter is set or not. If set, that address must
    // be *connectable* and will be used.
    // If the read out address is not *connectable*
    // (https://dbus.freedesktop.org/doc/dbus-specification.html#addresses:~:text=test2-,Some,address%2E,-Some)
    // an exception will be thrown and no connection will be made.
    static boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl>> Create(
        boost::asio::io_context& ioService, std::optional<DBusWellKnownName> wellKnownName, BusType busType,
        std::optional<std::string> address = std::nullopt);
    static std::shared_ptr<DBusConnectionImpl> CreateDetached(
        boost::asio::io_context& ioService, std::optional<DBusWellKnownName> wellKnownName,
        std::function<boost::asio::awaitable<void>()> onConnectedCallback, BusType busType,
        std::optional<std::string> address = std::nullopt);
    static std::shared_ptr<DBusConnectionImpl> CreateSync(boost::asio::io_context& ioService,
                                                          std::optional<DBusWellKnownName> wellKnownName,
                                                          BusType busType,
                                                          std::optional<std::string> address = std::nullopt);

    // Start a DBus P2P (peer-to-peer) server on the provided *listenable* address.
    // A unix socket will be spawned on the provided address on which a client can connect.
    // The
    // (https://dbus.freedesktop.org/doc/dbus-specification.html#addresses:~:text=address%2E-,Some,number%29%2E)
    static std::unique_ptr<DBusServer<SingleThreaded>> Listen(boost::asio::io_context& ioContext,
                                                              std::string const& directory);

    // Connect to a DBus P2P (peer-to-peer) server on the provided *connectable* address.
    // (https://dbus.freedesktop.org/doc/dbus-specification.html#addresses:~:text=test2-,Some,address%2E,-Some)
    static boost::asio::awaitable<std::shared_ptr<DBusConnectionImpl>> ConnectP2P(boost::asio::io_context& ioService,
                                                                                  std::string address);

    // Receive messages on a specific object path
    boost::asio::awaitable<void> RegisterObjectPathHandler(
        ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback);
    boost::asio::awaitable<void> UnregisterObjectPathHandler(ObjectPath path);
    void RegisterObjectPathHandlerSync(
        ObjectPath path, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback);
    void UnregisterObjectPathHandlerSync(ObjectPath path);
    // Register a filter that will filter incoming messages before dispatching them to object path handlers
    boost::asio::awaitable<uint32_t> RegisterMessageFilter(
        std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)> callback);
    boost::asio::awaitable<void> UnregisterMessageFilter(uint32_t filterID);

    boost::asio::awaitable<void> ReceiveIncomingMessages(
        std::function<boost::asio::awaitable<MessageHandled>(IncomingDBusMessage const&)> callback);

    boost::asio::awaitable<void> AddMatchRule(
        DBusMatchRule rule, std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback);
    boost::asio::awaitable<void> RemoveMatchRule(DBusMatchRule rule);

    void AddMatchRuleSync(DBusMatchRule rule,
                          std::function<boost::asio::awaitable<void>(IncomingDBusMessage const&)> callback);
    void RemoveMatchRuleSync(DBusMatchRule rule);

    boost::asio::awaitable<IncomingDBusMessage> SendMessage(DBusMessage&& message);
    boost::asio::awaitable<IncomingDBusMessage> SendMessage(DBusMessage const& message);
    boost::asio::awaitable<void> SendMessageNoReply(DBusMessage message);

    IncomingDBusMessage SendMessageSync(DBusMessage message);
    void SendMessageNoReplySync(DBusMessage message);

    boost::asio::awaitable<RequestNameResult> RequestWellKnownName(DBusWellKnownName name, WellKnownNameFlag flags);
    boost::asio::awaitable<void> ReleaseWellKnownName(DBusWellKnownName name);

    RequestNameResult RequestWellKnownNameSync(DBusWellKnownName name, WellKnownNameFlag flags);
    void ReleaseWellKnownNameSync(DBusWellKnownName name);

    std::vector<DBusWellKnownName> GetWellKnownNames() const;

    bool IsConnected() const;

    boost::asio::awaitable<boost::signals2::connection> OnDisconnected(std::function<void()> callback);

    // This is a hack to simulate a connection loss for testing purposes
    void SimulateConnectionLoss();
  };

  using DBusConnection = DBusConnectionImpl<true>;
  using MultithreadedDBusConnection = DBusConnectionImpl<false>;
}  // namespace cxxbus

#include "DBusConnection.txx"
