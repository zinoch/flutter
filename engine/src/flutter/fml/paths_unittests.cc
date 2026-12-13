// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "flutter/fml/paths.h"

#include "flutter/fml/build_config.h"
#include "gtest/gtest.h"

#if FML_OS_LINUX
#include <cstdlib>
#include <optional>
#include <string>

#include "flutter/fml/file.h"
#endif

TEST(Paths, SanitizeURI) {
  ASSERT_EQ(fml::paths::SanitizeURIEscapedCharacters("hello"), "hello");
  ASSERT_EQ(fml::paths::SanitizeURIEscapedCharacters(""), "");
  ASSERT_EQ(fml::paths::SanitizeURIEscapedCharacters("hello%20world"),
            "hello world");
  ASSERT_EQ(fml::paths::SanitizeURIEscapedCharacters(
                "%5Chello%5cworld%20foo%20bar%21"),
            "\\hello\\world foo bar!");
}

#if FML_OS_LINUX
namespace {

class ScopedEnvVar {
 public:
  explicit ScopedEnvVar(const char* name) : name_(name) {
    if (const char* value = std::getenv(name_)) {
      original_ = value;
    }
  }

  ~ScopedEnvVar() {
    if (original_.has_value()) {
      ::setenv(name_, original_->c_str(), /*overwrite=*/1);
    } else {
      ::unsetenv(name_);
    }
  }

  void Set(const char* value) { ::setenv(name_, value, /*overwrite=*/1); }

  void Unset() { ::unsetenv(name_); }

 private:
  const char* name_;
  std::optional<std::string> original_;
};

}  // namespace

TEST(Paths, GetCachesDirectoryUsesXdgCacheHome) {
  ScopedEnvVar xdg("XDG_CACHE_HOME");
  ScopedEnvVar home("HOME");

  fml::ScopedTemporaryDirectory xdg_dir;
  xdg.Set(xdg_dir.path().c_str());
  home.Unset();

  fml::UniqueFD fd = fml::paths::GetCachesDirectory();
  ASSERT_TRUE(fd.is_valid());
  EXPECT_TRUE(fml::IsDirectory(fd));
}

TEST(Paths, GetCachesDirectoryFallsBackToHomeCache) {
  ScopedEnvVar xdg("XDG_CACHE_HOME");
  ScopedEnvVar home("HOME");

  fml::ScopedTemporaryDirectory home_dir;
  fml::UniqueFD cache_dir =
      fml::OpenDirectory(home_dir.fd(), ".cache", /*create_if_necessary=*/true,
                         fml::FilePermission::kReadWrite);
  ASSERT_TRUE(cache_dir.is_valid());

  // Unset XDG_CACHE_HOME falls back to $HOME/.cache.
  xdg.Unset();
  home.Set(home_dir.path().c_str());
  fml::UniqueFD fd = fml::paths::GetCachesDirectory();
  ASSERT_TRUE(fd.is_valid());
  EXPECT_TRUE(fml::IsDirectory(fd));

  // Relative XDG_CACHE_HOME must be ignored per XDG Base Directory Spec.
  xdg.Set("relative/cache");
  fml::UniqueFD fd_relative = fml::paths::GetCachesDirectory();
  ASSERT_TRUE(fd_relative.is_valid());
  EXPECT_TRUE(fml::IsDirectory(fd_relative));
}

TEST(Paths, GetCachesDirectoryReturnsInvalidWhenMissingOrUnset) {
  ScopedEnvVar xdg("XDG_CACHE_HOME");
  ScopedEnvVar home("HOME");

  xdg.Unset();
  home.Unset();
  EXPECT_FALSE(fml::paths::GetCachesDirectory().is_valid());

  fml::ScopedTemporaryDirectory temp_dir;
  std::string missing = fml::paths::JoinPaths({temp_dir.path(), "nonexistent"});
  xdg.Set(missing.c_str());
  EXPECT_FALSE(fml::paths::GetCachesDirectory().is_valid());
  // Must not create missing directories on read-only filesystems.
  EXPECT_FALSE(fml::IsDirectory(temp_dir.fd(), "nonexistent"));
}
#endif  // FML_OS_LINUX
