# vkl

Biblioteca C++23 sobre Vulkan-Hpp + VMA + volk, compilada em `libvkl.a`. Destino: o desktop do QtMediaPlayer (Vulkan). **Nunca Android em Vulkan** (o player usa GLES lá); no Termux a vkl só compila e roda o teste headless.

Antes de escrever código, carregue a skill `.claude/skills/vkl-vulkan-hpp`.

## Build

```sh
python build.py                 # Debug: libvkl.a + testes
python build.py --test          # + ctest (o bench só com WAYLAND_DISPLAY)
python build.py --type release  # sem validação, sem logs
python build.py --no-unity      # rebuild mais rápido ao editar um arquivo
python build.py --doctor        # o que falta e o comando para instalar
python build.py --configure     # só o configure e o compile_commands.json, sem compilar
python setup.py                 # o --configure, se falta o compile_commands.json (setupProjects.py chama todos)
python build.py --install ~/.local
python build.py --emit ast,ir,asm    # build/<b>/emit: AST (decls *vkl*), IR .ll, asm Intel, sem debug info
python build.py --tidy               # build/tidy/tidy.txt (.clang-tidy); sem PCH, sem unity
python build.py --gcc                # GCC em vez do clang (padrão: o clang mais novo >= 18)
python build.py --mingw --test       # .exe do Windows (MinGW-w64, cmake/mingw64.cmake); ctest roda no wine
python build.py --meta               # regenera include/vkl/meta_generated.hpp do AST (--meta-check: falha se velho)
python build.py --setup-vcpkg        # vcpkg em ~/.local/share/vcpkg
python build.py --reflect            # + o exemplo com reflect-cpp, do vcpkg, em build/<b>-vcpkg
```

- Pastas: `build/clang-<tipo>`, `build/gcc-<tipo>`, `build/mingw-<tipo>`, `build/<...>-vcpkg` no PC, `build/termux-<tipo>` no Termux; saída em `lib/` e `bin/`. **Os `.a` prontos ficam em `libs/<pasta de build>/`** (o usuário, 2026-12-22: "Faz ele deixar o resultado em uma pasta libs").
- O que quebrava o `build.py` até 2026-12-22 ("O vkl tem um build.py mas ta quebrado"): sem Wayland o SDL do bench parava o configure (agora o bench só liga com as bibliotecas dele; `--bench` força); os clangs 22 e 23 eram ignorados; trocar de clang na mesma pasta fazia o CMake apagar o cache e perder todas as `-D` (agora a pasta recomeça, `build-py-compiler.txt`); e ter um vcpkg ligava o reflect-cpp sozinho (agora só com `--reflect`).
- Compilador: clang ≥ 18 no PC (o mais novo), g++ ≥ 14 com `--gcc`; no Termux, o clang do `~/llvm-*` mais novo (o 23; sem ele, o do Termux) + libc++, para o Android 16 do celular (`--target=…-android36`, o usuário, 2026-12-22: "configura para o Android 36"; o padrão do clang de lá, a API 24, esconde o `pthread_getname_np`). Conferido em Ubuntu 24.04 e Fedora 42 (base do Nobara: clang 20, GCC 15, MinGW 14).
- `compile_commands.json` na raiz é um link para o último build (clangd).
- Dependências por FetchContent em commits fixos (`CMakeLists.txt`). Offline: checkouts em `deps/` (gitignored, usado automaticamente) ou `--deps <pasta>`. A **owl-stl** é uma delas desde 2026-12-22 (o usuário: "Usar a stl no vkl"): só o `owl::owl` (threads, travas, watchdog), sem Qt. Num projeto que já a tem (a própria stl, o OwlView), vale a dele: o `FetchContent` só roda sem o alvo `owl::owl`.
- O `build.py` passa todas as opções a cada configure: o cache nunca guarda valor velho (o `VKL_UNITY_BATCH` já ficou preso em 0 assim).

