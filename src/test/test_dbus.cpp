#include <gtest/gtest.h>

#include <algorithm>
#include <boost/asio.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/experimental/basic_channel.hpp>
#include <boost/asio/experimental/channel.hpp>
#include <boost/asio/system_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/system/detail/error_code.hpp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>

#include "src/DBus.h"
#include "src/DBusConnection.h"
#include "src/DBusMatchRule.h"
#include "src/DBusMessage.h"
#include "src/DBusServer.h"
#include "src/DBusTypes.h"
#include "src/IncomingDBusMessage.h"
#include "src/Log.h"

using namespace cxxbus;

using namespace std::chrono_literals;
using namespace std::string_literals;

namespace
{
  IncomingDBusMessage MakeSignalMessage(std::string const& param)
  {
    auto [serializedParam, _] = MarshalDBusType(param);
    std::vector<byte> fullMessageBytes{
        'l',  0x04, 0x00, 0x01,  // endian, type, flags, version
        0x00, 0x00, 0x00, 0x00,  // body length = TO BE FILLED IN
        0x01, 0x00, 0x00, 0x00,  // serial = 1
        0x3F, 0x00, 0x00, 0x00,  // Header fields length: 63

        0x01, 0x01, 'o',  0x00,  // header field variant for ObjectPath
        0x01, 0x00, 0x00, 0x00,  // object path length: u32 = 1
        '/',  0x00,              // Object path

        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // Padding

        0x02, 0x01, 's',  0x00,                               // Header field variant for Interface
        0x08, 0x00, 0x00, 0x00,                               // String length: u32 = 8
        'c',  'o',  'm',  '.',  'T',  'e',  's',  't', 0x00,  // string

        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // Padding

        0x03, 0x01, 's',  0x00,  // header field variant for Member
        0x01, 0x00, 0x00, 0x00,  // string length: u32 = 1
        'A',  0x00,              // string

        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // Padding

        0x08, 0x01, 'g',  0x00,  // Declare header field variant for Signature
        0x01, 's',  0x00,        // String signature

        0x00  // Padding
    };

    // Fill in body length
    uint32_t paramSize{static_cast<uint32_t>(serializedParam.size())};
    std::memcpy(fullMessageBytes.data() + 4, &paramSize, sizeof(uint32_t));

    // Add serialized data
#if __cpp_lib_containers_ranges
    fullMessageBytes.append_range(serializedParam);
#else
    fullMessageBytes.insert(fullMessageBytes.end(), serializedParam.begin(), serializedParam.end());
#endif

    auto headerData =
        UnmarshalDBusType<MultipleCompleteTypes<uint8_t, uint8_t, uint8_t, uint8_t, uint32_t, uint32_t, uint32_t>>(
            std::ranges::to<std::vector>(fullMessageBytes | std::views::take(FIRST_HEADER_PART_SIZE)), "yyyyuuu");
    uint32_t const messageLength = headerData.GetType<4>();
    uint32_t const headerFieldArrLength = headerData.GetType<6>();
    uint32_t const serial = headerData.GetType<5>();
    DBusMessageType const messageType = static_cast<DBusMessageType>(headerData.GetType<1>());

    uint32_t remainingSizeToRead{FIRST_HEADER_PART_SIZE + headerFieldArrLength};
    uint32_t nrOfPaddingBytes = AddPaddingToSize(remainingSizeToRead, DBUS_MESSAGE_BODY_ALIGNMENT);

    MessageBuffer fullMessage{new byte[fullMessageBytes.size()]{},
                              MessageBufferDeleter{MessageBufferDeleter::NotPartOfPoolTag}};
    std::memcpy(fullMessage.get(), fullMessageBytes.data(), fullMessageBytes.size());

    return IncomingDBusMessage{
        DBusMessageHeader{
            std::span<byte const>{fullMessage.get(), fullMessage.get() + FIRST_HEADER_PART_SIZE + headerFieldArrLength},
            serial, messageType, headerFieldArrLength, messageLength},
        std::move(fullMessage), FIRST_HEADER_PART_SIZE + headerFieldArrLength + nrOfPaddingBytes};
  }

}  // namespace

template <typename T>
struct DBusConnectionTestSuite : ::testing::Test
{
 public:
  boost::asio::io_context ioService;
  std::function<boost::asio::awaitable<void>()> coroutineToRun;
  std::shared_ptr<T> conn;

  void SetUp() override
  {
    // Setup code here.
  }

  void TearDown() override
  {
    EXPECT_NO_THROW(boost::asio::co_spawn(
        ioService,
        [this]() -> boost::asio::awaitable<void>
        {
          co_await this->coroutineToRun();
          LOG_TRACE(LOGGER, "Finished running coroutine");

          if (this->conn != nullptr)
          {
            LOG_TRACE(LOGGER, "Closing DBus connection");
            co_await this->conn->Close();
            LOG_TRACE(LOGGER, "Connection has {} references", this->conn.use_count());
            this->conn.reset();
          }

          auto tempConn = co_await DBusConnection::ConnectToBus(
              this->ioService, BusType::SESSION,
              DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxBusVerifier"}});

          EXPECT_FALSE(
              (co_await tempConn->SendMessage(DBusMessage::Method("NameHasOwner", ObjectPath{"/org/freedesktop/DBus"})
                                                  .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                                  .Destination("org.freedesktop.DBus")
                                                  .Parameter(std::string{"com.dbus.CxxTest"})))
                  .template Get<bool>());

          EXPECT_FALSE(
              (co_await tempConn->SendMessage(DBusMessage::Method("NameHasOwner", ObjectPath{"/org/freedesktop/DBus"})
                                                  .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                                  .Destination("org.freedesktop.DBus")
                                                  .Parameter(std::string{"com.dbus.CxxTest2"})))
                  .template Get<bool>());

          co_await tempConn->Close();
        },
        [](std::exception_ptr e)
        {
          if (e) std::rethrow_exception(e);
        }));

    LOG_TRACE(LOGGER, "Running IOService");
    ioService.run();
  }
};

using Types = ::testing::Types<DBusConnection, MultithreadedDBusConnection>;
TYPED_TEST_SUITE(DBusConnectionTestSuite, Types);

TYPED_TEST(DBusConnectionTestSuite, TestConnectingToDBusDaemon)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    EXPECT_TRUE(this->conn != nullptr);
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestDetectingLostConnectionToDBusDaemon)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    EXPECT_TRUE(this->conn->IsConnected());

    bool disconnected{false};
    co_await this->conn->OnDisconnected([&disconnected]() { disconnected = true; });

    // Simulate the dbus-daemon dying/killing our connection, without needing to spawn and kill a
    // real dbus-daemon process.
    this->conn->SimulateConnectionLoss();

    // Give the read loop a chance to notice the socket failure and report it.
    boost::asio::system_timer timer{this->ioService};
    timer.expires_after(std::chrono::milliseconds(100));
    co_await timer.async_wait(boost::asio::use_awaitable);

    EXPECT_TRUE(disconnected);
    EXPECT_FALSE(this->conn->IsConnected());
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestIntrospectingDBusDaemon)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto reply =
        co_await this->conn->SendMessage(DBusMessage::Method("Introspect", ObjectPath{"/org/freedesktop/DBus"})
                                             .Interface(DBusInterfaceName{"org.freedesktop.DBus.Introspectable"})
                                             .Destination("org.freedesktop.DBus"));

    EXPECT_FALSE(reply.GetHeader().GetSignature().empty());
    EXPECT_EQ(reply.GetHeader().GetSignature(), Signature("s"));
    EXPECT_TRUE(reply.HasArguments());

