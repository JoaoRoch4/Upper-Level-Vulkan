# Progresso da vkl

Estado em 2026-11-10. Uma etapa por commit: `git log` conta a história; `git show <hash>` mostra só aquela mudança.

![bench](bench.png)

![duas janelas](bench-2-windows.png)

## Feito

| Etapa | Commit | O que entrou |
|---|---|---|
| Base | `8a74bc7` | volk (sem linkar libvulkan), `GpuFactory` → `GpuContext`, VMA (`Allocator`, `GpuBuffer`, `GpuImage`), `TextureFactory` (PNG por stb), `Swapchain`, `CommandPool`/`FrameRing`, `ref_ptr` intrusivo, passkey |
| Debug | `9c02539` | messenger, sync validation (`layer_settings` ou `validation_features`), nome em todo objeto, teste headless que provoca erros de propósito |
| Tempo de vida | `63805d3` | `DeletionQueue`: objeto da GPU só morre depois do frame que o usa |
| Nomes curtos | `805bf90`, `cf4ca95` | aliases de tipo e structs de valores (`Stage::eFrag`, `Layout::eShaderRead`) |
| Exemplo | `3c7108e` | `blit_fit` com letterbox inteiro (`fit()` constexpr) |
| Sem macros | `d6c1891` | `vk_meta.hpp`: `c()`, `result()`, `failed()`, `vke::Ext`, `ext_names<>`, `is_srgb` |
| Bench | `bf5b571` | SDL3 + ImGui (Wayland): GPU, frame, texturas, memória, validação; `--frames N` |
| API robusta | `e11d331` | `vke::Use` + `barrier(from,to)` constexpr, `ImageState`, `Frame::begin`/`present() &&`, `defer()` |
| Build | `677efad` | `libvkl.a` com volk/VMA/stb dentro, PCH + unity, testes separados, install |
| Termux | `a92d938` | libc++ sem `std::move_only_function` |
| Ferramentas | `6c52cd1` | `build.py`, `CLAUDE.md`, skill no repo, bench opcional (`VKL_BUILD_BENCH`) |
| Threads | `a220f5c` | `GpuQueue` (fila com mutex), `GpuThread` (pool próprio + tickets de timeline), painel "GPU threads" |
| Exemplo | `451d339` | `tests/examples/gpu_thread.cpp`: upload + readback, staging solto no `done` |
| Janelas | `a833f09` | N janelas ImGui num processo: `BenchWindow`, `DeletionQueue` conta rings, flush com lock da fila |

| API v2 | `67d0dcb` | `Cmd`, `CmdBuffer`/`Pending`, `keep()`, `Presenter`, `RefSlot` + `global::worker`, `GpuThread::assign`; clang padrão, `--emit`, `--tidy`, vcpkg + reflect-cpp, `stats_json` |
| Donos únicos | `5be6afe` | `unique_ref`, `vram_unique_ptr`, `unique_thread_ptr`, `allocation_count()`, `finish_writes`, `tests/bench_headless.sh` |
| Thread safety + meta | `526a4e7` | `-Werror=thread-safety` com `Mutex`/`Lock` anotados (achou `next_` lido sem lock); `tools/vkl_meta.py` gera `meta_generated.hpp` do AST (enums, structs `VKL_REFLECT`, docs, padrões) |
| Diagnóstico | `a99b128` | `vkl::exception` + `or_throw` + `diagnose()`; `tools/vkl_results.py` lê o `vk.xml` (50 códigos, 330 comandos); 37 pontos de falha com `detail::fail`; relatório colorido com links (`docs/diagnosis.png`) |
| make + VKL_TRY | `54a91fa` | `make.hpp`: `Create<Info>` (chamada `Unique` + nome em C conferido no `vk.xml` em compilação), `ObjectName` (linha de quem chamou no `detail::fail`), `VKL_TRY`; ~20 criações trocadas; `registry()` do `gpu_thread.cpp` → `thread_registry()` |
| ut | `acea0c8` | headless em 7 casos do boost-ext/ut (vcpkg `bext-ut`, senão FetchContent v2.3.1), `vkl_headless <caso>`, `ut::that % a == b` mostra os valores |
| Tracy | `bdeffed` | feature `profile`: `profile::Zone`/`GpuZone` sem macros (`std::source_location`), `GpuTimeline` por `GpuThread` e `FrameRing`, frame marks; `build.py --features` |
| KTX2 | `3d2bd43` | feature `ktx`: `TextureFactory::load(.ktx2)` com todos os mips, Basis → BC7/ASTC/RGBA8; mips no núcleo (`ImageDesc::mips`, `color_mips`) |
| FFmpeg | `caf5125` | feature `video`: `ffmpeg::Device` no device da vkl, `lock_queue` no `GpuQueue`; `GpuFactory::video()`, `DeviceSetup` + `FeatureChain` |