Opções CMake: `VKL_VKG` (libvkg.a, runtime GLES 3.2; ON quando há `GLES3/gl32.h`, inclusive no NDK), `VKL_GLESK` (libglesk.a; ON quando há o vkg, o EGL e a biblioteca do GLES), `VKL_VKC` (libvkc.a com vkc, vkshd e vkpipe + SPIRV-Tools e SPIRV-Reflect; OFF no Android), `VKL_BUILD_TESTS`, `VKL_BUILD_BENCH` (OFF no Android), `VKL_PCH`, `VKL_UNITY`, `VKL_UNITY_BATCH` (`auto` = uma unidade por núcleo).

## Layout

- `include/vkl/`: API pública. `vk_config.hpp` sempre primeiro (volk + Vulkan-Hpp sem exceções, dispatcher dinâmico).
- `src/`: implementação; `pch.hpp`; `vma_impl.cpp` e `stb_impl.cpp` têm as metades de implementação (fora do unity e do PCH).
- `tests/headless/`: 83 verificações sem janela (ctest `headless`).
- `tests/examples/`: um programa por recurso (`vkl_example_gpu_thread`, `vkl_example_vkc`, `vkl_example_pipe`, `vkl_example_gles`, `vkl_example_glesk`; `vkl_triangle`: SDL3 + Presenter + vkpipe, shaders em `tests/examples/triangle/` com hot reload, ctest `display`), também roda no ctest.
- `tests/bench/`: SDL3 + ImGui em Wayland, N janelas num processo (`--windows N`, padrão 2); a janela "three ways" (2026-12-22, o usuário: "manda print com os tres") desenha o mesmo GLSL pela vkl, pelo vkg e pela glesk e compara os pixels, e a "owl::async threads" mostra o registro da stl (`docs/bench-3-ways.png`); `vkl_bench --frames N` sai sozinho, código 2 se a validação reclamou.
- A biblioteca nunca vê SDL nem ImGui.

## Peças da API

