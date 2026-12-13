// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <unistd.h>

#include <cstdlib>
#include <string>

#include "flutter/fml/file.h"
#include "flutter/fml/paths.h"

namespace fml {
namespace paths {

std::pair<bool, std::string> GetExecutablePath() {
  const int path_size = PATH_MAX;
  char path[path_size] = {0};
  auto read_size = ::readlink("/proc/self/exe", path, path_size);
  if (read_size == -1) {
    return {false, ""};
  }
  return {true, std::string{path, static_cast<size_t>(read_size)}};
}

fml::UniqueFD GetCachesDirectory() {
  std::string cache_path;
  const char* xdg_cache_home = std::getenv("XDG_CACHE_HOME");
  if (xdg_cache_home != nullptr && xdg_cache_home[0] == '/') {
    cache_path = xdg_cache_home;
  } else {
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] != '/') {
      return {};
    }
    cache_path = JoinPaths({home, ".cache"});
  }
  return OpenDirectory(cache_path.c_str(), /*create_if_necessary=*/false,
                       fml::FilePermission::kRead);
}

}  // namespace paths
}  // namespace fml