#ifdef GITHUB_ACTIONS
    EXPECT_EQ(reply.template Get<std::string>(),
              R"(<!DOCTYPE node PUBLIC "-//freedesktop//DTD D-BUS Object Introspection 1.0//EN"
"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd">
<node>
  <interface name="org.freedesktop.DBus">
    <method name="Hello">
      <arg direction="out" type="s"/>
    </method>
    <method name="RequestName">
      <arg direction="in" type="s"/>
      <arg direction="in" type="u"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="ReleaseName">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="StartServiceByName">
      <arg direction="in" type="s"/>
      <arg direction="in" type="u"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="UpdateActivationEnvironment">
      <arg direction="in" type="a{ss}"/>
    </method>
    <method name="NameHasOwner">
      <arg direction="in" type="s"/>
      <arg direction="out" type="b"/>
    </method>
    <method name="ListNames">
      <arg direction="out" type="as"/>
    </method>
    <method name="ListActivatableNames">
      <arg direction="out" type="as"/>
    </method>
    <method name="AddMatch">
      <arg direction="in" type="s"/>
    </method>
    <method name="RemoveMatch">
      <arg direction="in" type="s"/>
    </method>
    <method name="GetNameOwner">
      <arg direction="in" type="s"/>
      <arg direction="out" type="s"/>
    </method>
    <method name="ListQueuedOwners">
      <arg direction="in" type="s"/>
      <arg direction="out" type="as"/>
    </method>
    <method name="GetConnectionUnixUser">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="GetConnectionUnixProcessID">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="GetAdtAuditSessionData">
      <arg direction="in" type="s"/>
      <arg direction="out" type="ay"/>
    </method>
    <method name="GetConnectionSELinuxSecurityContext">
      <arg direction="in" type="s"/>
      <arg direction="out" type="ay"/>
    </method>
    <method name="GetConnectionAppArmorSecurityContext">
      <arg direction="in" type="s"/>
      <arg direction="out" type="s"/>
    </method>
    <method name="ReloadConfig">
    </method>
    <method name="GetId">
      <arg direction="out" type="s"/>
    </method>
    <method name="GetConnectionCredentials">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <property name="Features" type="as" access="read">
      <annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="const"/>
    </property>
    <property name="Interfaces" type="as" access="read">
      <annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="const"/>
    </property>
    <signal name="NameOwnerChanged">
      <arg type="s"/>
      <arg type="s"/>
      <arg type="s"/>
    </signal>
    <signal name="NameLost">
      <arg type="s"/>
    </signal>
    <signal name="NameAcquired">
      <arg type="s"/>
    </signal>
    <signal name="ActivatableServicesChanged">
    </signal>
  </interface>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get">
      <arg direction="in" type="s"/>
      <arg direction="in" type="s"/>
      <arg direction="out" type="v"/>
    </method>
    <method name="GetAll">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="Set">
      <arg direction="in" type="s"/>
      <arg direction="in" type="s"/>
      <arg direction="in" type="v"/>
    </method>
    <signal name="PropertiesChanged">
      <arg type="s" name="interface_name"/>
      <arg type="a{sv}" name="changed_properties"/>
      <arg type="as" name="invalidated_properties"/>
    </signal>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect">
      <arg direction="out" type="s"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Monitoring">
    <method name="BecomeMonitor">
      <arg direction="in" type="as"/>
      <arg direction="in" type="u"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Debug.Stats">
    <method name="GetStats">
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="GetConnectionStats">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="GetAllMatchRules">
      <arg direction="out" type="a{sas}"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Peer">
    <method name="GetMachineId">
      <arg direction="out" type="s"/>
    </method>
    <method name="Ping">
    </method>
  </interface>
</node>
)");
#else
    EXPECT_EQ(reply.template Get<std::string>(),
              R"(<!DOCTYPE node PUBLIC "-//freedesktop//DTD D-BUS Object Introspection 1.0//EN"
"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd">
<node>
  <interface name="org.freedesktop.DBus">
    <method name="Hello">
      <arg direction="out" type="s"/>
    </method>
    <method name="RequestName">
      <arg direction="in" type="s"/>
      <arg direction="in" type="u"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="ReleaseName">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="StartServiceByName">
      <arg direction="in" type="s"/>
      <arg direction="in" type="u"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="UpdateActivationEnvironment">
      <arg direction="in" type="a{ss}"/>
    </method>
    <method name="NameHasOwner">
      <arg direction="in" type="s"/>
      <arg direction="out" type="b"/>
    </method>
    <method name="ListNames">
      <arg direction="out" type="as"/>
    </method>
    <method name="ListActivatableNames">
      <arg direction="out" type="as"/>
    </method>
    <method name="AddMatch">
      <arg direction="in" type="s"/>
    </method>
    <method name="RemoveMatch">
      <arg direction="in" type="s"/>
    </method>
    <method name="GetNameOwner">
      <arg direction="in" type="s"/>
      <arg direction="out" type="s"/>
    </method>
    <method name="ListQueuedOwners">
      <arg direction="in" type="s"/>
      <arg direction="out" type="as"/>
    </method>
    <method name="GetConnectionUnixUser">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="GetConnectionUnixProcessID">
      <arg direction="in" type="s"/>
      <arg direction="out" type="u"/>
    </method>
    <method name="GetAdtAuditSessionData">
      <arg direction="in" type="s"/>
      <arg direction="out" type="ay"/>
    </method>
    <method name="GetConnectionSELinuxSecurityContext">
      <arg direction="in" type="s"/>
      <arg direction="out" type="ay"/>
    </method>
    <method name="ReloadConfig">
    </method>
    <method name="GetId">
      <arg direction="out" type="s"/>
    </method>
    <method name="GetConnectionCredentials">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <property name="Features" type="as" access="read">
      <annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="const"/>
    </property>
    <property name="Interfaces" type="as" access="read">
      <annotation name="org.freedesktop.DBus.Property.EmitsChangedSignal" value="const"/>
    </property>
    <signal name="NameOwnerChanged">
      <arg type="s"/>
      <arg type="s"/>
      <arg type="s"/>
    </signal>
    <signal name="NameLost">
      <arg type="s"/>
    </signal>
    <signal name="NameAcquired">
      <arg type="s"/>
    </signal>
  </interface>
  <interface name="org.freedesktop.DBus.Properties">
    <method name="Get">
      <arg direction="in" type="s"/>
      <arg direction="in" type="s"/>
      <arg direction="out" type="v"/>
    </method>
    <method name="GetAll">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="Set">
      <arg direction="in" type="s"/>
      <arg direction="in" type="s"/>
      <arg direction="in" type="v"/>
    </method>
    <signal name="PropertiesChanged">
      <arg type="s" name="interface_name"/>
      <arg type="a{sv}" name="changed_properties"/>
      <arg type="as" name="invalidated_properties"/>
    </signal>
  </interface>
  <interface name="org.freedesktop.DBus.Introspectable">
    <method name="Introspect">
      <arg direction="out" type="s"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Monitoring">
    <method name="BecomeMonitor">
      <arg direction="in" type="as"/>
      <arg direction="in" type="u"/>
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Peer">
    <method name="GetMachineId">
      <arg direction="out" type="s"/>
    </method>
    <method name="Ping">
    </method>
  </interface>
  <interface name="org.freedesktop.DBus.Debug.Stats">
    <method name="GetStats">
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="GetConnectionStats">
      <arg direction="in" type="s"/>
      <arg direction="out" type="a{sv}"/>
    </method>
    <method name="GetAllMatchRules">
      <arg direction="out" type="a{sas}"/>
    </method>
  </interface>
</node>
)");
#endif
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMethodCall)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto reply =
        co_await this->conn->SendMessage(DBusMessage::Method("NameHasOwner", ObjectPath{"/org/freedesktop/DBus"})
                                             .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                             .Destination("org.freedesktop.DBus")
                                             .Parameter(std::string{"com.dbus.CxxTest"}));
    EXPECT_FALSE(reply.GetHeader().GetSignature().empty());
    EXPECT_EQ(reply.GetHeader().GetSignature(), Signature("b"));
    EXPECT_TRUE(reply.HasArguments());
    EXPECT_EQ(reply.template Get<bool>(), true);
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMatchRule)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});

    bool extensiveMatchRuleTriggered{};
    bool simpleMatchRuleTriggered{};
    DBusMatchRule const extensiveRule{DBusMatchRule::Create()
                                          .Type(DBusMessageType::SIGNAL)
                                          .Member("NameOwnerChanged")
                                          .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                          .Sender(DBusWellKnownName{"org.freedesktop.DBus"})};
    co_await this->conn->AddMatchRule(
        extensiveRule,
        [&extensiveMatchRuleTriggered](IncomingDBusMessage const&) -> boost::asio::awaitable<void>
        {
          extensiveMatchRuleTriggered = true;
          co_return;
        });

    DBusMatchRule const simpleRule{DBusMatchRule::Create().Member("NameOwnerChanged")};
    co_await this->conn->AddMatchRule(
        simpleRule,
        [&simpleMatchRuleTriggered](IncomingDBusMessage const&) -> boost::asio::awaitable<void>
        {
          simpleMatchRuleTriggered = true;
          co_return;
        });

    LOG_DEBUG(LOGGER, "Sending message to trigger NameOwnerChanged signal");
    co_await this->conn->SendMessage(DBusMessage::Method("RequestName", ObjectPath{"/org/freedesktop/DBus"})
                                         .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                         .Destination("org.freedesktop.DBus")
                                         .Parameter(MultipleCompleteTypes<std::string, uint32_t>{
                                             DBusWellKnownName{"com.dbus.CxxTest2"}, static_cast<uint32_t>(0x1)}));

    EXPECT_TRUE(extensiveMatchRuleTriggered);
    EXPECT_TRUE(simpleMatchRuleTriggered);

    LOG_TRACE(LOGGER, "Removing match rules");

    EXPECT_NO_THROW(co_await this->conn->RemoveMatchRule(extensiveRule));
    EXPECT_NO_THROW(co_await this->conn->RemoveMatchRule(simpleRule));
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestGettingErrors)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    DBusMessage message{DBusMessage::Method("RequestName", ObjectPath{"/org/freedesktop/DBus"})
                            .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                            .Destination("org.freedesktop.DBus")
                            .Parameter(MultipleCompleteTypes<std::string, uint32_t>{"boo", 0x01})};

    EXPECT_THROW(co_await this->conn->SendMessage(message), DBusError);

    try
    {
      co_await this->conn->SendMessage(message);
    }
    catch (DBusError const& ex)
    {
      EXPECT_EQ(ex.GetErrorName(), "org.freedesktop.DBus.Error.InvalidArgs");
#ifdef GITHUB_ACTIONS
      EXPECT_EQ(ex.GetErrorReason(), "Requested bus name \"boo\" is not valid");
#else
      EXPECT_EQ(ex.GetErrorReason(), "The name is not a valid well-known name");
#endif
    }
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestReplying)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    LOG_INFO(LOGGER, "Making first connection");
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    LOG_INFO(LOGGER, "Making second connection");
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"}});

    co_await conn2->ReceiveIncomingMessages(
        [conn2](IncomingDBusMessage const& message) -> boost::asio::awaitable<MessageHandled>
        {
          // wtf we just got something sent SO stupid. Let's send a reply error back
          LOG_DEBUG(LOGGER, "Connection2 received the message, returning an error");
          co_await conn2->SendMessageNoReply(
              DBusMessage::Error(message, DBusErrorName{"com.you.Stupid"}, "lol you're so stupid"));
          co_return MessageHandled::YES;
        });

    co_await conn2->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Method"},
        [conn2](IncomingDBusMessage const& message) -> boost::asio::awaitable<void>
        {
          LOG_TRACE(LOGGER, "Connection2 received the Method call. Returning a reply");
          co_await conn2->SendMessageNoReply(DBusMessage::Reply(message).Parameter(
              MultipleCompleteTypes<std::string, uint32_t>{"Hello from connection2", 42}));
        });

    LOG_DEBUG(LOGGER, "Sending a message from connection1 to connection2");
    EXPECT_THROW(co_await this->conn->SendMessage(
                     DBusMessage::Method("Wow", ObjectPath{"/com/dbus/CxxTest2"}).Destination("com.dbus.CxxTest2")),
                 DBusError);
    try
    {
      co_await this->conn->SendMessage(
          DBusMessage::Method("Wow", ObjectPath{"/com/dbus/CxxTest2"}).Destination("com.dbus.CxxTest2"));
    }
    catch (DBusError const& ex)
    {
      EXPECT_EQ(ex.GetErrorName(), "com.you.Stupid");
      EXPECT_EQ(ex.GetErrorReason(), "lol you're so stupid");
    }

    LOG_DEBUG(LOGGER, "Sending a final message from connection1 to connection2");
    EXPECT_EQ(
        ((co_await this->conn->SendMessage(
              DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"}).Destination("com.dbus.CxxTest2")))
             .template Get<MultipleCompleteTypes<std::string, uint32_t>>()),
        (MultipleCompleteTypes<std::string, uint32_t>{"Hello from connection2", 42}));

    co_await conn2->Close();
    LOG_TRACE(LOGGER, "Finished closing 2nd connection");
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestEmittingSignal)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"}});

    std::shared_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> chann{
        std::make_shared<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 1)};
    std::shared_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> chann2{
        std::make_shared<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 1)};
    bool structSignalEmitted{};
    bool mapSignalEmitted{};
    co_await conn2->AddMatchRule(
        DBusMatchRule::Create().Member("StructSignalEmitted"),
        [&structSignalEmitted, chann](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Received emitted struct signal");
          structSignalEmitted = true;
          EXPECT_EQ((msg.Get<std::tuple<std::string, int, double, std::string>>()),
                    (std::tuple<std::string, int, double, std::string>{"Hello", 456, 3.1415, "World!"}));
          chann->async_send(boost::system::error_code{}, boost::asio::detached);
          co_return;
        });

    co_await conn2->AddMatchRule(
        DBusMatchRule::Create().Member("MapSignalEmitted"),
        [&mapSignalEmitted, chann2](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Received emitted map signal");
          mapSignalEmitted = true;
          try
          {
            EXPECT_EQ((msg.Get<std::map<std::string, std::tuple<std::string, uint64_t>>>()),
                      (std::map<std::string, std::tuple<std::string, uint64_t>>{
                          {{"Hello"s, {"World!", 42}}, {"Great"s, {"Scot!", 84}}}}));
          }
          catch (std::exception const& ex)
          {
            LOG_ERROR(LOGGER, "ERROR: {}", ex.what());
          }
          chann2->async_send(boost::system::error_code{}, boost::asio::detached);
          co_return;
        });

    LOG_DEBUG(LOGGER, "Emitting struct signal!");
    co_await this->conn->SendMessageNoReply(
        DBusMessage::Signal("StructSignalEmitted", ObjectPath{"/com/dbus/CxxTest"},
                            DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter(std::tuple<std::string, int, double, std::string>{"Hello", 456, 3.1415, "World!"}));

    LOG_DEBUG(LOGGER, "Emitting map signal!");
    co_await this->conn->SendMessageNoReply(
        DBusMessage::Signal("MapSignalEmitted", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter(std::map<std::string, std::tuple<std::string, uint64_t>>{
                {{"Hello"s, {"World!", 42}}, {"Great"s, {"Scot!", 84}}}}));

    LOG_DEBUG(LOGGER, "Waiting for signals to be received");
    co_await chann->async_receive(boost::asio::use_awaitable);
    co_await chann2->async_receive(boost::asio::use_awaitable);

    EXPECT_TRUE(structSignalEmitted);
    EXPECT_TRUE(mapSignalEmitted);

    co_await conn2->Close();
  };
}