- `GpuContext` (gpu_factory): instância, device, debug messenger, `DeletionQueue`.
- `Allocator`/`GpuBuffer`/`GpuImage` (VMA), `GpuTexture` (PNG por stb), `Swapchain`, `FrameRing`/`Frame` (`Frame::begin` → `present() &&`).
- Barreiras: `vke::Use` + `barrier(from, to)` constexpr; `ImageState::use(cmd, next)` rastreia o layout.
- `GpuQueue` (`ctx->queue()`): toda submissão/present/waitIdle passa pelo mutex dele; código de terceiros que usa o handle cru (ImGui) segura `queue().lock()`.
- `Cmd`: herda de `vk::CommandBuffer` (tudo do Vulkan-Hpp com ponto) + `use`, `fill`, `copy`, `upload`, `to_host`, `render` (RAII), `label`, `keep(ref)` (vive até a GPU terminar). `fill/copy/upload` terminam com barreira no destino.
- `CmdBuffer cmd;` sem argumentos (device global, cache de pool+buffer+fence no `GpuContext`); `std::move(cmd).submit()` → `Pending` (destrutor espera), `.run()` = submit + wait.
- `Presenter`: surface (adotada) + swapchain + pool + ring; `begin(tamanho)` resolve resize, out-of-date, 0x0 e troca de modo; `present(std::move(f))`.
- `unique_ref<T>`: dono único de um objeto `RefCounted` (só move; morre no fim do escopo; `std::move(u).share()` passa para `ref_ptr`; em debug avisa se alguém pegou `get_strong` por fora). `vram_unique_ptr<T>` = só para `GpuBuffer`/`GpuImage`/`GpuTexture` (marcados com `vram_tag`); `alloc->create_buffer_unique/create_image_unique`. `unique_thread_ptr` = `GpuThread::create_unique`: o registro observa (ponteiro cru), não é dono; stop + join no fim do escopo, como `std::jthread`. `cmd.keep(std::move(unique))` entrega o dono ao command buffer.
- **Threads e travas são as do `owl::async`** (owl-stl), escritas com o nome de lá, sem alias da vkl (o usuário, 2026-12-22: "Faz a atualização de sintaxe tbm no vk"): `owl::async::thread<std::jthread>`, `owl::async::mutex<std::jthread> mutex_{ "o que ela guarda" }` (o nome aparece no watchdog, em "waiting for …") e `owl::async::lock lock{ mutex_ }`. Membro protegido leva `OWL_GUARDED_BY(m)`; com clang, acesso sem a trava é erro de build (`-Werror=thread-safety`). Atributo de função com retorno à direita vai na frente: `OWL_REQUIRES(m) auto f() -> T`. Lambda chamada com a trava (predicado de condition variable): `[this]() OWL_REQUIRES(mutex_) { ... }`.
- **Uma escolha na compilação é um conceito com `requires`, uma sobrecarga por caso** (a regra da stl), não uma escada de `if constexpr`: `ReturnsNothing`/`ReturnsValue`/`ReturnsResult` no `glesk.hpp`, `TakesThread`/`TakesNothing` no `GpuThread::assign`. O `if constexpr (build::debug)` fica, e o de um caso só também.
- Meta: struct marcada `VKL_REFLECT` e enums de `vke` viram `meta::struct_info<T>` / `meta::enum_info<E>` (`name`, `doc`, `from_name`, `for_each_field`); docs `///<` e valores padrão vêm do AST. Mudou um header descrito: `python build.py --meta` e commit do gerado.
- Erros: `vkl::or_throw(expr)` transforma `std::expected<T, vk::Result>` em `vkl::exception` com o diagnóstico (`diagnose()`: nome e significado do `vk.xml`, se o comando lista o código, gravidade, ação), a linha de quem chamou e a de dentro da vkl (com o trecho do código colorido e link `vscode://`; `$VKL_EDITOR_URL` troca o editor), a thread (nome `...-owl` e id, lidos do SO no throw), as mensagens de validação da thread logo antes, os heaps (erros de memória) e a pilha (`std::stacktrace`, onde existe). Seção sem dado não aparece. Link do editor por `detail::editor_url`: `C:\x` vira `/C:/x`, espaço vira `%20`. Saída por `os_console` (`src/os_console.cpp`): no console do Windows liga o modo VT e escreve UTF-16 (`WriteConsoleW`). Ponto de falha novo na vkl: `return detail::fail(r, "vkComando");`.
- Arquivos de crash (`crash.hpp`): todo `vkl::exception` grava, na thread que falhou e antes de desempilhar, `vkl-crash-<UTC>-<pid>.txt` (relatório + últimas 64 linhas de `APP_LOG` de todas as threads + memória do processo e da GPU + `gpu_threads()` + structs pelo meta: tipo, valor e `///<` vindos do AST), `.vram.json` (`stats_json`) e `.core` (gcore, Linux) / `.dmp` (`MiniDumpWriteDump`, Windows); apaga o conjunto anterior. `$VKL_CRASH_DIR` (padrão `vkl-crash/` ao lado do executável; ligar em Release), `VKL_CRASH=0`, `VKL_CRASH_DUMP=0`. Código por SO em `src/os_process.cpp`. O core do lavapipe tem ~200 MB (memória residente do LLVM); o `.dmp` ~1 MB. `vk_results_generated.hpp` vem do `vk.xml` (`tools/vkl_results.py`, junto do `--meta`).
- **vkc** (`include/vkc/`, `libvkc.a`, `vkl::vkc`): arquivos de shader e compiladores. `vkl::file::type { spirv, glsl, hlsl, slang, opencl }`, `vkl::file::pwd` (resolvido na hora), `address().str()/url()`. `vkc::file<type::glsl>::create("blur", pwd)` escreve um inicial que compila (compute que dobra um buffer uint em set 0 binding 0; vertex/fragment por `CreateDesc::stage`); GLSL/HLSL levam o estágio no nome (`blur.comp.glsl`). `build()` / `build<type::slang>(pasta)` / `build<vkc::tool::dxc>(pasta)` / `build_file`: só o que mudou (mtime + carimbo `.spv.cmd` com o comando), saída em `spv/<nome completo>.spv`, validado pelo SPIRV-Tools. `clean` (só .spv com carimbo) e `rebuild`. `load<>()` = palavras, `load<vk::ShaderModule>()` = `vk::UniqueShaderModule` no `global::gpu`. `vkc::spirv::Validator/assemble/disassemble/read/write` (SPIRV-Tools `vulkan-sdk-1.4.363.0`, privado). Compiladores como processo (`os::run_program`, `os::find_program`; `$VKC_GLSLANG`...), HLSL cai no glslang sem dxc. Erro `vkc::Error` com `report()`: comando exato + saída do compilador. Testado: glslang (GLSL e HLSL) e SPIR-V à mão rodando no lavapipe; desde 2026-12-22 também o slangc e o dxc, os do SDK da LunarG 1.4.363.0 (o `vkl_example_vkc` os usa se estiverem no PATH); clspv sem teste.
- **vkshd** (`include/vkshd/`): `vkshd::shader<vkc::Stage::compute>::compile(fonte)` (vkc compila, guarda o fonte) ou `::load(spv)`; o estágio é do tipo e conferido no SPIR-V. Reflexão pelo SPIRV-Reflect (`bindings()` com nome da variável e do bloco, set, binding, tipo; `push_constants()`, `local_size()`). `Layout::create` junta os estágios (mesmo set/binding em dois estágios = um descriptor com os dois bits; tipo diferente = erro), sets vazios no meio incluídos. `Objects::compute/graphics` = `VK_EXT_shader_object` (a `GpuFactory` liga quando a GPU tem: `GpuContext::shader_objects()`), estado de raster no `DrawState`. `ShaderData` é imutável e segura o `GpuContext`.
- **vkpipe** (`include/vkpipe/`): `pipeline<kind::compute|graphics>::create(Desc)` com layout da reflexão; gráfico com dynamic rendering (`.colors` = formatos) e viewport/scissor dinâmicos. `vkpipe::use(cmd, pipe ou objects).bind("values", buffer).push(x).viewport(ext).dispatch/draw` → `Result<void>`: nome desconhecido lista os que existem, binding esquecido recusa. Descriptor sets num pool novo por gravação, mantido pelo `cmd.keep` (nunca reescreve set em voo); o `Program` (pipeline/shader objects + layout) também vai no keep. `Cache::open()` (`$VKL_PIPELINE_CACHE` ou ao lado do exe), salva no destrutor por arquivo temporário + rename. Hot reload: `vkpipe::reload_all()` (registro observador) refaz o que teve fonte alterado; erro de compilação mantém o código antigo rodando. `vkl_example_pipe`: compute e gráfico por pipeline e por shader object no lavapipe, pixels conferidos.
- **vkg** (`include/vkg/`, `libvkg.a`, `vkl::vkg`): a forma do vkpipe sobre OpenGL ES 3.2, para o player no Android (GLES pelo Qt, nunca Vulkan). Mesmo `.glsl`: `vkc::build(pasta, { .gles = true })` escreve `<nome>.gles` (SPIRV-Cross → GLSL ES 3.20, `vulkan-sdk-1.4.363.0`) com a reflexão em comentários `// vkg ...` antes do `#version`; o celular só lê texto (`shader<Stage>::load` ou `from_text` de um qrc). Binding GL = `set * 8 + binding` (estágios traduzidos separados concordam); push constant vira UBO std140 no binding 23, offsets conferidos contra o driver no link; Y invertido e z de clip corrigido (mesma imagem do Vulkan). Vídeo: `// vkg:external frame` no fonte → `samplerExternalOES` + extensão; `Texture::adopt_external(id)` (o dono é o SurfaceTexture). `vkg::init(getProcAddress)` (Qt: `QOpenGLContext::getProcAddress`; sem link com libGLES, sem Vulkan, sem Qt), `Buffer`, `Texture` (RGBA8 ou ASTC 4×4, com níveis de mipmap em `Desc::levels`, conferidos antes do GL; `vkg::supports(Format)` diz se a GPU amostra o formato), `Target` (FBO, restaura o FBO de antes), `Readback` (PBO + fence, `ready()` sem esperar), `pipeline<kind>`, `use(p).bind/push/into/viewport/dispatch/draw` → `Result<void>`; dispatch termina com `glMemoryBarrier(ALL)`. Tipos só move, sem contagem de referência (o GL adia a destruição sozinho). `vkl_example_gles`: EGL surfaceless (llvmpipe), compute, push, triângulo em FBO com os pixels do teste Vulkan, EGLImage → external texture.
- **glesk** (`include/glesk/`, `libglesk.a`, `vkl::glesk`; o usuário, 2026-12-22: "Da mesma forma que tem glk faça glesk"): para o GLES o que a vkl é para o Vulkan, por cima do vkg. `glesk::Context` = contexto GLES 3.2 próprio, sem janela (pbuffer 1x1; fora do Android, o display surfaceless do Mesa); `make_current()` devolve um `Current` que, no fim do escopo, repõe o contexto de antes (o do Qt). `glesk::GpuThread::create({ .name = "astc" })` = thread `astc-owl` dona do contexto: `submit(work, done)`, o valor que o `work` devolve chega ao `done` quando a fence sinaliza (ler o buffer ali não espera), em ordem, uma vez por job, tudo destruído no worker. O job recebe `Worker&`; `worker.hold(pipeline)` guarda um objeto para os próximos e o apaga com o contexto atual. Erro do vkg, exceção ou erro de GL sobrando falham só aquele job; `wait(ticket, prazo)` volta depois do `done`; `info()` conta jobs, falhas e hangs; o watchdog da stl vê o mesmo ("job 3", "job 3 on the GPU", "the done of job 3"). Mensagens do driver (KHR_debug) em `ContextDesc::on_message` (vazio: stderr). O header traz o GLES inteiro (`gl32.h`, `gl2ext.h`) e o alvo linka a biblioteca, então `glEnable` cru vale num job; o EGL não vem (os headers dele trazem as macros do X11). Só linka o vkg, a `owl::owl`, o EGL e o GLES: sem Vulkan e sem Qt. O display EGL é um por processo e nunca é terminado (o `eglTerminate` não conta usos e derrubaria os outros contextos). Teste: `vkl_example_glesk`.
- `finish_writes(cmd)`: toda submissão da vkl (frame, job, CmdBuffer, submit_now) termina com uma barreira de memória total.
- `RefSlot<T>`: dono global realocável e thread-safe (`get`, `exchange`, `take`); `global::worker` + `start_worker()` + `global::submit()` → `JobHandle`.
- Nomes de thread: os da stl, `<nome>-owl` (`os::thread_name`; 15 caracteres no Linux, o que encurta é o nome), para ficarem juntas no debugger; até 2026-12-22 eram `vkl-<nome>`. `GpuThread::create(ctx, "decoder")`, `create_unique(ctx, nome)`, `global::start_worker(nome)`. Quem dá o nome é o `owl::async::thread`; o `src/os_thread.cpp` só lê o nome e o id do sistema (`#if defined(_WIN32)`, `__APPLE__`, senão Linux). No Windows o nome não tem limite de 15.
- **O registro e o watchdog da stl veem as threads da GPU** (`owl::async::threads()`, `owl::async::Watchdog`), a do Vulkan e a do GLES: cada uma diz o que faz ("recording job 2", "job 2 on the GPU", "the done of job 2", "the loop's body"), com o `gpu_timeout` como limite do que está na GPU (`src/gpu_watch.hpp`). O campo `heartbeat` do `GpuThreadDesc` saiu: existia para um watchdog de fora, e uma thread parada agora dorme até o próximo job, sem acordar a cada `gpu_timeout / 2`.
- `GpuThread`: `ref_ptr`; `assign(lambda ou void(*)(), período)` troca o corpo da thread sem recriá-la (o antigo morre no worker); o último `ref_ptr` solto no próprio worker é destruído num `owl::async::Worker` ("gpu reaper", que nasce quando precisa e termina em seguida; `destroy` do `RefCounted`).
- `GpuThread`: worker com pool próprio, `submit(record, done) -> Ticket` (valor de timeline), jobs em ordem e cada um vê as escritas do anterior; `done` roda quando a GPU terminou (solte recursos ali). GPU travada é reportada (`Hung`), nunca reiniciada; device lost falha tudo. `gpu_threads()` para o painel.
- `blit_fit` (letterbox inteiro), `DeletionQueue::retire/defer` por fence de quadro.
- Nomes curtos em `vk_names.hpp` (`Stage::eFrag`, `Layout::eShaderRead`...), metaprogramação em `vk_meta.hpp` (`c()`, `result()`, `failed()`, `vke::Ext`).

