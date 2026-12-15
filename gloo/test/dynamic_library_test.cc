// Copyright (c) Meta Platforms, Inc. and affiliates.
// All rights reserved.
//
// This source code is licensed under the BSD-style license found in the
// LICENSE file in the root directory of this source tree.

#include <gtest/gtest.h>
#include <stdexcept>

#include "gloo/transport/tcp/tls/dynamic_library.h"

namespace gloo {
namespace test {
namespace {

constexpr auto kMissingLibrary = "libgloo_nonexistent_test_library.so";

TEST(DynamicLibraryTest, LoadsPrimary) {
  DynamicLibrary library("libc.so.6", kMissingLibrary);
  EXPECT_NE(library.sym("malloc"), nullptr);
}

TEST(DynamicLibraryTest, LoadsAlternate) {
  DynamicLibrary library(kMissingLibrary, "libc.so.6");
  EXPECT_NE(library.sym("malloc"), nullptr);
}

TEST(DynamicLibraryTest, LoadsFinalFallback) {
  DynamicLibrary library(kMissingLibrary, kMissingLibrary, "libc.so.6");
  EXPECT_NE(library.sym("malloc"), nullptr);
}

TEST(DynamicLibraryTest, ReportsLoadedLibraryForMissingSymbol) {
  DynamicLibrary library(kMissingLibrary, nullptr, "libc.so.6");
  try {
    library.sym("gloo_nonexistent_test_symbol");
    FAIL() << "Expected a missing-symbol error";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(
        std::string(error.what()).find("in libc.so.6:"), std::string::npos);
  }
}

TEST(DynamicLibraryTest, ThrowsWhenNoLibraryCanBeLoaded) {
  EXPECT_THROW(DynamicLibrary(kMissingLibrary, nullptr), std::runtime_error);
  EXPECT_THROW(
      DynamicLibrary(kMissingLibrary, kMissingLibrary, kMissingLibrary),
      std::runtime_error);
}

} // namespace
} // namespace test
} // namespace gloo