## Verificado

- Headless: 85 verificações em 7 casos do ut, 0 falhas; as 2 mensagens de validação são os erros provocados de propósito.
- Bibliotecas do vcpkg (2026-11-10), cada uma nas versões do vcpkg, instaladas num prefixo local e achadas pelo mesmo `find_package` (o vcpkg em si não roda nesta sandbox: o download de arquivos do GitHub é bloqueado):
  - `make()`: três erros não compilam (Info sem entrada, nome fora do `vk.xml`, `{}` sem argumento); falha registrada na linha de quem chamou.
  - Tracy 0.14.1: traces reais com `tracy-capture` + `tracy-csvexport`; bench 2 janelas x 60 quadros com 0 erros: `acquire`/`present`/`frame wait` 120 vezes cada, 118 zonas de GPU `frame`, 161 do worker.
  - libktx 4.4.2: RGBA8 com 7 mips e UASTC → BC7 lidos de volta da GPU iguais ao que a libktx produziu; ASTC recusado no lavapipe. Por remoção: copiar só o mip 0 reprova as duas checagens.
  - FFmpeg 9.0.2 (`--enable-vulkan`): o FFmpeg sobe um quadro no próprio pool de VkImages e a vkl lê os mesmos texels; 40 uploads com um `GpuThread` na mesma fila, 0 erros. Por remoção: sem o `lock_queue`, 2 de 3 execuções dão `UNASSIGNED-Threading-MultipleThreads-Write`.
- Bench: `--frames 60` no Weston headless com 1, 2 e 3 janelas, 0 erros e 0 avisos (inclui o worker da GPU de cada janela ligado e derrubado com jobs na fila).
- Builds (526a4e7): clang 20 Debug e Release, GCC 14, clang 20 + libc++ (caminho do Termux); bench 2 janelas com `tests/bench_headless.sh`, 0 erros, zero warnings com `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wold-style-cast -Wshadow`.
- Provas por remoção (tirar o mecanismo, ver o erro, restaurar):
  - lock do `GpuQueue` → `UNASSIGNED-Threading-MultipleThreads-Write`;
  - espera do ticket anterior → `SYNC-HAZARD-WRITE-AFTER-WRITE`;
  - `eAll` no fim do Present → `SYNC-HAZARD-PRESENT-AFTER-WRITE`.