// This test is expected to fail if the system bus is not available or if the user does not have permission to access
TYPED_TEST(DBusConnectionTestSuite, TestSystemBus)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    try
    {
      this->conn = co_await TypeParam::ConnectToBus(
          this->ioService, BusType::SESSION,
          DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
      auto reply =
          co_await this->conn->SendMessage(DBusMessage::Method("NameHasOwner", ObjectPath{"/org/freedesktop/DBus"})
                                               .Interface(DBusInterfaceName{"org.freedesktop.DBus"})
                                               .Destination("org.freedesktop.DBus")
                                               .Parameter(std::string{"com.dbus.CxxTest"}));
      EXPECT_FALSE(reply.GetHeader().GetSignature().empty());
      EXPECT_EQ(reply.GetHeader().GetSignature(), Signature("b"));
      EXPECT_TRUE(reply.HasArguments());
      EXPECT_EQ(reply.template Get<bool>(), true);
    }
    catch (DBusError const& ex)
    {
      if (ex.GetErrorName() == "org.freedesktop.DBus.Error.AccessDenied")
      {
        LOG_TRACE(LOGGER, "Access denied to system bus. Test skipped.");
        co_return;
      }
      else
      {
        LOG_ERROR(LOGGER, "DBusError: {} - {}", ex.GetErrorName(), ex.GetErrorReason());
        ADD_FAILURE() << "DBusError: " << ex.GetErrorName() << " - " << ex.GetErrorReason();
      }
    }
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMessageFilter)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"}});

    int nrOfCalls{};
    uint32_t const id = co_await conn2->RegisterMessageFilter(
        [&nrOfCalls, conn2](IncomingDBusMessage const& msg) -> boost::asio::awaitable<MessageHandled>
        {
          LOG_INFO(LOGGER, "Message filter called for message with member '{}'", msg.GetHeader().GetMember());
          ++nrOfCalls;

          if (msg.GetHeader().GetMember() == "Handle")
          {
            co_await conn2->SendMessageNoReply(DBusMessage::Reply(msg));
            co_return MessageHandled::YES;
          }

          co_return MessageHandled::NO;
        });

    std::shared_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> chann{
        std::make_shared<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 2)};

    bool objectPathHandlerCalled{};
    co_await conn2->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Foo"},
        [chann, &objectPathHandlerCalled, conn2](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_INFO(LOGGER, "Object path handler called");
          objectPathHandlerCalled = !objectPathHandlerCalled;
          co_await conn2->SendMessageNoReply(DBusMessage::Reply(msg));
          co_return co_await chann->async_send(boost::system::error_code{}, boost::asio::use_awaitable);
        });

    co_await this->conn->SendMessage(
        DBusMessage::Method("Handle", ObjectPath{"/com/dbus/CxxTest2/Foo"}).Destination("com.dbus.CxxTest2"));
    co_await this->conn->SendMessage(
        DBusMessage::Method("DoNotHandle", ObjectPath{"/com/dbus/CxxTest2/Foo"}).Destination("com.dbus.CxxTest2"));

    co_await chann->async_receive(boost::asio::use_awaitable);

    // If 'RegisterObjectPathHandler' gets called not exactly 1 time, then 'objectPathHandlerCalled' will be false
    EXPECT_TRUE(objectPathHandlerCalled);
    EXPECT_EQ(nrOfCalls, 2);

    co_await conn2->UnregisterMessageFilter(id);
    co_await this->conn->SendMessage(
        DBusMessage::Method("Handle", ObjectPath{"/com/dbus/CxxTest2/Foo"}).Destination("com.dbus.CxxTest2"));

    co_await chann->async_receive(boost::asio::use_awaitable);

    // It got called a 3rd time, making it false again
    EXPECT_FALSE(objectPathHandlerCalled);
    EXPECT_EQ(nrOfCalls, 2);  // should not have been called

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestCallingUnknownMethod)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});

    EXPECT_THROW(
        co_await this->conn->SendMessage(
            DBusMessage::Method("UnknownMethod", ObjectPath{"/com/dbus/CxxTest"}).Destination("com.dbus.CxxTest")),
        DBusError);
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMixSyncAndAsync)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    std::shared_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> chann{
        std::make_shared<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 1)};
    std::shared_ptr<MultithreadedDBusConnection> multiConn = MultithreadedDBusConnection::ConnectToBusDetached(
        this->ioService, BusType::SESSION,
        [this, chann]() -> boost::asio::awaitable<void>
        {
          boost::asio::co_spawn(
              this->ioService, [chann]() -> boost::asio::awaitable<void>
              { co_await chann->async_send(boost::system::error_code{}, boost::asio::use_awaitable); },
              boost::asio::detached);
          co_return;
        },
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});

    co_await chann->async_receive(boost::asio::use_awaitable);
    LOG_DEBUG(LOGGER, "Detached connection is connected");

    multiConn->RequestWellKnownNameSync(DBusWellKnownName{"com.dbus.CxxTest2"}, WellKnownNameFlag::NONE);
    co_await multiConn->RequestWellKnownName(DBusWellKnownName{"com.dbus.CxxTest3"}, WellKnownNameFlag::NONE);
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestSendingBigString)
{
  this->coroutineToRun = [this] -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"}});

    co_await conn2->RegisterObjectPathHandler(ObjectPath{"/com/test/cxxbus"}, [conn2](IncomingDBusMessage const& msg)
                                              { return conn2->SendMessageNoReply(DBusMessage::Reply(msg)); });

    std::string str{};
    for (int i{}; i < 10'000; ++i)
    {
      str.push_back(std::max(i % 127, 1));
    }

    EXPECT_NO_THROW(co_await this->conn->SendMessage(
        DBusMessage::Method("Boo", ObjectPath{"/com/test/cxxbus"}).Destination("com.dbus.CxxTest2").Parameter(str)));

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMessageMustExpectReply)
{
  this->coroutineToRun = [this] -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});

    EXPECT_THROW(co_await this->conn->SendMessage(
                     DBusMessage::Method("Test", ObjectPath{"/test"}).Flag(DBusMessageFlags::NO_REPLY_EXPECTED)),
                 std::runtime_error);
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestFilterPrecedesObjectPathHandler)
{
  this->coroutineToRun = [this] -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);
    bool messageFilterRan{};
    bool objectPathHandlerRan{};

    // We shouldn't require the object path that we're sending to be registered to run our message filter
    co_await this->conn->RegisterObjectPathHandler(
        ObjectPath{"/"},
        [this, &objectPathHandlerRan](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          objectPathHandlerRan = true;
          co_return co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
        });

    co_await this->conn->RegisterMessageFilter(
        [this, &messageFilterRan](IncomingDBusMessage const& msg) -> boost::asio::awaitable<MessageHandled>
        {
          messageFilterRan = true;
          co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
          co_return MessageHandled::YES;
        });

    co_await conn2->SendMessage(DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest"));

    EXPECT_TRUE(messageFilterRan);
    EXPECT_FALSE(objectPathHandlerRan);

    messageFilterRan = false;

    // In fact, we shouldnt need ANY object path handler registered to run our message filters
    co_await this->conn->UnregisterObjectPathHandler(ObjectPath{"/foo"});

    co_await conn2->SendMessage(DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest"));

    EXPECT_TRUE(messageFilterRan);
    EXPECT_FALSE(objectPathHandlerRan);

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestOutstandingMessagesDoNotBlockNewOnes)
{
  this->coroutineToRun = [this] -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);

    std::vector<std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>>>
        blockMessageChannels{};

    co_await this->conn->RegisterObjectPathHandler(
        ObjectPath{"/foo"},
        [this, &blockMessageChannels](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> channel{
              std::make_unique<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService,
                                                                                                    1)};
          boost::asio::experimental::channel<void(boost::system::error_code)>* chann = channel.get();
          blockMessageChannels.push_back(std::move(channel));

          // block any incoming message until we finally get the message that would cause us to overwrite an
          // existing message
          if (msg.Get<bool>())
          {
            // Replying here will properly return but our very first message we sent will be blocked and never get
            // handled ...
            LOG_DEBUG(LOGGER, "Got the Nth + 1 message!");
            co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
          }
          else
          {
            LOG_DEBUG(LOGGER, "Got a message to block");

            co_await chann->async_receive(boost::asio::use_awaitable);

            // Now that we've been given the go-ahead, send a reply and unblock this channel
            co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
          }
        });

    std::vector<std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>>>
        messageResolvedChannels{};

    // Fill up the message buffer
    LOG_DEBUG(LOGGER, "Filling up the message buffer");
    boost::asio::experimental::channel<void(boost::system::error_code)> allMessagesSentChannel{this->ioService, 1};
    for (int i{}; i < CXXBUS_MAX_CONCURRENT_MESSAGES; ++i)
    {
      std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>> channel{
          std::make_unique<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 1)};
      boost::asio::experimental::channel<void(boost::system::error_code)>* chann = channel.get();

      boost::asio::co_spawn(
          this->ioService,
          [conn2, i, &allMessagesSentChannel, this]() -> boost::asio::awaitable<void>
          {
            if (i == CXXBUS_MAX_CONCURRENT_MESSAGES - 1)
            {
              boost::asio::co_spawn(
                  this->ioService,
                  [&allMessagesSentChannel] -> boost::asio::awaitable<void>
                  {
                    allMessagesSentChannel.async_send({}, boost::asio::detached);
                    co_return;
                  },
                  boost::asio::detached);
            }
            co_await conn2->SendMessage(
                DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest").Parameter(false));
            co_return;
          },
          [chann](std::exception_ptr)
          {
            // We got our reply!
            chann->async_send({}, boost::asio::detached);
          });

      messageResolvedChannels.push_back(std::move(channel));
    }

    co_await allMessagesSentChannel.async_receive(boost::asio::use_awaitable);

    // This next call will instantly resolve, however, our very first call from above will never resolve.
    LOG_DEBUG(LOGGER, "Sending Nth + 1 message");
    co_await conn2->SendMessage(
        DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest").Parameter(true));

    // Unblock all of our waiting messages
    LOG_DEBUG(LOGGER, "Unblocking all waiting messages");
    for (auto& chann : blockMessageChannels)
    {
      chann->async_send({}, boost::asio::detached);
    }

    LOG_DEBUG(LOGGER, "Waiting for all messages to be resolved");
    for (auto& chann : messageResolvedChannels)
    {
      co_await chann->async_receive(boost::asio::use_awaitable);
    }

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMatchRules)
{
  this->coroutineToRun = [this] -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);

    std::array<bool, 8> matchRulesTriggered{};
    bool shouldNotGetTriggered{};
    std::vector<std::unique_ptr<boost::asio::experimental::channel<void(boost::system::error_code)>>> channels;
    for (size_t i{}; i < matchRulesTriggered.size(); ++i)
    {
      channels.push_back(
          std::make_unique<boost::asio::experimental::channel<void(boost::system::error_code)>>(this->ioService, 1));
    }

    // Test argument matching
    co_await this->conn->AddMatchRule(
        DBusMatchRule::Create().Argument(1, "Foo"),
        [&matchRulesTriggered, &channels](IncomingDBusMessage const&) -> boost::asio::awaitable<void>
        {
          matchRulesTriggered[0] = true;
          channels[0]->async_send({}, boost::asio::detached);
          co_return;
        });

    // Test path namespace matching
    co_await this->conn->AddMatchRule(
        DBusMatchRule::Create().PathNamespace(ObjectPath{"/foo"}),
        [&matchRulesTriggered, &channels](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          if (msg.GetHeader().GetObjectPath() == "/foo")
          {
            matchRulesTriggered[1] = true;
            channels[1]->async_send({}, boost::asio::detached);
          }
          else if (msg.GetHeader().GetObjectPath() == "/foo/bar")
          {
            matchRulesTriggered[2] = true;
            channels[2]->async_send({}, boost::asio::detached);
          }
          co_return;
        });

    // Test argument path matching
    co_await this->conn->AddMatchRule(DBusMatchRule::Create().ArgumentPath(0, "/aa/bb/"),
                                      [&matchRulesTriggered, &channels, &shouldNotGetTriggered](
                                          IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
                                      {
                                        try
                                        {
                                          if (msg.GetSignature() == "s" && msg.Get<std::string>() == "/")
                                          {
                                            matchRulesTriggered[3] = true;
                                            channels[3]->async_send({}, boost::asio::detached);
                                          }
                                          else if (msg.GetSignature() == "s" && msg.Get<std::string>() == "/aa/")
                                          {
                                            matchRulesTriggered[4] = true;
                                            channels[4]->async_send({}, boost::asio::detached);
                                          }
                                          else if (msg.GetSignature() == "s" && msg.Get<std::string>() == "/aa/bb/")
                                          {
                                            matchRulesTriggered[5] = true;
                                            channels[5]->async_send({}, boost::asio::detached);
                                          }
                                          else if (msg.GetSignature() == "s" && msg.Get<std::string>() == "/aa/bb/cc/")
                                          {
                                            matchRulesTriggered[6] = true;
                                            channels[6]->async_send({}, boost::asio::detached);
                                          }
                                          else if (msg.GetSignature() == "o" && msg.Get<ObjectPath>() == "/aa/bb/cc")
                                          {
                                            matchRulesTriggered[7] = true;
                                            channels[7]->async_send({}, boost::asio::detached);
                                          }
                                          else
                                          {
                                            shouldNotGetTriggered = true;
                                          }
                                        }
                                        catch (std::exception const& ex)
                                        {
                                          LOG_ERROR(LOGGER, "ERROR: {}", ex.what());
                                        }

                                        co_return;
                                      });

    // Trigger argument match
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter(MultipleCompleteTypes<int, std::string, int>{1, "Foo", 3}));

    // Trigger patch namespace match
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/foo"}, DBusInterfaceName{"com.dbus.CxxTest"}));
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/foo/bar"}, DBusInterfaceName{"com.dbus.CxxTest"}));

    // Trigger argument path match
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter("/"));
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter("/aa/"));
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter("/aa/bb/"));
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter("/aa/bb/cc/"));
    co_await conn2->SendMessageNoReply(
        DBusMessage::Signal("Signal", ObjectPath{"/com/dbus/CxxTest"}, DBusInterfaceName{"com.dbus.CxxTest"})
            .Parameter(ObjectPath{"/aa/bb/cc"}));

    // Can't do this via sending messages because the dbus-daemon would not relay these messages because they don't
    // match our added rules ...
    EXPECT_FALSE(DBusMatchRule::Create()
                     .ArgumentPath(0, "/aa/bb/")
                     .Matches(MakeSignalMessage("/aa"), std::vector<std::string>{}));
    EXPECT_FALSE(DBusMatchRule::Create()
                     .ArgumentPath(0, "/aa/bb/")
                     .Matches(MakeSignalMessage("/aa/b"), std::vector<std::string>{}));
    EXPECT_FALSE(DBusMatchRule::Create()
                     .ArgumentPath(0, "/aa/bb/")
                     .Matches(MakeSignalMessage("/aa/bb"), std::vector<std::string>{}));

    int i{};
    for (auto& chann : channels)
    {
      co_await chann->async_receive(boost::asio::use_awaitable);
      LOG_INFO(LOGGER, "Got message {}/{}", i++, channels.size());
    }

    EXPECT_TRUE(std::ranges::all_of(matchRulesTriggered, [](bool b) { return b; }));
    EXPECT_FALSE(shouldNotGetTriggered);

    co_await conn2->Close();

    co_return;
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestMethodUnkown)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);

    co_await this->conn->ReceiveIncomingMessages(
        [](IncomingDBusMessage const&) -> boost::asio::awaitable<MessageHandled>
        {
          LOG_DEBUG(LOGGER, "Handler got called");
          co_return MessageHandled::NO;
        });

    EXPECT_THROW(
        co_await conn2->SendMessage(DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest")),
        DBusError);

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestOnlyCorrectPathHandlerIsCalled)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);

    int triggered{};
    co_await this->conn->RegisterObjectPathHandler(
        ObjectPath{"/foo"},
        [&triggered, this](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Handler got called");
          ++triggered;
          co_return co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
        });

    co_await this->conn->RegisterObjectPathHandler(
        ObjectPath{"/bar"},
        [&triggered, this](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Handler got called");
          ++triggered;
          co_return co_await this->conn->SendMessageNoReply(DBusMessage::Reply(msg));
        });

    co_await conn2->SendMessage(DBusMessage::Method("Foo", ObjectPath{"/foo"}).Destination("com.dbus.CxxTest"));
    EXPECT_EQ(triggered, 1);

    co_await conn2->SendMessage(DBusMessage::Method("Foo", ObjectPath{"/bar"}).Destination("com.dbus.CxxTest"));
    EXPECT_EQ(triggered, 2);

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestNameRequesting)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"}});
    auto conn2 = co_await TypeParam::ConnectToBus(this->ioService, BusType::SESSION);

    boost::asio::experimental::channel<void(boost::system::error_code)> chann{this->ioService, 1};
    co_await conn2->AddMatchRule(DBusMatchRule::Create().Member("NameAcquired"),
                                 [&chann](IncomingDBusMessage const&) -> boost::asio::awaitable<void>
                                 {
                                   chann.async_send(boost::system::error_code{}, boost::asio::detached);
                                   co_return;
                                 });

    // Request a name without specifying that we want to replace it. This should cause our request to get queued.
    EXPECT_EQ(co_await conn2->RequestWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"}, WellKnownNameFlag::NONE),
              RequestNameResult::QUEUED);

    // Now release the queued name. This should cause it to get registered
    co_await this->conn->ReleaseWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"});
    co_await chann.async_receive(boost::asio::use_awaitable);
    EXPECT_TRUE(std::ranges::contains(conn2->GetWellKnownNames(), DBusWellKnownName{"com.dbus.CxxTest"}));

    // Now our original connection re-requests its name, but does not want to queue. This should cause our request to
    // instantly be "rejected"
    EXPECT_EQ(co_await this->conn->RequestWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"},
                                                        WellKnownNameFlag::DO_NOT_QUEUE),
              RequestNameResult::NOT_QUEUED_NOT_RECEIVED);

    // Now, our original connection is once again re-requesting its name and specifying 'REPLACE_EXISTING'. The current
    // owner has not set 'ALLOW_REPLACEMENT' so our request should get queued
    EXPECT_EQ(co_await this->conn->RequestWellKnownName(
                  DBusWellKnownName{"com.dbus.CxxTest"},
                  WellKnownNameFlag::REPLACE_EXISTING | WellKnownNameFlag::ALLOW_REPLACEMENT),
              RequestNameResult::QUEUED);

    // Let our original connection regain its name by our new connection releasing the name
    co_await conn2->ReleaseWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"});

    // Our original connection has the name, but now our new connection wants it back.
    // Our old connection set 'ALLOW_REPLACEMENT' and we'll be specifying 'REPLACE_EXISTING', so we should get it
    // immediately
    EXPECT_EQ(co_await conn2->RequestWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"},
                                                   WellKnownNameFlag::REPLACE_EXISTING),
              RequestNameResult::ACQUIRED);

    co_await conn2->ReleaseWellKnownName(DBusWellKnownName{"com.dbus.CxxTest"});
    co_await chann.async_receive(boost::asio::use_awaitable);
    EXPECT_FALSE(std::ranges::contains(conn2->GetWellKnownNames(), DBusWellKnownName{"com.dbus.CxxTest"}));

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestListen)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    auto server{TypeParam::Listen(this->ioService, "/tmp")};
    EXPECT_EQ(server->GetEndpoint(), "/tmp/cxxbus-socket-1");

    LOG_INFO(LOGGER, "Creating DBus Connection via specific address");
    this->conn = co_await TypeParam::ConnectP2P(this->ioService, server->GetEndpoint());

    co_await server->Close();
    server.reset();

    EXPECT_FALSE(std::filesystem::exists("/tmp/cxxbus-socket-1"));

    co_return;
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestP2PMessaging)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    auto server{TypeParam::Listen(this->ioService, "/tmp")};

    this->conn = co_await TypeParam::ConnectP2P(this->ioService, server->GetEndpoint());

    LOG_DEBUG(LOGGER, "Waiting on server to be connected");
    auto serverConn = co_await server->WaitOnConnection();
    LOG_DEBUG(LOGGER, "Server got connected");

    co_await serverConn->ReceiveIncomingMessages(
        [serverConn](IncomingDBusMessage const& message) -> boost::asio::awaitable<MessageHandled>
        {
          // wtf we just got something sent SO stupid. Let's send a reply error back
          LOG_DEBUG(LOGGER, "Connection2 received the message, returning an error");
          co_await serverConn->SendMessageNoReply(
              DBusMessage::Error(message, DBusErrorName{"com.you.Stupid"}, "lol you're so stupid"));
          co_return MessageHandled::YES;
        });

    co_await serverConn->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Method"},
        [serverConn](IncomingDBusMessage const& message) -> boost::asio::awaitable<void>
        {
          LOG_TRACE(LOGGER, "Connection2 received the Method call. Returning a reply");
          co_await serverConn->SendMessageNoReply(DBusMessage::Reply(message).Parameter(
              MultipleCompleteTypes<std::string, uint32_t>{"Hello from connection2", 42}));
        });

    LOG_DEBUG(LOGGER, "Sending a message from connection1 to connection2");
    EXPECT_THROW(co_await this->conn->SendMessage(
                     DBusMessage::Method("Wow", ObjectPath{"/com/dbus/CxxTest2"}).Destination("com.dbus.CxxTest2")),
                 DBusError);
    try
    {
      co_await this->conn->SendMessage(
          DBusMessage::Method("Wow", ObjectPath{"/com/dbus/CxxTest2"}).Destination("com.dbus.CxxTest2"));
    }
    catch (DBusError const& ex)
    {
      EXPECT_EQ(ex.GetErrorName(), "com.you.Stupid");
      EXPECT_EQ(ex.GetErrorReason(), "lol you're so stupid");
    }

    LOG_DEBUG(LOGGER, "Sending a final message from connection1 to connection2");
    EXPECT_EQ(
        ((co_await this->conn->SendMessage(
              DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"}).Destination("com.dbus.CxxTest2")))
             .template Get<MultipleCompleteTypes<std::string, uint32_t>>()),
        (MultipleCompleteTypes<std::string, uint32_t>{"Hello from connection2", 42}));

    co_await server->Close();
    co_return;
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestNegotiatingUnixFDs)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    // Client must request to negotiate unix file descriptors
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"},
                              .negotiateUnixFDs = true});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"},
                              .negotiateUnixFDs = true});

    FILE* randomFile = tmpfile();
    int randomFD = ::fileno(randomFile);

    co_await conn2->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Method"},
        [conn2, randomFD](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Got message with Unix FDs!");

          EXPECT_EQ(msg.GetHeader().GetNrOfUnixFDs(), 1);

          // CxxBus duplicates the sent FD to ensure that it's not dead by the
          // time it
          // reaches the receiver, so we don't know what number the new FD will be
          // Only thing we can be sure of is that it *won't* be the old FD since
          // in THIS test, the old FD is still alive
          EXPECT_NE(msg.Get<UnixFD>(), randomFD);

          // Getting the FD should not give us the index from the message body
          EXPECT_NE(static_cast<int32_t>(msg.Get<UnixFD>()), 0);

          // Let's verify though that the old FD is still alive
          EXPECT_NE(::dup(static_cast<int32_t>(msg.Get<UnixFD>())), -1);

          co_return co_await conn2->SendMessageNoReply(DBusMessage::Reply(msg));
        });

    EXPECT_NO_THROW(
        co_await this->conn->SendMessage(DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"})
                                             .Destination("com.dbus.CxxTest2")
                                             .Parameter(UnixFD{randomFD})));

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestUnixFDClosedBeforeSend)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    // Client must request to negotiate unix file descriptors
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"},
                              .negotiateUnixFDs = true});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"},
                              .negotiateUnixFDs = true});

    FILE* randomFile = tmpfile();
    int randomFD = ::fileno(randomFile);

    boost::asio::experimental::channel<void(boost::system::error_code)> chann{this->ioService, 1};

    co_await conn2->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Method"},
        [conn2, &chann](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Got message with Unix FDs!");

          EXPECT_EQ(msg.GetHeader().GetNrOfUnixFDs(), 1);

          // Wait for the FD to get closed
          co_await chann.async_receive(boost::asio::use_awaitable);

          // Getting the FD should not give us the index from the message body
          EXPECT_NE(static_cast<int32_t>(msg.Get<UnixFD>()), 0);

          // The old Unix FD has been closed, but CxxBus should have kept a
          // duplicate open for us to use
          // So, let's try to duplicate this one which should succeed if the FD is
          // still open

          EXPECT_NE(::dup(static_cast<int32_t>(msg.Get<UnixFD>())), -1);
          co_return;
        });

    // First, send our message with a still valid FD
    EXPECT_NO_THROW(
        co_await this->conn->SendMessageNoReply(DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"})
                                                    .Destination("com.dbus.CxxTest2")
                                                    .Parameter(UnixFD{randomFD})));

    // After having sent the message, close our file descriptor
    EXPECT_EQ(::close(randomFD), 0);

    // Finally, let the handler run
    co_await chann.async_send({}, boost::asio::use_awaitable);

    // Now let's do this a second time, but this time, first we just make the message THEN close the FD and only then
    // send the message
    randomFile = tmpfile();
    randomFD = ::fileno(randomFile);

    DBusMessage msg = DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"})
                          .Destination("com.dbus.CxxTest2")
                          .Parameter(UnixFD{randomFD});

    // Before sending the message, but after having passed it to the message, close the FD
    EXPECT_EQ(::close(randomFD), 0);

    EXPECT_NO_THROW(co_await this->conn->SendMessageNoReply(std::move(msg)));

    // Finally, let the handler run
    co_await chann.async_send({}, boost::asio::use_awaitable);

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestFDsInVariants)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    // Client must request to negotiate unix file descriptors
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"},
                              .negotiateUnixFDs = true});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"},
                              .negotiateUnixFDs = true});

    FILE* randomFile = tmpfile();
    int randomFD = ::fileno(randomFile);

    co_await conn2->RegisterObjectPathHandler(ObjectPath{"/com/dbus/CxxTest2/Method"},
                                              [conn2](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
                                              {
                                                LOG_DEBUG(LOGGER, "Got message with Unix FDs!");

                                                EXPECT_EQ(msg.GetHeader().GetNrOfUnixFDs(), 1);

                                                EXPECT_NE(msg.Get<Variant>().UnmarshalData<UnixFD>(), 0);

                                                co_return co_await conn2->SendMessageNoReply(DBusMessage::Reply(msg));
                                              });

    EXPECT_NO_THROW(
        co_await this->conn->SendMessage(DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"})
                                             .Destination("com.dbus.CxxTest2")
                                             .Parameter(Variant::Create(UnixFD{randomFD}))));

    ::close(randomFD);

    co_await conn2->Close();
  };
}

