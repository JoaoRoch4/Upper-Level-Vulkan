# Upper Level Vulkan massive Template class abstraction library (vkl)

A C++23 layer over **Vulkan-Hpp + VMA + volk** that turns the rules of Vulkan into types, templates and compile-time tables, so the mistakes the validation layer used to catch become build errors or simply can't be written.

It builds into a single static library, `libvkl.a`, with volk, VMA and stb inside. It is the GPU backbone of the desktop build of a media player (Qt Quick on Vulkan). An SDL3 + Dear ImGui test bench drives every part of the library on live frames.

```cpp
vkl::CmdBuffer cmd;                          // no arguments: global device, already recording
cmd.upload(pixels, staging_target);          // staging buffer created and kept alive for you
cmd.use(texture->state(), vke::Use::ShaderRead);   // barrier derived from a constexpr table
std::move(cmd).submit().wait();              // Pending waits in its destructor anyway
```

## Why

Raw Vulkan asks the programmer to remember a long list of rules: which layout an image is in, which stage must wait for which, when an object may be destroyed, which thread may touch a queue. vkl moves each rule into the code:

| Rule | Where vkl enforces it |
|---|---|
| Image layouts and barriers | `ImageState` tracks the current use; `barrier(from, to)` is a `constexpr` table with `static_assert`s |
| Don't destroy what the GPU still uses | `DeletionQueue` retires objects by frame fence; `keep(ref)` ties a lifetime to a command buffer |
| Frame order (wait → acquire → record → present) | `Frame::begin(...)` / `std::move(frame).present()`: the type only allows that order |
| One thread per command pool, one submitter per queue | `GpuThread` owns its pool; `GpuQueue` locks every submit, present and wait |
| Every guarded member accessed under its lock | clang `-Werror=thread-safety` with `OWL_GUARDED_BY`, on `owl::async::mutex` |
| No reference kept past its owner | `OWL_LIFETIMEBOUND` on what returns one: clang warns, and clang 23 follows it along the whole function |
| Ownership | intrusive `ref_ptr`, `unique_ref` / `vram_unique_ptr` / `unique_thread_ptr`, passkey constructors |
| No macros where a template works | `vk_meta.hpp`: `c()`, `result()`, `failed()`, `vke::Ext`, `ext_names<...>`, `is_srgb` |

## Features

