#include "gloo/config.h"

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#if GLOO_HAVE_TRANSPORT_TCP

#include <gloo/common/utils.h>
#include <gloo/rendezvous/hash_store.h>
#include <gloo/transport/tcp/context.h>
#include <gloo/transport/tcp/device.h>
#include <gloo/transport/tcp/helpers.h>
#include <gloo/transport/tcp/loop.h>
#include <gloo/transport/tcp/pair.h>
#include <gloo/transport/tcp/unbound_buffer.h>

namespace gloo {
namespace transport {
namespace tcp {

TEST(TcpTest, RejectsInvalidPairIdentifierCount) {
  if (useRankAsSeqNumber()) {
    GTEST_SKIP() << "Pair identifiers are unused in rank-as-sequence mode";
  }
  attr attributes;
  attributes.hostname = "127.0.0.1";
  auto device = std::dynamic_pointer_cast<Device>(CreateDevice(attributes));
  if (device->isLazyInit()) {
    GTEST_SKIP() << "Pair identifiers are unused in lazy mode";
  }
  for (size_t count : {size_t(0), size_t(1), size_t(3)}) {
    auto store = std::make_shared<rendezvous::HashStore>();
    Rank remote(
        "peer",
        Address("127.0.0.1", 1).bytes(),
        std::vector<ssize_t>(count, 0));
    store->set("0", remote.bytes());
    auto context = device->createContext(1, 2);
    context->setTimeout(std::chrono::seconds(1));
    try {
      context->createAndConnectAllPairs(store);
      FAIL() << "Expected invalid pair identifier count to be rejected";
    } catch (const EnforceNotMet& error) {
      EXPECT_NE(
          std::string(error.what()).find("Invalid pair identifier count"),
          std::string::npos);
    }
  }
}

TEST(TcpTest, LazyListenerShutdownAfterApplicationTimeout) {
  attr attributes;
  attributes.hostname = "127.0.0.1";
  auto device = std::dynamic_pointer_cast<Device>(CreateLazyDevice(attributes));
  auto store = std::make_shared<rendezvous::HashStore>();
  // A remote address that sorts after the local one makes this side the
  // passive listener. No peer connects, so the pair stays connecting.
  Rank remote(
      "peer", Address("127.255.255.254", 1).bytes(), std::vector<ssize_t>());
  store->set("0", remote.bytes());

  auto context = device->createContext(1, 2);
  context->setTimeout(std::chrono::seconds(10));
  context->createAndConnectAllPairs(store);

  int value = 0;
  auto buf = context->createUnboundBuffer(&value, sizeof(value));
  buf->recv(std::vector<int>{0}, 0);
  // The application timeout marks every pair failed while the listener
  // still has a pending connect callback.
  EXPECT_THROW(
      buf->waitRecv(std::chrono::milliseconds(10)), ::gloo::IoException);

  // Shutting down the listener fails the pending connect. The pair already
  // has an exception, so this must not throw from the context destructor.
  buf.reset();
  context.reset();
}

TEST(TcpTest, LazyListenerLateConnectAfterApplicationTimeout) {
  attr attributes;
  attributes.hostname = "127.0.0.1";
  auto device = std::dynamic_pointer_cast<Device>(CreateLazyDevice(attributes));
  auto store = std::make_shared<rendezvous::HashStore>();
  Rank remote(
      "peer", Address("127.255.255.254", 1).bytes(), std::vector<ssize_t>());
  store->set("0", remote.bytes());
  auto context = device->createContext(1, 2);
  context->setTimeout(std::chrono::seconds(10));
  context->createAndConnectAllPairs(store);
  int value = 0;
  auto buf = context->createUnboundBuffer(&value, sizeof(value));
  buf->recv(std::vector<int>{0}, 0);
  EXPECT_THROW(
      buf->waitRecv(std::chrono::milliseconds(10)), ::gloo::IoException);

  // The peer connects after the pair already failed.
  const auto self = static_cast<Pair*>(context->getPair(0).get())->address();
  auto ss = self.getSockaddr();
  int fd = ::socket(ss.ss_family, SOCK_STREAM, 0);
  ASSERT_GE(fd, 0);
  timeval tv{.tv_sec = 5, .tv_usec = 0};
  ASSERT_EQ(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)), 0);
  socklen_t len =
      ss.ss_family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
  ASSERT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&ss), len), 0);
  sequence_number_t seq = self.getSeq();
  ASSERT_EQ(::write(fd, &seq, sizeof(seq)), ssize_t(sizeof(seq)));

  // The failed pair must drop the connection instead of adopting it.
  char c;
  EXPECT_EQ(::read(fd, &c, 1), 0);
  ::close(fd);
  buf.reset();
  context.reset();
}

TEST(TcpTest, ConnectTimeout) {
  Loop loop;

  std::mutex m;
  std::condition_variable cv;
  bool done = false;

  // Use bad address
  auto remote = Address("::1", 10);
  auto timeout = std::chrono::milliseconds(100);
  auto fn = [&](Loop&, std::shared_ptr<Socket>, const Error& e) {
    std::lock_guard<std::mutex> lock(m);
    done = true;
    cv.notify_all();

    EXPECT_TRUE(e);
    EXPECT_TRUE(dynamic_cast<const TimeoutError*>(&e));
  };
  connectLoop(loop, remote, 0, 5, timeout, std::move(fn));

  std::unique_lock<std::mutex> lock(m);
  cv.wait(lock, [&] { return done; });
}

} // namespace tcp
} // namespace transport
} // namespace gloo

#endif // GLOO_HAVE_TRANSPORT_TCP