## Testar

- Sem GPU: lavapipe + `VK_LAYER_KHRONOS_validation` (com sincronização). Qualquer mensagem de validação reprova.
- Bench sem monitor: `tests/bench_headless.sh build/clang-debug 60 2` (Weston próprio, conferido com `weston-simple-shm`, derrubado no fim). Processo deixado em segundo plano entre turnos é encerrado pelo ambiente: nunca reaproveitar um Weston de outro comando.
- Weston headless `--renderer=pixman` + `weston-screenshooter`. **Weston novo por sessão** e conferido antes com `weston-simple-shm` (precisa responder frame callbacks): um Weston que parou de redesenhar trava o present em FIFO para qualquer cliente (provado com `WAYLAND_DEBUG=client`: 0 `done`).
- Introspecção: `vkl_example_reflect` (reflect-cpp) imprime structs, threads e o heap da VMA em JSON; `Allocator::stats_json()` alimenta `deps/VulkanMemoryAllocator/tools/GpuMemDumpVis`.
- Adreno 610 expõe só Vulkan 1.1; a vkl pede 1.3, então no celular o headless pode falhar em "no suitable GPU" mesmo compilando.

## Armadilhas já pagas

- libc++ não tem `std::move_only_function`: `DeletionQueue::Action` usa a macro de feature-test.
- `vk::DeviceQueueCreateInfo{ {}, family, 1, &priority }`: sem o `1`, o float cai em `queueCount`.
- Swapchain sRGB: linearizar a paleta do ImGui, senão as cores saem lavadas.
- Present: o estágio de destino da barreira é coberto pelo semáforo (tabela usa `eAll`), senão `SYNC-HAZARD-PRESENT-AFTER-WRITE`.
- Duas threads no `vkQueueSubmit2` sem lock: `UNASSIGNED-Threading-MultipleThreads-Write` (provado tirando o lock do `GpuQueue`).
- Jobs seguidos na mesma fila não têm dependência de memória: o `GpuThread` espera o ticket anterior com `eAll` (sem isso, `SYNC-HAZARD-WRITE-AFTER-WRITE`).
- Várias janelas: cada uma com contexto ImGui próprio (backend e descriptor pool próprios); ação do `defer` que solta um set volta ao contexto dono; `ImGui_ImplVulkan_Shutdown` faz `vkDeviceWaitIdle` cru, então vai sob `queue().lock()`.
- `DeletionQueue` conta FrameRings: fechar uma janela não volta ao modo imediato enquanto outra tem quadros em voo.
- Memória solta depois de uma submissão e reaproveitada por outra (job do GpuThread → CmdBuffer no mesmo endereço): `SYNC-HAZARD-WRITE-AFTER-WRITE`; por isso `finish_writes` no fim de toda submissão.
- `unique_ref`/`RefSlot` sem concept no parâmetro: a classe se nomeia no próprio corpo (tipo incompleto) e o concept falharia (e ficaria em cache); o `static_assert` fica no `reset`.
- `APP_LOG` em função `noexcept`: `std::println` pode lançar; o macro passa por `log_quietly` (clang-tidy `bugprone-exception-escape`).
- `std::visit` lança `bad_variant_access`: no `DeletionQueue::destroy` (noexcept) vira `get_if` por alternativa.
- `Cmd` derivado de handle: o trait `isVulkanHandleType` não o reconhece; o concept `Handle` aceita `objectType` + `CType`, senão `c(cmd)` devolvia referência a temporário.
- Contadores do `GpuThread` sobem antes do submit (a GPU pode terminar antes do submit retornar).
- MinGW-w64 GCC 13 (Ubuntu 24.04): sem `<print>` (use `vkl::println` do `log.hpp`, nunca `std::println`); sem `SetThreadDescription` nos headers (buscada por `GetProcAddress`); `type_info::operator==` duplicado no link em C++23 (bug 110572: `--allow-multiple-definition` no toolchain).
- `thread_local` com destrutor + libstdc++ estático do MinGW (GCC 13): crash intermitente no fim da thread (o destrutor roda depois do emutls soltar o bloco; reproduzido com um `thread_local std::deque<std::string>` puro). Na vkl, todo `thread_local` é trivialmente destrutível (`RecentRing` no `debug.cpp`, com `static_assert`). Para achar: `winedbg` + `x86_64-w64-mingw32-addr2line -f -C -e x.exe <endereço>`. Crash no wine sai com código 5 (o ctest pega).
- gcore precisa de ptrace: sob Yama (ptrace_scope 1, padrão no Fedora e no Arch) o filho não pode anexar ao pai; `os_process.cpp` faz `prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY)` só durante o dump. Conferir o core: `gdb -batch -ex 'thread apply all bt 6' <exe> <core>` mostra a thread parada em `crash::write → make_exception → or_throw`.
- `MiniDumpWriteDump` no wine leva 3–11 s (até num programa vazio, qualquer tipo de dump): o teste do diagnóstico tem timeout 120 no cross-compile.
- `libstdc++exp` (para `std::stacktrace`) muda de pasta por distro (`x86_64-linux-gnu/14` no Ubuntu, `x86_64-redhat-linux/15` no Fedora/Nobara): o CMake pergunta ao compilador (`-print-file-name=libstdc++exp.a`); sem ela, `VKL_NO_STACKTRACE` e o relatório sai sem pilha (antes: erro de link no Fedora).
- Mensagens `General` do debug messenger são do loader e dos drivers, não da validação: não contam como erro. No Fedora/Nobara o `mesa-vulkan-drivers` instala ICDs (PowerVR...) que reportam ERROR sem o hardware; contadas, reprovavam todo teste de "zero erros".
- `spvtools::ValidatorOptions` guarda ponteiro cru com cópia rasa: copiar dá double free (gdb). O `Validator::Impl` é construído no lugar e não copia.
- Shader objects gráficos: `vkCmdSetColorBlendEquationEXT` mesmo com blend desligado (VUID-vkCmdDraw-rasterizerDiscardEnable-09418).
- `ShaderData` sem `ref_ptr<GpuContext>`: um shader guardado depois do `global::shutdown` destruía o módulo num device morto (segfault na camada de validação, gdb).
- Hot reload compara a data do `.spv` com a de quando foi carregado, não "meu build compilou": dois pipelines do mesmo fonte deixariam o segundo no código velho.
- O cache do lavapipe guarda só o cabeçalho (32 bytes); o ganho de verdade é em driver de GPU real.
- Dentro de `vkg::Readback`, `ready()` é o método (a fence), não `vkg::ready()`: o destrutor checava a fence em vez de "GL carregado". Qualificar sempre `vkg::ready()` dentro das classes.
- `vkg::init` escrevia a tabela de funções por cima da que outra thread usava (TSan, com dois `glesk::GpuThread` e o `init` do Qt ao mesmo tempo): hoje cada tabela publicada nunca mais é escrita.
- O llvmpipe roda compute dentro do próprio `glDispatchCompute`; só a rasterização é assíncrona. Teste de GPU lenta no GLES é com um draw.
- Tipos do vkg não têm construtor padrão (um Buffer vazio não significa nada): `Result<X>{}` não compila; nos testes, `skipped<X>()`.
- vkc checa o estágio no nome antes de procurar o compilador: sem glslang (wine), "tool missing" escondia o nome errado.
- Wine só liga o Vulkan pelo driver de vídeo dele: sem display, `vkEnumerateInstanceVersion` dá 1.0 ("loader older than requested"). O `build.py` põe o ctest no `xvfb-run`. Não há camada de validação do Windows no wine: as checagens de erro proposital viram `[SKIP]` só com `VKL_ALLOW_NO_VALIDATION` (o CMake põe só no cross-compile; no Linux, camada faltando reprova).
- Unity build: nada de função livre com o mesmo nome em dois `.cpp` (`failed()` foi para `vk_meta.hpp`).
- Destruição: `deletion().flush_all()` antes do `ImGui_ImplVulkan_Shutdown`; `Allocator` faz `flush_all` antes de `vmaDestroyAllocator`.

## Progresso

`docs/PROGRESSO.md`: o que já foi feito, medições e próximos passos. Atualize ao fechar cada etapa.

## Estilo

C++23, RAII sempre, sem `new`, sem `reinterpret_cast`, `std::expected` para erros, structs `Desc` com designated initializers, comentários em inglês dizendo o porquê. Commits em português.
