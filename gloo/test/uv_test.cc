/**
 * Copyright (c) Facebook, Inc. and its affiliates.
 * All rights reserved.
 *
 * This source code is licensed under the BSD-style license found in the
 * LICENSE file in the root directory of this source tree.
 */

#include "gloo/config.h"

#include <gtest/gtest.h>

#if GLOO_HAVE_TRANSPORT_UV

#include <chrono>
#include <future>
#include <string>
#include <thread>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#endif

#include <gloo/common/error.h>
#include <gloo/transport/context.h>
#include <gloo/transport/pair.h>
#include <gloo/transport/uv/address.h>
#include <gloo/transport/uv/device.h>

namespace gloo {
namespace transport {
namespace uv {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

// Tests connecting two pairs that share a device, and therefore an address.
// The pair with the lowest sequence number, which is the one created first,
// waits for the other one to connect.
class UvConnectTest : public ::testing::Test {
 protected:
  using ContextPtr = std::shared_ptr<transport::Context>;

  UvConnectTest() {
    attr attributes;
    attributes.hostname = "127.0.0.1";
    device_ = CreateDevice(attributes);
  }

  // Create listener context first and initiator context second.
  ContextPtr createContext(milliseconds timeout) {
    auto context = device_->createContext(0, 2);
    context->setTimeout(timeout);
    context->createPair(1);
    return context;
  }

  static transport::Pair& pair(const ContextPtr& context) {
    return *context->getPair(1);
  }

  // Connects to the specified address and returns the error message, if any.
  //
  // Uses a separate thread, so that a call to connect that never returns
  // fails the test instead of blocking it.
  static std::string connect(ContextPtr context, std::vector<char> address) {
    std::packaged_task<std::string()> task([context, address] {
      try {
        pair(context).connect(address);
      } catch (const ::gloo::IoException& e) {
        return std::string(e.what());
      }
      return std::string();
    });
    auto error = task.get_future();
    std::thread thread(std::move(task));
    if (error.wait_for(seconds(20)) != std::future_status::ready) {
      thread.detach();
      return "connect did not return";
    }
    thread.join();
    return error.get();
  }

  static std::string connect(ContextPtr context, const ContextPtr& peer) {
    return connect(context, pair(peer).address().bytes());
  }

  // Connects both sides, with the listener waiting for the initiator.
  static void connectBoth(ContextPtr listener, ContextPtr initiator) {
    auto error = std::async(std::launch::async, [listener, initiator] {
      return connect(listener, initiator);
    });
    std::this_thread::sleep_for(milliseconds(100));
    EXPECT_EQ(connect(initiator, listener), "");
    EXPECT_EQ(error.get(), "");
  }

  std::shared_ptr<transport::Device> device_;
};

TEST_F(UvConnectTest, InitiatorConnectionRefused) {
  auto context = createContext(seconds(30));

  // Nothing listens on this port. Its address sorts before the address of any
  // device, which makes this side the initiator.
  auto ss = Address(pair(context).address().bytes()).getSockaddr();
  reinterpret_cast<struct sockaddr_in*>(&ss)->sin_port = htons(256);

  const auto error = connect(context, Address(ss, 0).bytes());
  EXPECT_NE(error.find("connection refused"), std::string::npos) << error;
}

TEST_F(UvConnectTest, ListenerTimeout) {
  auto listener = createContext(milliseconds(100));
  auto initiator = createContext(seconds(30));

  const auto error = connect(listener, initiator);
  EXPECT_NE(error.find("connection timed out"), std::string::npos) << error;
}

TEST_F(UvConnectTest, ListenerLateConnection) {
  auto listener = createContext(milliseconds(100));
  auto initiator = createContext(seconds(30));
  EXPECT_NE(connect(listener, initiator), "");

  // There is no longer a pair for this connection, so it must be closed.
  EXPECT_EQ(connect(initiator, listener), "");
  const auto deadline = std::chrono::steady_clock::now() + seconds(20);
  while (pair(initiator).isConnected() &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(milliseconds(10));
  }
  EXPECT_FALSE(pair(initiator).isConnected());
}

TEST_F(UvConnectTest, NoTimeoutOnceConnected) {
  const auto timeout = seconds(2);
  auto listener = createContext(timeout);
  auto initiator = createContext(timeout);
  connectBoth(listener, initiator);

  std::this_thread::sleep_for(timeout + milliseconds(200));
  EXPECT_TRUE(pair(listener).isConnected());
  EXPECT_TRUE(pair(initiator).isConnected());
}

TEST_F(UvConnectTest, WithoutTimeout) {
  auto listener = createContext(kNoTimeout);
  auto initiator = createContext(kNoTimeout);
  connectBoth(listener, initiator);
}

} // namespace
} // namespace uv
} // namespace transport
} // namespace gloo

#endif // GLOO_HAVE_TRANSPORT_UV
