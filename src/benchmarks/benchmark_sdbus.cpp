#include <benchmark/benchmark.h>
#include <sdbus-c++/Error.h>
#include <sdbus-c++/IConnection.h>
#include <sdbus-c++/IObject.h>
#include <sdbus-c++/Message.h>
#include <sdbus-c++/Types.h>
#include <sdbus-c++/VTableItems.h>
#include <sdbus-c++/sdbus-c++.h>
#include <sys/types.h>

#include <boost/asio/awaitable.hpp>
#include <boost/asio/io_context.hpp>
#include <cstdint>
#include <memory>

#include "sdbus-c++/TypeTraits.h"

sdbus::ServiceName const SERVICE_NAME = sdbus::ServiceName{"org.cxxbus.test"};
sdbus::ObjectPath const OBJECT_PATH = sdbus::ObjectPath{"/org/cxxbus/test"};
sdbus::InterfaceName const INTERFACE_NAME = sdbus::InterfaceName{"org.cxxbus.test"};
sdbus::MethodName const METHOD_NAME = sdbus::MethodName{"Benchmark"};

template <typename T>
void Pump(std::unique_ptr<sdbus::IConnection> const& serverConn, T& future,
          std::unique_ptr<sdbus::IConnection> const& client)
{
  using namespace std::chrono_literals;

  while (future.wait_for(0s) != std::future_status::ready)
  {
    bool serverWorked = serverConn->processPendingEvent();
    bool clientWorked = client->processPendingEvent();

    if (serverWorked || clientWorked)
    {
      continue;
    }

    auto const s = serverConn->getEventLoopPollData();
    auto const c = client->getEventLoopPollData();

    pollfd fds[]{{s.fd, s.events, 0}, {c.fd, c.events, 0}};
    int const st = s.getPollTimeout();
    int const ct = c.getPollTimeout();
    poll(fds, 2, st < 0 ? ct : ct < 0 ? st : std::min(st, ct));
  }
};

