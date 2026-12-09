/**
 * Copyright (c) 2017-present, Facebook, Inc.
 * All rights reserved.
 *
 * This source code is licensed under the BSD-style license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <errno.h>
#include <chrono>
#include <compare>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <gloo/common/logging.h>
#include <gloo/transport/tcp/debug_data.h>
#include <gloo/transport/tcp/error.h>
#include <gloo/transport/tcp/loop.h>
#include <gloo/transport/tcp/socket.h>
#include "gloo/transport/tcp/debug_logger.h" // @manual=//gloo:debug_logger

namespace gloo {
namespace transport {
namespace tcp {

// ReadValueOperation asynchronously reads a value of type T from the
// socket specified at construction. Upon completion or error, the
// callback is called. Its lifetime is coupled with completion of the
// operation, so the called doesn't need to hold on to the instance.
template <typename T>
class ReadValueOperation final
    : public Handler,
      public std::enable_shared_from_this<ReadValueOperation<T>> {
 public:
  using callback_t =
      std::function<void(std::shared_ptr<Socket>, const Error& error, T&& t)>;

  ReadValueOperation(std::shared_ptr<Socket> socket, callback_t fn)
      : socket_(std::move(socket)), fn_(std::move(fn)) {}

  void run(Loop& loop) {
    loop.registerDescriptor(
        socket_->fd(), EPOLLIN | EPOLLONESHOT, this->shared_from_this());
  }

  void handleEvents(Loop&, int /*events*/) override {
    // Read T.
    auto rv = socket_->read(&t_, sizeof(t_));
    if (rv == -1) {
      fn_(socket_,
          SystemError("read", errno, socket_->safePeerName()),
          std::move(t_));
      return;
    }

    // Check for short read (assume we can read in a single call).
    if (rv < sizeof(t_)) {
      fn_(socket_,
          ShortReadError(rv, sizeof(t_), socket_->safePeerName()),
          std::move(t_));
      return;
    }

    fn_(socket_, Error::kSuccess, std::move(t_));
  }

 private:
  std::shared_ptr<Socket> socket_;
  callback_t fn_;

  T t_;
};

template <typename T>
void read(
    Loop& loop,
    std::shared_ptr<Socket> socket,
    typename ReadValueOperation<T>::callback_t fn) {
  auto x =
      std::make_shared<ReadValueOperation<T>>(std::move(socket), std::move(fn));
  x->run(loop);
}

// WriteValueOperation asynchronously writes a value of type T to the
// socket specified at construction. Upon completion or error, the
// callback is called. Its lifetime is coupled with completion of the
// operation, so the called doesn't need to hold on to the instance.
template <typename T>
class WriteValueOperation final
    : public Handler,
      public std::enable_shared_from_this<WriteValueOperation<T>> {
 public:
  using callback_t =
      std::function<void(std::shared_ptr<Socket>, const Error& error)>;

  WriteValueOperation(std::shared_ptr<Socket> socket, T t, callback_t fn)
      : socket_(std::move(socket)), fn_(std::move(fn)), t_(std::move(t)) {}

  void run(Loop& loop) {
    loop.registerDescriptor(
        socket_->fd(), EPOLLOUT | EPOLLONESHOT, this->shared_from_this());
  }

  void handleEvents(Loop&, int /*events*/) override {
    // Write T.
    auto rv = socket_->write(&t_, sizeof(t_));
    if (rv == -1) {
      fn_(socket_, SystemError("write", errno, socket_->safePeerName()));
      return;
    }

    // Check for short write (assume we can write in a single call).
    if (rv < sizeof(t_)) {
      fn_(socket_, ShortWriteError(rv, sizeof(t_), socket_->safePeerName()));
      return;
    }

    fn_(socket_, Error::kSuccess);
  }

 private:
  std::shared_ptr<Socket> socket_;
  callback_t fn_;

  T t_;
};

template <typename T>
void write(
    Loop& loop,
    std::shared_ptr<Socket> socket,
    T t,
    typename WriteValueOperation<T>::callback_t fn) {
  auto x = std::make_shared<WriteValueOperation<T>>(
      std::move(socket), std::move(t), std::move(fn));
  x->run(loop);
}

class ConnectOperation final
    : public Handler,
      public std::enable_shared_from_this<ConnectOperation> {
 public:
  using callback_t = std::function<
      void(Loop& loop, std::shared_ptr<Socket>, const Error& error)>;
  ConnectOperation(
      const Address& remote,
      const int rank,
      const int size,
      std::chrono::milliseconds timeout,
      callback_t fn)
      : remote_(remote),
        rank_(rank),
        size_(size),
        deadline_(std::chrono::steady_clock::now() + timeout),
        fn_(std::move(fn)) {}

  void run(Loop& loop) {
    const auto& sockaddr = remote_.getSockaddr();

    // Create new socket to connect to peer.
    socket_ = Socket::createForFamily(sockaddr.ss_family);
    socket_->reuseAddr(true);
    socket_->noDelay(true);
    socket_->connect(sockaddr);

    // Register for EPOLLOUT, because we want to be notified when
    // the connect completes. EPOLLERR is also necessary because
    // connect() can fail.
    loop.registerDescriptor(
        socket_->fd(),
        EPOLLOUT | EPOLLERR | EPOLLONESHOT,
        this->shared_from_this());
  }

  void handleEvents(Loop& loop, int /*events*/) override {
    // Hold a reference to this object to keep it alive until the
    // callback is called.
    auto leak = shared_from_this();
    loop.unregisterDescriptor(socket_->fd(), this);

    int result;
    socklen_t result_len = sizeof(result);
    if (getsockopt(socket_->fd(), SOL_SOCKET, SO_ERROR, &result, &result_len) <
        0) {
      fn_(loop, socket_, SystemError("getsockopt", errno, remote_));
      return;
    }
    if (result != 0) {
      SystemError e("SO_ERROR", result, remote_);
      bool willRetry = std::chrono::steady_clock::now() < deadline_ &&
          retry_++ < maxRetries_;

      auto debugData = ConnectDebugData{
          retry_,
          maxRetries_,
          willRetry,
          rank_,
          size_,
          e.what(),
          remote_.str(),
          socket_->sockName().str(),
      };
      DebugLogger::log(debugData);

      // check deadline
      if (willRetry) {
        run(loop);
      } else {
        fn_(loop, socket_, TimeoutError("timed out connecting: " + e.what()));
      }

      return;
    }

    fn_(loop, socket_, Error::kSuccess);
  }

 private:
  const Address remote_;
  const int rank_;
  const int size_;
  const std::chrono::time_point<std::chrono::steady_clock> deadline_;
  const int maxRetries_{3};

  int retry_{0};

  std::shared_ptr<Socket> socket_;
  callback_t fn_;
};

void connectLoop(
    Loop& loop,
    const Address& remote,
    const int rank,
    const int size,
    std::chrono::milliseconds timeout,
    typename ConnectOperation::callback_t fn);

} // namespace tcp
} // namespace transport
} // namespace gloo
