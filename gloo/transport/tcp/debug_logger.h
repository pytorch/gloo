// Copyright (c) Meta Platforms, Inc. and affiliates.
// All rights reserved.
//
// This source code is licensed under the BSD-style license found in the
// LICENSE file in the root directory of this source tree.

#pragma once

#include <gloo/transport/tcp/debug_data.h>

namespace gloo {
namespace transport {
namespace tcp {

class DebugLogger {
 public:
  static void log(const ConnectDebugData& data);

 private:
};

} // namespace tcp
} // namespace transport
} // namespace gloo