TYPED_TEST(DBusConnectionTestSuite, TestSendingMultipleFDs)
{
  this->coroutineToRun = [this]() -> boost::asio::awaitable<void>
  {
    // Client must request to negotiate unix file descriptors
    this->conn = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest"},
                              .negotiateUnixFDs = true});
    auto conn2 = co_await TypeParam::ConnectToBus(
        this->ioService, BusType::SESSION,
        DBusConnectionOptions{.wellKnownNameToRequest = DBusWellKnownName{"com.dbus.CxxTest2"},
                              .negotiateUnixFDs = true});

    std::vector<UnixFD> fds{};
    for (int i{}; i < 4; ++i)
    {
      FILE* randomFile = tmpfile();
      fds.push_back(UnixFD{::fileno(randomFile)});
    }

    co_await conn2->RegisterObjectPathHandler(
        ObjectPath{"/com/dbus/CxxTest2/Method"},
        [conn2, fds](IncomingDBusMessage const& msg) -> boost::asio::awaitable<void>
        {
          LOG_DEBUG(LOGGER, "Got message with Unix FDs!");

          EXPECT_EQ(msg.GetHeader().GetNrOfUnixFDs(), 4);

          std::vector<UnixFD> unixFDs = msg.Get<std::vector<UnixFD>>();

          for (UnixFD const& fd : unixFDs)
          {
            // Let's verify though that the old FD is still alive
            EXPECT_NE(::dup(static_cast<int32_t>(fd)), -1);
          }

          co_return co_await conn2->SendMessageNoReply(DBusMessage::Reply(msg));
        });

    EXPECT_NO_THROW(
        co_await this->conn->SendMessage(DBusMessage::Method("Method", ObjectPath{"/com/dbus/CxxTest2/Method"})
                                             .Destination("com.dbus.CxxTest2")
                                             .Parameter(fds)));

    for (UnixFD const& unixFD : fds)
    {
      ::close(static_cast<int32_t>(unixFD));
    }

    co_await conn2->Close();
  };
}