- Windows por MinGW-w64 13 + wine 9 (`build.py --mingw --test`): 4/4 no ctest, sobre o lavapipe do host via winevulkan; headless com 2 `[SKIP]` (sem camada de validação no wine) e 0 falhas; nomes de thread no Windows conferidos por `GetThreadDescription` (`vkl-main`, nome longo sem corte). Zero warnings no MinGW.
- Relatório de erro: linha `thread` (nome do SO + id; ciano para as `vkl-`), links com caminhos do Windows, console do Windows por `os_console` (VT + `WriteConsoleW`). Achado no caminho: `thread_local` com destrutor derruba threads com o libstdc++ estático do MinGW; `t_recent` virou anel fixo (`RecentRing`), 8/8 execuções limpas no wine.
- Arquivos de crash (`crash.hpp`): `.txt` (relatório, log, memória, threads da GPU, structs pelo meta), `.vram.json`, `.core`/`.dmp`; o anterior é apagado. Core conferido no gdb (thread parada no `or_throw`); minidump de ~1 MB no wine, que leva 3–11 s por dump. Histórico do `APP_LOG` num `TextRing` global (64 linhas), sem destrutor.
- Fedora 42 (base do Nobara) num container: clang 20.1.8 e GCC 15.2 com ctest 4/4 (core por gcore, pilha no relatório), MinGW 14 compilando. Consertos: `libstdc++exp` pelo compilador (era erro de link), mensagens do loader fora da contagem de validação, `--doctor` reconhece o Nobara (`ID_LIKE` com fedora), toolchain do MinGW sem `-posix` e com o sysroot do Fedora.
- vkc (`libvkc.a`): `vkl::file` + `vkc::file<T>` (create/open/build/validate/disassemble/load), `build`/`build<T>`/`build<tool>`/`clean`/`rebuild` incrementais, `vkc::spirv` (SPIRV-Tools), `os::run_program` (posix_spawn / CreateProcessW). `vkl_example_vkc`: GLSL, HLSL (glslang) e SPIR-V à mão rodam no lavapipe (1000 valores dobrados), incremental, clean/rebuild e cada erro; clang, GCC, Release e MinGW+wine (SPIR-V + `cmd` pelo executor) verdes. Falta testar slangc, dxc e clspv numa máquina com eles.
- vkshd + vkpipe: reflexão (SPIRV-Reflect `vulkan-sdk-1.4.363.0`), `Layout` mesclado, shader objects (`VK_EXT_shader_object` ligado pela `GpuFactory`), pipelines compute/gráfico com dynamic rendering, bind por nome com pools por gravação, push constants, cache em disco, hot reload. `vkl_example_pipe` (24 checagens): compute e gráfico por pipeline e por shader object no lavapipe com pixels conferidos, reload *2→*3 e edição quebrada mantendo o código, cache; clang, GCC, Release e MinGW+wine (compute + shader objects + cache) verdes. Próximo: vertex buffers (hoje só vertex pulling), arrays de descriptors, reaproveitar pools entre quadros.
- `vkl_triangle`: o triângulo numa janela (SDL3 + Presenter + vkpipe + push constant), 8601 quadros no Weston headless com 0 erros de validação; shader de fragmento editado com o programa rodando e trocado no quadro seguinte (`docs/triangle.png`).
- vkg (`libvkg.a`): runtime GLES 3.2 com a forma do vkpipe, shaders do mesmo `.glsl` traduzidos no build pelo `vkc` (SPIRV-Cross, `// vkg ...` como reflexão). `vkl_example_gles` (17 checagens) no Mesa llvmpipe por EGL surfaceless: compute, push constant como UBO com offsets conferidos, triângulo em FBO com os mesmos pixels do teste Vulkan, readback por PBO + fence, EGLImage → `samplerExternalOES` (o caminho do MediaCodec), textura 2D. Compila com libstdc++ e libc++. Próximo: ligar num `QSGRenderNode` do player e medir no Adreno 610.

## Medições de build (Debug, 2 núcleos, 12 fontes da API)

| Configuração | Limpo | Um arquivo tocado |
|---|---|---|
| Sem PCH, sem unity | 83 s | 11 s |
| Só PCH | 41 s | 3 s |
| Só unity | 16 s | 16 s |
| PCH + unity, um arquivo | 32 s | 7 s |
| PCH + unity, lotes de 6 (`auto`) | 31 s | 5 s |

## Próximos passos

1. **Fila separada para o `GpuThread`** (família transfer ou compute, quando a GPU tiver): hoje ele divide a fila gráfica, e um job longo atrasa o quadro.
2. **`FrameRing` esperando um ticket na GPU** (`timeline()` + valor no submit do quadro): upload em outra thread sem `wait()` na CPU.
3. **Uploads de textura pelo `GpuThread`**, com staging solto no `done`.
4. **Integração no QtMediaPlayer desktop** (fase B): device do projeto entregue ao Qt (`QQuickGraphicsDevice::fromDeviceObjects`). O lado do FFmpeg já existe (`ffmpeg::Device`, `GpuFactory::video`): falta decodificar de verdade (h264/hevc/av1_vulkan) numa GPU com Vulkan Video, como a RTX 3060, e amostrar o NV12 com `samplerYcbcrConversion`.
5. Depth, storage e compute na tabela `vke::Use`.
6. `VK_EXT_memory_budget` para o orçamento real de VRAM.
7. Rodar `python build.py --setup-vcpkg` e `--features profile,ktx,video` numa máquina com acesso ao GitHub: aqui as quatro bibliotecas foram achadas pelo `find_package`/pkg-config num prefixo local, não pelo vcpkg.
8. Tracy: contenção dos `vkl::Mutex` (o lockable do Tracy quer uma localização estática por mutex) e zonas de GPU calibradas (`VK_EXT_calibrated_timestamps`).
9. `VK_KHR_internally_synchronized_queues` quando os drivers tiverem: o FFmpeg 10 (libavutil 62) tira o `lock_queue`.

## Limites conhecidos

- Adreno 610 (celular) expõe só Vulkan 1.1; a vkl pede 1.3. No Termux ela compila, mas o headless pode cair em "no suitable GPU".
- Android nunca usa Vulkan no player (vídeo do MediaCodec só por `ExternalOES` em GL).