- **Device setup**: `GpuFactory` → `GpuContext` (instance, debug messenger, device, queue, deletion queue). Validation, synchronization validation and object naming are on in Debug and RelWithDebInfo, and compiled out in Release.
- **Memory**: `Allocator` over VMA; `GpuBuffer`, `GpuImage` and `GpuTexture` (PNG via stb). Factories take `Desc` structs with designated initializers. `allocation_count()` and `stats_json()` expose the GPU heap.
- **Recording**: `vkl::Cmd` *is* a `vk::CommandBuffer`, so every Vulkan-Hpp call still works. It adds `use`, `fill`, `copy`, `upload`, `to_host`, `blit_fit`, `render` (RAII render pass), `label` (debug region) and `keep(ref)`.
- **One-shot work**: `CmdBuffer` (recycled pool + buffer + fence, any thread) → `Pending`.
- **Windows**: `Presenter` bundles surface, swapchain, command pool and frame ring. It handles resize, out-of-date, minimized and present-mode changes; several windows can share one device.
- **GPU threads**: `GpuThread` is a worker with its own command pool and a timeline semaphore. `submit(record, done)` returns a `Ticket`; jobs run in order and see each other's writes. `assign(lambda or void(*)())` swaps the loop body without restarting the thread. A slow GPU is reported as `Hung`; `gpu_threads()` feeds a debug panel.
- **Ownership**: `ref_ptr` (like `winrt::com_ptr`), `RefSlot` (a global owner that can be replaced from any thread), `unique_ref` (one owner, destroyed at end of scope).
- **Diagnostics**: `vkl::or_throw(call)` turns a failed result into `vkl::exception`. The report covers the code and its meaning from `vk.xml`, and whether the command is documented to return it. It adds what to do, the thread it happened on (vkl's own are named `<name>-owl`), then your line and vkl's line, printed as in the source with colors and clickable editor links. The validation messages that came just before, the GPU heaps for memory errors and the call stack follow. Sections with nothing known are left out. On a Windows console it turns on ANSI colors and writes UTF-16, and editor links use `/C:/...` paths. See `docs/diagnosis.png`.
- **Crash files**: every `vkl::exception` also writes, on the failing thread before unwinding, `vkl-crash-<time>-<pid>.txt` (the report, the last 64 log lines of every thread, process and GPU memory, GPU threads, and the structs involved with the docs read from clang's AST), `.vram.json` (VMA's dump, for GpuMemDumpVis) and a process dump (`.core` through gcore on Linux, `.dmp` through `MiniDumpWriteDump` on Windows). The previous set is deleted first. `VKL_CRASH_DIR` picks the folder (default `vkl-crash/` next to the executable) and turns it on in Release; `VKL_CRASH=0` and `VKL_CRASH_DUMP=0` turn it off.
- **Shaders (vkc)**: `libvkc.a`, namespace `vkc`. Create a starter file per language (GLSL, HLSL, Slang, OpenCL C, or SPIR-V assembled by SPIRV-Tools), build only what changed (glslang, dxc, slangc or clspv, found in PATH), validate with SPIRV-Tools, and load the result as words or as a `vk::UniqueShaderModule`:
  ```cpp
  using namespace vkl::file;
  auto src = vkc::file<type::glsl>::create("blur", pwd);   // blur.comp.glsl
  auto spv = src->build();                                  // spv/blur.comp.glsl.spv, validated
  auto mod = spv->load<vk::ShaderModule>();
  vkc::build<type::slang>("shaders");  vkc::clean();  vkc::rebuild();
  ```
- **Slang**: one `.slang` can hold a whole pipeline. slangc writes one `.spv` with every entry point, and each stage is picked by type, or by name when two fit. Imported modules count for incremental builds and hot reload; separate textures and samplers, `ParameterBlock` and `uniform` parameters are reflected; for GLES, every entry point gets a text of its own:
  ```cpp
  auto vs = vkshd::shader<vkc::Stage::vertex>::compile("tri.slang");     // vertexMain
  auto fs = vkshd::shader<vkc::Stage::fragment>::compile("tri.slang");   // fragmentMain, the same .spv
  auto a  = vkshd::shader<vkc::Stage::compute>::compile("many.slang", { .entry = "twice" });
  vkpipe::use(cmd, *pipe).bind("material.albedo", view, layout).bind("material.smooth", sampler).push(factor);
  ```
- **Shaders and pipelines (vkshd, vkpipe)**: shaders reflect themselves (SPIRV-Reflect), so pipeline layouts are never written by hand; resources are bound by name, descriptor sets are managed per recording; compute and graphics (dynamic rendering) pipelines, or `VK_EXT_shader_object` with no pipeline at all; a disk pipeline cache; hot reload of edited sources:
  ```cpp
  auto cs   = vkshd::shader<vkc::Stage::compute>::compile("double.comp.glsl");
  auto pipe = vkpipe::pipeline<vkpipe::kind::compute>::create({ .shader = *cs, .cache = *vkpipe::Cache::open() });
  vkpipe::use(cmd, **pipe).bind("values", buffer).dispatch(16);
  vkpipe::reload_all();   // once a frame: edited shaders swap in
  ```
- **OpenGL ES context and thread (glesk)**: what vkl's `GpuThread` is, for GLES, on top of vkg. A GLES 3.2 context with no window, a thread that owns it, fences behind every job and the driver's debug messages. `libglesk.a` links EGL and GLES only (no Vulkan, no Qt).
  ```cpp
  auto gpu = glesk::GpuThread::create({ .name = "blur" });   // thread "blur-owl"
  (*gpu)->submit(
      [](glesk::Worker& worker) -> vkg::Result<vkg::Buffer> { /* dispatch */ return blocks; },
      [](glesk::Result<vkg::Buffer> blocks) { /* the GPU is done: blocks->read() doesn't wait */ });
  ```
- **OpenGL ES (vkg)**: the same shaders and the same way of binding on GLES 3.2, for platforms that draw through GLES (the Android player, inside Qt Quick). vkc translates each shader at build time (`BuildDesc::gles`, SPIRV-Cross) into GLSL ES with its reflection in a comment header; `libvkg.a` loads it with nothing but the context's own `getProcAddress`. Video frames from MediaCodec are external textures: mark the sampler `// vkg:external frame` in the shader.
  ```cpp
  vkg::init(get_proc_address);
  auto video = vkg::pipeline<vkg::kind::graphics>::create({ .vertex = *vs, .fragment = *fs });
  vkg::use(*video).bind("frame", vkg::Texture::adopt_external(id, w, h)).viewport(w, h).draw(3);
  ```
- **Hello triangle**: `tests/examples/triangle/` is the whole stack in ~150 lines: SDL3 window, `Presenter`, GLSL compiled at start-up, a graphics pipeline, a push constant for the rotation. Edit `triangle.frag.glsl` while `vkl_triangle` runs and the next frame uses it (`docs/triangle.png`: before and after such an edit).
- **Inside Qt (vkqt)**: a Qt Quick item, or a window without QML, drawn by the vkl. You write a `Painter`; the picture becomes a texture of Qt's scene graph, on the same device, with no copy, so opacity, clip, rotation and layers work as on any item. `libvkqt.a` is a library of its own: the others never see Qt.
  ```cpp
  class Blur : public vkqt::Item   // QML_ELEMENT, properties... as any QQuickItem
  {
      auto make_painter(const vkqt::Surface& surface) -> vkqt::Result<std::unique_ptr<vkqt::Painter>> override;   // pipelines, textures
      void sync(vkqt::Painter& painter) override;   // before each new picture: hand over the item's state
  };

  const QGuiApplication app{ argc, argv };
  const auto quick = vkqt::Quick::start(vkl::GpuFactory{}.app_name("player"));   // before the first window
  ```
- **A cube in Qt Quick**: `tests/examples/qml_cube/` is a rock cube with a physically based material (color, normal, occlusion, roughness and metalness maps, CC0, from Poly Haven), a moving lamp, and a floor and a wall that take its soft shadow. The same QML and the same shaders twice: on GLES 3.2 through vkg (`vkl_example_qml_cube`, a `QSGRenderNode`) and on Vulkan through vkqt (`vkl_example_qml_cube_vulkan`; `--window` for the one without QML). `python build.py --qml /opt/Qt/6.12.1/gcc_64` builds both. ![cube](docs/qml-cube-vulkan.png)
- **The same cube with SDL3 alone**: `tests/examples/sdl_cube/` draws that scene, with the same shaders, in a Wayland window made by SDL3 through the owl-stl's `owl::sdl`: no Qt, no QML, no ImGui. `vkl_example_sdl_cube` is GLES 3.2 (vkg), `vkl_example_sdl_cube_vulkan` is Vulkan (`Presenter` + vkpipe); the bench's option builds both. Without a monitor: `tests/examples/sdl_cube/headless.sh <build dir>`. ![cube](docs/sdl-cube.png)
- **Introspection**: `tools/vkl_meta.py` reads clang's AST and generates `meta_generated.hpp`: every `vke` enum by name with its doc comment, and every `VKL_REFLECT` struct's fields with type, default value and doc. All of it is `constexpr`.

## Building

Requirements: CMake ≥ 3.25 and clang ≥ 18 (default) or GCC ≥ 14. Tested on Ubuntu 24.04 and Fedora 42 (Nobara's base). Running the bench also needs Wayland. Dependencies are fetched at pinned commits.

```sh
python build.py --doctor             # what's missing and how to install it
python build.py --test               # Debug build + ctest
python build.py --type release       # no validation, no logs
python build.py --gcc                # GCC instead of clang
python build.py --mingw --test       # Windows .exe via MinGW-w64; tests run in wine
python build.py --tidy               # clang-tidy report (build/tidy/tidy.txt)
python build.py --emit ast,ir,asm    # per-source AST, LLVM IR and assembly
python build.py --meta               # regenerate include/vkl/meta_generated.hpp
python build.py --qml /opt/Qt/6.12.1/gcc_64   # + libvkqt.a and the Qt Quick examples
python build.py --install ~/.local   # lib/libvkl.a + headers
# every build leaves its .a files in libs/<build>/
tests/bench_headless.sh build/clang-debug 60 2   # bench, 2 windows, private Weston
```

`compile_commands.json` is linked at the repository root for clangd.

### vcpkg (optional)

The library itself fetches its dependencies with CMake's FetchContent. `vcpkg.json` is a manifest for the optional extras, pinned with a `builtin-baseline`:

| Feature | Default | Brings | Used by |
|---|---|---|---|
| `reflect` | yes | reflect-cpp | `vkl_example_reflect` |

With `VCPKG_ROOT` set (or vcpkg in `~/.local/share/vcpkg`), `python build.py --reflect` installs the manifest through vcpkg's CMake toolchain into `build/<build>-vcpkg`. Without `--reflect` or `--ktx`, vcpkg is not used.

### Using it from CMake

```cmake
add_subdirectory(vkl)                        # or FetchContent
target_link_libraries(my_app PRIVATE vkl::vkl)
```

### Windows (cross-compiled with MinGW-w64)

`python build.py --mingw` builds `.exe` files from Linux with `x86_64-w64-mingw32-g++-posix` (GCC 13 is enough) through `cmake/mingw64.cmake`. With `--test`, ctest runs them in wine, whose `winevulkan` forwards to the host's Vulkan driver. wine needs a display for that; without one, `build.py` uses `xvfb-run`. wine has no Windows validation layer, so the deliberate-mistake checks are reported as `[SKIP]` there, and only there.

Packages: `g++-mingw-w64-x86-64-posix wine64 xvfb` (Debian/Ubuntu), `mingw64-gcc-c++ mingw64-winpthreads-static wine xorg-x11-server-Xvfb` (Fedora/Nobara), `mingw-w64-gcc wine xorg-server-xvfb` (Arch/CachyOS). `python build.py --doctor` prints them for your system.

### Termux (Android)

vkl compiles in Termux with clang and libc++, and the headless test runs there. Android itself never uses vkl for rendering: the media player uses OpenGL ES on Android. Many phone GPUs expose only Vulkan 1.1, while vkl requires 1.3.

## Layout

```
include/vkl/   public API (vk_config.hpp first: volk + Vulkan-Hpp without exceptions)
src/           implementation, PCH, unity batches
tests/
  headless/    79 checks without a window; deliberate errors must be caught by name
  examples/    one program per feature (gpu_thread, reflect)
  meta/        static_asserts on the AST-generated descriptions
  bench/       SDL3 + Dear ImGui, N windows, --frames N for unattended runs
tools/         vkl_meta.py (AST → constexpr metadata)
docs/          PROGRESSO.md (steps, measurements, next steps)
```

## Testing

- **Headless**: runs on lavapipe or a real GPU with `VK_LAYER_KHRONOS_validation` and sync validation. Any validation message fails the run. The test also provokes errors on purpose (wrong layout, write-after-write) and checks each one is reported.
- **Bench**: `vkl_bench --frames 60 --windows 2` exercises textures, blits, deletion, GPU threads and present-mode changes, then exits with code 2 if validation complained.
- **Proven by removal**: each synchronization mechanism (queue lock, ticket ordering, `finish_writes`, the self-release hook) was switched off once to show the exact error it prevents. The findings are listed in `CLAUDE.md`.

## Status

Personal project, not published as a package. The API is still moving; see `docs/PROGRESSO.md` for what's done and what's next: a separate transfer/compute queue for `GpuThread`, GPU-side waits between threads and frames, and integration with the media player's Qt Quick renderer.