static void SDBus_EmptyMessage(benchmark::State& state)
{
  auto serverConn = sdbus::createSessionBusConnection(SERVICE_NAME);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj
      ->addVTable(sdbus::MethodVTableItem{
          METHOD_NAME, sdbus::Signature{""}, {}, {}, {}, [](sdbus::MethodCall call) { call.createReply().send(); }, {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = sdbus::createSessionBusConnection();
  auto proxy = sdbus::createProxy(*clientConn, SERVICE_NAME, OBJECT_PATH);

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->releaseName(SERVICE_NAME);
}

static void SDBus_StringMessage(benchmark::State& state)
{
  auto serverConn = sdbus::createSessionBusConnection(SERVICE_NAME);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj->addVTable(sdbus::MethodVTableItem{METHOD_NAME,
                                         sdbus::Signature{"s"},
                                         {},
                                         {},
                                         {},
                                         [](sdbus::MethodCall call) { call.createReply().send(); },
                                         {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = sdbus::createSessionBusConnection();
  auto proxy = sdbus::createProxy(*clientConn, SERVICE_NAME, OBJECT_PATH);

  std::string str{};
  for (int i{}; i < 100; ++i)
  {
    str.push_back(std::max(i % 127, 1));
  }

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    method << str;
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->releaseName(sdbus::ServiceName{"org.cxxbus.test"});
}

static void SDBus_BigStringMessage(benchmark::State& state)
{
  auto serverConn = sdbus::createSessionBusConnection(SERVICE_NAME);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj->addVTable(sdbus::MethodVTableItem{METHOD_NAME,
                                         sdbus::Signature{"s"},
                                         {},
                                         {},
                                         {},
                                         [](sdbus::MethodCall call) { call.createReply().send(); },
                                         {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = sdbus::createSessionBusConnection();
  auto proxy = sdbus::createProxy(*clientConn, SERVICE_NAME, OBJECT_PATH);

  std::string str{};
  for (int i{}; i < 10'000; ++i)
  {
    str.push_back(std::max(i % 127, 1));
  }

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    method << str;
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->releaseName(sdbus::ServiceName{"org.cxxbus.test"});
}

static void SDBus_StructMessage(benchmark::State& state)
{
  auto serverConn = sdbus::createSessionBusConnection(SERVICE_NAME);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj->addVTable(sdbus::MethodVTableItem{METHOD_NAME,
                                         sdbus::Signature{"(sdiqb)"},
                                         {},
                                         {},
                                         {},
                                         [](sdbus::MethodCall call) { call.createReply().send(); },
                                         {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = sdbus::createSessionBusConnection();
  auto proxy = sdbus::createProxy(*clientConn, SERVICE_NAME, OBJECT_PATH);

  auto fooStruct =
      sdbus::Struct<std::string, double, int32_t, uint16_t, bool>{"Hello World!", 1.123456789, 987654321, 12345, true};

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    method << fooStruct;
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->releaseName(sdbus::ServiceName{"org.cxxbus.test"});
}

static void SDBus_NestedStructMessage(benchmark::State& state)
{
  auto serverConn = sdbus::createSessionBusConnection(SERVICE_NAME);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj->addVTable(sdbus::MethodVTableItem{METHOD_NAME,
                                         sdbus::Signature{"((sdiqb)(sdiqb)(sdiqb))"},
                                         {},
                                         {},
                                         {},
                                         [](sdbus::MethodCall call) { call.createReply().send(); },
                                         {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = sdbus::createSessionBusConnection();
  auto proxy = sdbus::createProxy(*clientConn, SERVICE_NAME, OBJECT_PATH);

  using FooStruct = sdbus::Struct<std::string, double, int32_t, uint16_t, bool>;
  auto fooStruct = FooStruct{"Hello World!", 1.123456789, 987654321, 12345, true};
  using BarStruct = sdbus::Struct<FooStruct, FooStruct, FooStruct>;
  auto barStruct = BarStruct{fooStruct, fooStruct, fooStruct};

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    method << barStruct;
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->releaseName(sdbus::ServiceName{"org.cxxbus.test"});
}

static void SDBus_EmptyMessageP2P(benchmark::State& state)
{
  int fds[2]{};
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) < 0)
  {
    state.SkipWithError(std::strerror(errno));
    return;
  }

  auto clientFuture = std::async(std::launch::async, [fd = fds[1]] { return sdbus::createDirectBusConnection(fd); });

  auto serverConn = sdbus::createServerBus(fds[0]);
  auto obj = sdbus::createObject(*serverConn, OBJECT_PATH);

  obj
      ->addVTable(sdbus::MethodVTableItem{
          METHOD_NAME, sdbus::Signature{""}, {}, {}, {}, [](sdbus::MethodCall call) { call.createReply().send(); }, {}})
      .forInterface(INTERFACE_NAME);

  auto clientConn = clientFuture.get();
  auto proxy = sdbus::createProxy(*clientConn, sdbus::ServiceName{""}, OBJECT_PATH);

  for (auto _ : state)
  {
    auto method = proxy->createMethodCall(INTERFACE_NAME, METHOD_NAME);
    auto reply = proxy->callMethodAsync(method, sdbus::with_future);
    Pump(serverConn, reply, clientConn);
    reply.get();
  }

  serverConn->leaveEventLoop();
}

BENCHMARK(SDBus_EmptyMessage)->UseRealTime()->MeasureProcessCPUTime();
BENCHMARK(SDBus_StringMessage)->UseRealTime()->MeasureProcessCPUTime();
BENCHMARK(SDBus_BigStringMessage)->UseRealTime()->MeasureProcessCPUTime();
BENCHMARK(SDBus_StructMessage)->UseRealTime()->MeasureProcessCPUTime();
BENCHMARK(SDBus_NestedStructMessage)->UseRealTime()->MeasureProcessCPUTime();
BENCHMARK(SDBus_EmptyMessageP2P)->UseRealTime()->MeasureProcessCPUTime();
