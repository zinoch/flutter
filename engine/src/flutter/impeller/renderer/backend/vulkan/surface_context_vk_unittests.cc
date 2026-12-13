// Copyright 2013 The Flutter Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <sys/types.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "flutter/fml/file.h"
#include "flutter/fml/synchronization/waitable_event.h"
#include "flutter/fml/time/time_delta.h"
#include "gtest/gtest.h"
#include "impeller/base/validation.h"
#include "impeller/renderer/backend/vulkan/pipeline_cache_vk.h"
#include "impeller/renderer/backend/vulkan/pipeline_library_vk.h"
#include "impeller/renderer/backend/vulkan/surface_context_vk.h"
#include "impeller/renderer/backend/vulkan/test/mock_vulkan.h"
#include "impeller/renderer/pipeline_descriptor.h"
#include "impeller/renderer/surface.h"
#include "impeller/renderer/vertex_descriptor.h"

namespace impeller {
namespace testing {

namespace {
vk::UniqueSurfaceKHR CreateSurface(const ContextVK& context) {
#if FML_OS_DARWIN
  impeller::vk::MetalSurfaceCreateInfoEXT createInfo = {};
  auto [result, surface] =
      context.GetInstance().createMetalSurfaceEXTUnique(createInfo);
  FML_DCHECK(result == vk::Result::eSuccess);
  return std::move(surface);
#else
  return {};
#endif  // FML_OS_DARWIN
}
}  // namespace

TEST(SurfaceContextVK, TearsDownSwapchain) {
  SetSwapchainImageSize({100, 100});
  std::shared_ptr<ContextVK> context = MockVulkanContextBuilder().Build();

  vk::UniqueSurfaceKHR surface = CreateSurface(*context);
  SurfaceContextVK surface_context(context);

  EXPECT_TRUE(surface_context.SetWindowSurface(std::move(surface), {100, 100}));
  EXPECT_NE(surface_context.AcquireNextSurface(), nullptr);

  surface_context.TeardownSwapchain();

  EXPECT_EQ(surface_context.AcquireNextSurface(), nullptr);
}

TEST(SurfaceContextVK, UpdateSurfaceSizeWithoutSwapchainIsNoOp) {
  SetSwapchainImageSize({100, 100});
  std::shared_ptr<ContextVK> context = MockVulkanContextBuilder().Build();
  SurfaceContextVK surface_context(context);

  // No swapchain has been set yet.
  surface_context.UpdateSurfaceSize({200, 200});
  EXPECT_EQ(surface_context.AcquireNextSurface(), nullptr);

  // The swapchain was torn down and re-creating it failed.
  EXPECT_TRUE(
      surface_context.SetWindowSurface(CreateSurface(*context), {100, 100}));
  surface_context.TeardownSwapchain();
  {
    ScopedValidationDisable disable_validation;
    EXPECT_FALSE(surface_context.SetSwapchain(nullptr));
  }
  surface_context.UpdateSurfaceSize({200, 200});
  EXPECT_EQ(surface_context.AcquireNextSurface(), nullptr);

  // A later successful re-creation still produces surfaces.
  EXPECT_TRUE(
      surface_context.SetWindowSurface(CreateSurface(*context), {100, 100}));
  EXPECT_NE(surface_context.AcquireNextSurface(), nullptr);
}

TEST(SurfaceContextVK, ForwardsSubmissionTracker) {
  std::shared_ptr<ContextVK> context = MockVulkanContextBuilder().Build();
  SurfaceContextVK surface_context(context);

  EXPECT_NE(surface_context.GetSubmissionTracker(), nullptr);
  EXPECT_EQ(surface_context.GetSubmissionTracker(),
            context->GetSubmissionTracker());
}

TEST(SurfaceContextVK, TeardownSwapchainPersistsDirtyPipelineCache) {
  SetSwapchainImageSize({100, 100});
  fml::ScopedTemporaryDirectory temp_dir;
  fml::AutoResetWaitableEvent entered_persist;
  std::shared_ptr<ContextVK> context =
      MockVulkanContextBuilder()
          .SetSettingsCallback([&temp_dir](ContextVK::Settings& settings) {
            settings.cache_directory = fml::Duplicate(temp_dir.fd().get());
          })
          .SetGetPipelineCacheDataCallback(
              [&entered_persist](VkDevice, VkPipelineCache, size_t* data_size,
                                 void* data) -> VkResult {
                constexpr std::array<uint8_t, 4> kCacheData = {7, 8, 9, 10};
                if (!data) {
                  *data_size = kCacheData.size();
                  return VK_SUCCESS;
                }
                const size_t copy_size =
                    std::min(*data_size, kCacheData.size());
                std::memcpy(data, kCacheData.data(), copy_size);
                *data_size = copy_size;
                entered_persist.Signal();
                return VK_SUCCESS;
              })
          .Build();
  ASSERT_NE(context, nullptr);

  SurfaceContextVK surface_context(context);
  EXPECT_TRUE(
      surface_context.SetWindowSurface(CreateSurface(*context), {100, 100}));
  EXPECT_NE(surface_context.AcquireNextSurface(), nullptr);

  // Requesting a new pipeline marks the pipeline cache as dirty.
  PipelineDescriptor desc;
  desc.SetVertexDescriptor(std::make_shared<VertexDescriptor>());
  auto pipeline = surface_context.GetPipelineLibrary()
                      ->GetPipeline(desc, /*async=*/false)
                      .Get();
  ASSERT_NE(pipeline, nullptr);

  auto functions = GetMockVulkanFunctions(context->GetDevice());
  const auto count_persist_calls = [&functions]() {
    return std::count(functions->begin(), functions->end(),
                      "vkGetPipelineCacheData");
  };
  // Only 1 frame was acquired, so the periodic persist has not run yet.
  EXPECT_EQ(count_persist_calls(), 0);
  EXPECT_FALSE(fml::FileExists(temp_dir.fd(), "flutter.impeller.vkcache"));

  surface_context.TeardownSwapchain();
  // Wait for the persist that TeardownSwapchain posted to the worker thread.
  ASSERT_FALSE(
      entered_persist.WaitWithTimeout(fml::TimeDelta::FromSeconds(30)));
  // Persists are serialized, so this blocks until the background persist has
  // finished writing to disk.
  PipelineLibraryVK::Cast(*context->GetPipelineLibrary())
      .GetPSOCache()
      ->PersistCacheToDisk();

  EXPECT_TRUE(fml::FileExists(temp_dir.fd(), "flutter.impeller.vkcache"));
  // A size query and a data copy each for the teardown persist and the
  // synchronizing persist above.
  EXPECT_EQ(count_persist_calls(), 4);
  surface_context.Shutdown();
}

TEST(SurfaceContextVK, ReadOnlyCacheDirectoryDoesNotPersistPipelineCache) {
  SetSwapchainImageSize({100, 100});
  fml::ScopedTemporaryDirectory temp_dir;
  std::shared_ptr<ContextVK> context =
      MockVulkanContextBuilder()
          .SetSettingsCallback([&temp_dir](ContextVK::Settings& settings) {
            settings.cache_directory = fml::Duplicate(temp_dir.fd().get());
            settings.cache_directory_read_only = true;
          })
          .Build();
  ASSERT_NE(context, nullptr);

  SurfaceContextVK surface_context(context);
  EXPECT_TRUE(
      surface_context.SetWindowSurface(CreateSurface(*context), {100, 100}));
  EXPECT_NE(surface_context.AcquireNextSurface(), nullptr);

  PipelineDescriptor desc;
  desc.SetVertexDescriptor(std::make_shared<VertexDescriptor>());
  auto pipeline = surface_context.GetPipelineLibrary()
                      ->GetPipeline(desc, /*async=*/false)
                      .Get();
  ASSERT_NE(pipeline, nullptr);

  auto pso_cache =
      PipelineLibraryVK::Cast(*context->GetPipelineLibrary()).GetPSOCache();
  ASSERT_NE(pso_cache, nullptr);
  EXPECT_TRUE(pso_cache->IsReadOnly());

  surface_context.TeardownSwapchain();
  pso_cache->PersistCacheToDisk();

  auto functions = GetMockVulkanFunctions(context->GetDevice());
  EXPECT_EQ(std::count(functions->begin(), functions->end(),
                       "vkGetPipelineCacheData"),
            0);
  EXPECT_FALSE(fml::FileExists(temp_dir.fd(), "flutter.impeller.vkcache"));
  surface_context.Shutdown();
}

TEST(SurfaceContextVK, SynchronousPersistWaitsForInFlightAsyncPersist) {
  SetSwapchainImageSize({100, 100});
  fml::ScopedTemporaryDirectory temp_dir;
  fml::AutoResetWaitableEvent async_persist_entered;
  fml::ManualResetWaitableEvent allow_async_persist_finish;
  std::atomic_bool blocked_once = false;
  std::shared_ptr<ContextVK> context =
      MockVulkanContextBuilder()
          .SetSettingsCallback([&temp_dir](ContextVK::Settings& settings) {
            settings.cache_directory = fml::Duplicate(temp_dir.fd().get());
          })
          .SetGetPipelineCacheDataCallback(
              [&async_persist_entered, &allow_async_persist_finish,
               &blocked_once](VkDevice, VkPipelineCache, size_t* data_size,
                              void* data) -> VkResult {
                constexpr std::array<uint8_t, 4> kCacheData = {1, 2, 3, 4};
                if (!data) {
                  if (!blocked_once.exchange(true)) {
                    async_persist_entered.Signal();
                    allow_async_persist_finish.WaitWithTimeout(
                        fml::TimeDelta::FromSeconds(30));
                  }
                  *data_size = kCacheData.size();
                  return VK_SUCCESS;
                }
                const size_t copy_size =
                    std::min(*data_size, kCacheData.size());
                std::memcpy(data, kCacheData.data(), copy_size);
                *data_size = copy_size;
                return VK_SUCCESS;
              })
          .Build();
  ASSERT_NE(context, nullptr);

  auto& pipeline_library =
      PipelineLibraryVK::Cast(*context->GetPipelineLibrary());

  // Compile a pipeline synchronously to mark cache_dirty_ = true.
  PipelineDescriptor desc;
  desc.SetVertexDescriptor(std::make_shared<VertexDescriptor>());
  auto pipeline =
      context->GetPipelineLibrary()->GetPipeline(desc, /*async=*/false).Get();
  ASSERT_NE(pipeline, nullptr);

  // Start an async persist (which clears cache_dirty_ to false and enters
  // vkGetPipelineCacheData on the worker thread behind our barrier).
  pipeline_library.PersistPipelineCacheToDisk(/*async=*/true);
  ASSERT_FALSE(
      async_persist_entered.WaitWithTimeout(fml::TimeDelta::FromSeconds(30)));
  EXPECT_FALSE(fml::FileExists(temp_dir.fd(), "flutter.impeller.vkcache"));

  // Run synchronous teardown persist on another thread so we can verify it
  // does not return before the in-flight async persist has written the cache
  // (even though cache_dirty_ was already cleared).
  fml::AutoResetWaitableEvent teardown_started;
  fml::AutoResetWaitableEvent sync_persist_finished;
  std::thread teardown_thread([&]() {
    teardown_started.Signal();
    pipeline_library.PersistPipelineCacheToDisk(/*async=*/false);
    sync_persist_finished.Signal();
  });
  ASSERT_FALSE(
      teardown_started.WaitWithTimeout(fml::TimeDelta::FromSeconds(30)));

  // Allow the in-flight async persist to complete; once teardown returns,
  // flutter.impeller.vkcache must exist on disk.
  allow_async_persist_finish.Signal();
  ASSERT_FALSE(
      sync_persist_finished.WaitWithTimeout(fml::TimeDelta::FromSeconds(30)));
  teardown_thread.join();

  EXPECT_TRUE(fml::FileExists(temp_dir.fd(), "flutter.impeller.vkcache"));
  auto functions = GetMockVulkanFunctions(context->GetDevice());
  EXPECT_GE(std::count(functions->begin(), functions->end(),
                       "vkGetPipelineCacheData"),
            2);
  context->Shutdown();
}

}  // namespace testing
}  // namespace impeller
