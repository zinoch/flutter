The Flutter Engine is window toolkit agnostic. If you want to build Flutter embedders on one of the platforms not supported out of the box (i.e, iOS & Android), this page is for you.

This is a very low level API and is not suitable for beginners.

* The window toolkit agnostic component of the Flutter engine is available as a dynamic library in the `flutter_engine` GN target in [`//shell/platform/embedder:flutter_engine`](https://github.com/flutter/flutter/blob/5517cc9b3b3bcf12431b47f495e342a30b738835/engine/src/flutter/shell/platform/embedder/BUILD.gn#L558).
* That target must be built as part of the host GN build. Such builds are already available for desktop Linux & Mac. If you want to target another platform, you will have to configure a GN toolchain for the same.
* You may build this target yourself or download the same artifacts uploaded by the buildbots on each commit.
  * The Mac buildbot uploads the artifacts to a known location. Access it here [`https://storage.googleapis.com/flutter_infra_release/flutter/FLUTTER_HASH/darwin-x64/FlutterEmbedder.framework.zip`](https://storage.googleapis.com/flutter_infra_release/flutter/e672b006cb34c921db85b8e2f482ed3144a4574b/darwin-x64/FlutterEmbedder.framework.zip).
    * Replace `FLUTTER_HASH` with the SHA of the Flutter commit you wish to use.
  * The Linux buildbot uploads the artifacts to a known location. Access it here [`https://storage.googleapis.com/flutter_infra_release/flutter/FLUTTER_HASH/linux-x64/linux-x64-embedder.zip`](https://storage.googleapis.com/flutter_infra_release/flutter/e672b006cb34c921db85b8e2f482ed3144a4574b/linux-x64/linux-x64-embedder.zip)
    * Replace `FLUTTER_HASH` with the SHA of the Flutter commit you wish to use.
    * The binary is not stripped and contains debug information. Embedders are advised to strip the binary before deployment.
  * The Windows buildbot uploads the artifacts to a known location. Access it here [`https://storage.googleapis.com/flutter_infra_release/flutter/FLUTTER_HASH/windows-x64/windows-x64-embedder.zip`](https://storage.googleapis.com/flutter_infra_release/flutter/e672b006cb34c921db85b8e2f482ed3144a4574b/windows-x64/windows-x64-embedder.zip)
    * Replace `FLUTTER_HASH` with the SHA of the Flutter commit you wish to use.
* The Flutter engine API has no platform specific dependencies, has a stable ABI and is available in its entirety in a [single C header file available here](https://github.com/flutter/flutter/blob/main/engine/src/flutter/shell/platform/embedder/embedder.h).
* To use as a guide, you may use [this example embedder that uses GLFW](https://github.com/flutter/flutter/blob/main/engine/src/flutter/examples/glfw/FlutterEmbedderGLFW.cc) for window management and rendering.

## Dart VM Service Artifacts

Unless `--disable-vm-service` is passed in `FlutterProjectArgs.command_line_argv`, debug and profile builds require the VM service snapshot artifacts alongside the embedder library:

* **Debug (JIT)**: Requires `vmservice_snapshot.dill`, which is included in debug `*-embedder.zip` archives, at `Resources/vmservice_snapshot.dill` inside `FlutterEmbedder.framework.zip` (`Versions/A/Resources/vmservice_snapshot.dill` in the framework bundle), and built by `//flutter/shell/platform/embedder:flutter_engine` (via `//flutter/shell/vmservice:vmservice_snapshot_dill`). At runtime, the engine does not search inside `FlutterEmbedder.framework/Resources/`, so macOS embedders must copy `FlutterEmbedder.framework/Resources/vmservice_snapshot.dill` into one of the searched locations:
  * `<assets_path>/` (configured via `FlutterProjectArgs.assets_path`)
  * `<dirname(application_kernel_asset)>/`
  * `<executable_dir>/`
  * `<executable_dir>/../`
  * the current working directory
* **Profile (AOT)**: Requires the AOT-compiled VM service snapshot shared library built by `//flutter/shell/platform/embedder:flutter_engine` (via `//flutter/shell/vmservice:vmservice_snapshot`) or taken from the platform-specific profile engine archives (`linux-*-flutter-gtk.zip`, `windows-*-flutter.zip`, `darwin-x64-profile/framework.zip`, `ios-profile/artifacts.zip`, or the Android profile engine JAR in `android-*-profile/artifacts.zip`; `*-embedder.zip` and `FlutterEmbedder.framework.zip` are only published for debug builds). At runtime, the engine searches for the library using the platform dynamic loader and relative to `<executable_dir>/` and `<executable_dir>/../` at these default paths:
  * **Linux / Android**: `libvmservice_snapshot.so`, `lib/libvmservice_snapshot.so`
  * **Windows**: `libvmservice_snapshot.dll`, `data\libvmservice_snapshot.dll`
  * **macOS / iOS**: `Frameworks/VMService.framework/VMService`, `libvmservice_snapshot.dylib`

  You can override the search paths with `--aot-vmservice-shared-library-name`.
* **Release**: The Dart VM service is disabled in release builds, so no VM service snapshot artifacts are required.

## Memory Management

Custom embedders running on memory-constrained devices can coordinate with the engine and Dart VM using the embedder API:

* **Signaling memory pressure**: Call `FlutterEngineNotifyLowMemoryWarning` (or `FlutterEngineProcTable.NotifyLowMemoryWarning` in [embedder.h](https://github.com/flutter/flutter/blob/main/engine/src/flutter/shell/platform/embedder/embedder.h)) when the host platform detects low memory. Internally, the engine:
  * Calls `Dart_NotifyLowMemory()` in the Dart VM to notify it of low memory.
  * Posts a low-memory notification to the raster thread to purge renderer caches (clearing Impeller's render target cache and cached textures, or calling `performDeferredCleanup(0)` on Skia's `GrDirectContext`).
  * Dispatches `{"type": "memoryPressure"}` on the `flutter/system` platform channel, which triggers `ServicesBinding.handleMemoryPressure` (clearing `rootBundle`), `PaintingBinding.handleMemoryPressure` (calling `PaintingBinding.instance.imageCache.clear()`, which evicts cached images while retaining live image references — call `ImageCache.clearLiveImages()` separately if live cache references must also be cleared), and `WidgetsBindingObserver.didHaveMemoryPressure` callbacks.

  This call is a notification rather than a guarantee of immediate or complete reclamation: work is posted asynchronously across engine threads, and OS-level memory return depends on the Dart VM, renderer backend, and active application references.
* **Capping the Dart old-generation heap**: Set `FlutterProjectArgs.dart_old_gen_heap_size` (in MB) to bound only the Dart VM's old-generation heap (`> 0` for a limit in MB, `0` for unlimited, `-1` for the Dart VM default); it does not cap total process memory or GPU memory. This setting applies only when the Dart VM is first started in the process — if a Dart VM is already running in the same process, `DartVMRef::Create` reuses the existing VM and ignores new launch arguments. Because zero-initializing `FlutterProjectArgs` leaves `dart_old_gen_heap_size` as `0` (unlimited) and overrides `--old-gen-heap-size` from `command_line_argv` whenever `struct_size` includes the field (older `struct_size` values without the field default to `-1`), set `dart_old_gen_heap_size` explicitly when targeting low-RAM devices.
* **Engine switches and Dart VM flags**:
  * Remember that `FlutterProjectArgs.command_line_argv[0]` is interpreted as the executable name and ignored during flag parsing; pass engine switches starting at index `1`.
  * When using Skia, you can cap Skia's GPU resource cache with `--resource-cache-max-bytes-threshold=<bytes>`.
  * Flags passed via `--dart-flags` are checked against the build-mode-specific allowlist in [`switches.cc`](https://github.com/flutter/flutter/blob/main/engine/src/flutter/shell/common/switches.cc); disallowed flags terminate startup.
* **Shutting down the Dart VM and collecting AOT data**: Set `FlutterProjectArgs.shutdown_dart_vm_when_done = true` on **all** engine launches in the process if you want the Dart VM to shut down when the last `FlutterEngine` instance terminates (mixing `false` and `true` across launches in the same process fails a runtime check). Calling `FlutterEngineCollectAOTData` is only safe after **all** `FlutterEngine` instances launched with that `FlutterEngineAOTData` have terminated and all of those instances were launched with `shutdown_dart_vm_when_done = true`.
* **Application-side disposal**: In Dart code, observe `WidgetsBindingObserver.didHaveMemoryPressure` to release application caches and explicitly call `.dispose()` on application-owned, native-backed `dart:ui` objects (such as `Image`, `Picture`, `Scene`, and `Paragraph` instances created or cloned by the application) when they are no longer needed rather than relying solely on garbage collection.

## Custom Engine Build Support

While we do not object to teams creating custom builds of the Flutter engine for their purposes, we do not support this configuration. Not supporting it means that we do not commit to any timelines for fixing bugs that may come up in such a configuration, even for customers for which we would usually be willing to make commitments (see the [Issue Hygiene](../contributing/issue_hygiene/README.md) page). It also means that we encourage teams to view such configurations as short-term solutions only and encourage teams to transition away from such configurations at the earliest possible opportunity.

We do not expect custom engine builds to be long-term sustainable. They are not supported on any platform where we plan to be the publisher of a Flutter runtime distinct from the applications that run on the runtime, and they require significant effort to port to our new target platforms such as Web and desktop. There is also an expensive maintenance burden (for example, if we add new features, a custom engine build would need to be updated to support that feature).

We would generally recommend using custom engine builds only when porting Flutter to platforms that are not supported out of the box, for example in embedded hardware.
