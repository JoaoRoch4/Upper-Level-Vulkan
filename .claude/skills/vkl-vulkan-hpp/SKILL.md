---
name: "vkl-vulkan-hpp"
description: "Use ao escrever, revisar ou estender código C++23 com Vulkan-Hpp na biblioteca vkl do João (VMA, volk, SDL3/ImGui ou desktop do QtMediaPlayer): RAII, nomes curtos, templates no lugar de macros, barreiras e testes de validação."
---

# vkl: Vulkan-Hpp do jeito do João

Biblioteca própria sobre **Vulkan-Hpp + VMA + volk**, C++23, testada primeiro num app SDL3 + Dear ImGui (a bancada `vkl_test`). Este guia é o padrão para qualquer código novo nela.

Princípio: **cada bug que aconteceu vira uma garantia da API**, não uma regra para lembrar. Antes de escrever uma regra num comentário, pergunte se um tipo, uma tabela `constexpr` ou a ordem das chamadas pode impô-la.

## Arquitetura (quem segura quem)

```
GpuFactory ──build()──► GpuContext (instance, messenger, device, DeletionQueue)
                             ▲ ref_ptr
             Allocator (VMA) ┤◄── GpuBuffer / GpuImage(ImageState) ◄── GpuTexture
             CommandPool ────┤◄── FrameRing (FrameSlots, relógio de frames)
             Swapchain ──────┘    (uma ImageState por imagem)
Frame::begin(ring, swap) ──► Frame ──present() &&
vkl::global::gpu / alloc: init() no começo, shutdown() antes do main retornar
```

- **`ref_ptr<T>` + `RefCounted<T>`** (estilo `winrt::com_ptr`): contador intrusivo atômico; `make_ref<T>(...)`, `get_strong()`, `attach/detach/copy_from/put`. Cada objeto segura o dono do qual depende, então a ordem de destruição sai sozinha.
- **Passkey:** construtor público que exige `T::Key`, e `Key` só a factory cria (`friend`). Montar um objeto à mão é erro de compilação.
- **Erros:** `std::expected<T, vk::Result>` ou um `enum class XxxError` com `to_string` constexpr. Sem exceções (`VULKAN_HPP_NO_EXCEPTIONS`).
- **Argumentos:** structs `XxxDesc` com designated initializers (`.size =`, `.usage =`, `.memory =`, `.name =`) e enums de intenção (`vke::Memory::Upload`) traduzidos para flags num único `constexpr` com `static_assert`.
- **Membros:** a ordem de declaração é a de destruição ao contrário. Comente o porquê da posição ("after device_: destroyed before it").

## Nomes: duas camadas, só em tempo de compilação

Nome longo qualificado fica ruim de ler no celular. Em `vk_names.hpp`:

1. **Alias de tipo** para enums usados como tipo: `using Severity = vk::DebugUtilsMessageSeverityFlagBitsEXT;`.
2. **Valores curtos** para enums usados só como valor: uma struct cujos `static constexpr` SÃO os valores reais.

```cpp
struct Stage
{
    using type = vk::PipelineStageFlagBits2;
    static constexpr type eFrag     = type::eFragmentShader;
    static constexpr type eColorOut = type::eColorAttachmentOutput;
};
static_assert(Stage::eFrag == vk::PipelineStageFlagBits2::eFragmentShader);
```

- Valor sem nome curto: `Layout::type::eDepthAttachmentOptimal`, ou acrescente uma linha na struct.
- Não use `using enum` para Stage/Access juntos: `eNone` existe nos dois e fica ambíguo.
- Nos `namespace {}` anônimos dos `.cpp` (escopo global), traga o alias: `using vkl::Stage;`. Alias que só um arquivo usa fica local.

## Macros: substituir por templates, concepts e enums

Em `vk_meta.hpp`:

| Macro | Substituto |
|---|---|
| `static_cast<VkX>(handle)` | `c(handle)` (concept `Handle`, usa `H::CType`) |
| `&static_cast<const VkXInfo&>(info)` | `&c(info)` (concept `NativeStruct`, usa `S::NativeType`) |
| `VK_IMAGE_LAYOUT_...` para API em C | `c<VkImageLayout>(Layout::eShaderRead)` |
| `VK_SUCCESS` / `VkResult` | `result(vmaX(...)) != vk::Result::eSuccess` |
| `VK_*_EXTENSION_NAME` | `vke::Ext` + `name(Ext)` + `ext_names<Ext::A, Ext::B>` (array em compile time) |
| `VK_API_VERSION_*` | `vk::ApiVersion13`, `vk::apiVersionMinor`, `version(api)` com `std::formatter` |
| `VULKAN_HPP_DEFAULT_DISPATCHER` | `dispatcher()` |
| `VK_NULL_HANDLE` | `VkBuffer raw{};` |
| `VK_STRUCTURE_TYPE_*` | a struct do Vulkan-Hpp (preenche `sType`) + `c()` |
| checar `*_SRGB` à mão | `is_srgb(format)` (trait `constexpr` `vk::componentNumericFormat`) |

**Ficam macro, por motivo:** a config do header em `vk_config.hpp` (precisa vir antes do include), `VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE` (define a variável, um `.cpp`), `VKAPI_ATTR`/`VKAPI_CALL` (ABI do callback), `APP_LOG` (em Release os argumentos não podem nem ser avaliados), `VKL_TRY` (escreve um `return` no corpo de quem chama, o que nenhuma função faz), `VMA_IMPLEMENTATION`/`STB_IMAGE_IMPLEMENTATION`.

Atenção: algumas constantes do Vulkan-Hpp são `[[deprecated]]` (ex: `EXTValidationFeaturesExtensionName`). Se o uso for proposital, escreva o literal com um comentário explicando; não silencie o aviso no projeto.

## Criar handles: make() + VKL_TRY

```cpp
VKL_TRY(auto pool, make(device, vk::CommandPoolCreateInfo{ flags, family }, "{} pool", label));
VKL_TRY(auto fence, make(device, vk::FenceCreateInfo{ vk::FenceCreateFlagBits::eSignaled }, "frame {} done", i));
```

- `make.hpp`: `Create<Info>` é a tabela (chamada `Unique` + nome em C); o tipo do CreateInfo escolhe a linha e o handle (`made_t<Info>`). Nenhuma string `"vkCreateX"` digitada no ponto de uso.
- O nome em C é conferido contra `registry::commands` (`vk.xml`) num `static_assert`: digitado errado não compila.
- `ObjectName<Args...>` = `std::format_string` + `source_location` capturado na linha do literal (argumento padrão não pode vir depois do pack). O `detail::fail` recebe essa linha: o relatório aponta quem chamou, não o `make.hpp`.
- `std::type_identity_t<ObjectName<Args...>>`: os `Args` vêm dos argumentos, não do literal.
- `VKL_TRY(decl, expr)` só em função cujo erro é `vk::Result`. Erro próprio (vkc, vkshd, `TextureError`): `auto x = make(...); if (!x) return ...;` e `vkl::command_of<Info>` na mensagem.
- CreateInfo novo: uma entrada em `Create<>`. Fora do `make()`: vetores (`allocateCommandBuffers`, `createShadersEXT`) e pipelines (cache + lote).
- Teste do caminho de erro sem estragar o device: uma `Create<FailingInfo>` que devolve `ResultValue{ eErrorOutOfDeviceMemory, {} }` (headless).

## Profiling: Tracy sem macros (`profile.hpp`)

- `const profile::Zone zone{ "nome" };` (CPU) e `const profile::GpuZone gpu{ timeline, cmd, "nome" };` (GPU). A localização vem de `std::source_location` padrão e vai para as zonas "transient" do Tracy: nada de `ZoneScoped`.
- Sem `VKL_PROFILE` os tipos são vazios e as funções não fazem nada; `build::profile` para `if constexpr`. Include do Tracy só atrás de `#if defined(VKL_PROFILE)` (config, não macro nova).
- `GpuTimeline` por gravador (GpuThread no worker, FrameRing): `collect(cmd)` logo após o `begin`; zona fechada antes do `end`. Zona que atravessa funções (o frame): `open_gpu_zone` → `unique_ptr`, `reset()` antes do `end`.
- Conferir de verdade: `tracy-capture` + programa com `TRACY_NO_EXIT=1` + `tracy-csvexport` (`-g` para GPU). Bench 2 janelas: `acquire`/`present`/`frame wait` 120 em 60 quadros.

## Dividir o device com outra biblioteca (FFmpeg)

- O que o device tem fica num `DeviceSetup` decidido uma vez; o `FeatureChain` dele cria o device e depois o descreve (`GpuContext::features()`): as duas coisas não podem discordar.
- Biblioteca que submete na fila crua pega o mutex do `GpuQueue`: `lock()` (RAII) ou, em callback C de duas chamadas, `acquire()`/`release()`.
- Imagem que outra biblioteca escreveu: esperar o semáforo dela, barreira crua do layout dela (`transition` com `eAll`/`eMemoryWrite`), devolver o layout novo a ela.

## Barreiras: derivadas de uma tabela, nunca escritas à mão

`barrier.hpp` tem `vke::Use` (Undefined, Acquired, CopySrc, CopyDst, BlitSrc, BlitDst, ClearDst, ShaderRead, ColorTarget, Present), `info(Use)` com layout + stage + access de cada uso, e `barrier(from, to)` constexpr que devolve `std::optional<Transition>`:

- troca de layout: sempre barreira (a transição escreve na imagem);
- uso anterior escreveu: sempre (read-after-write, write-after-write, mesmo layout ou não);
- próximo uso escreve depois de uma leitura: só ordem de execução;
- leitura depois de leitura no mesmo layout: nada;
- `src_access` mantém só os bits de escrita (`write_accesses`).

**Mips dividem um estado:** `ImageDesc::mips` e `ImageState::mips()`; a barreira e a view cobrem todos (`color_mips(n)`), a cópia é por nível (`color_level(i)`). Textura sobe inteira e é amostrada inteira; estado por mip só faria sentido gerando mips na GPU.

**Imagens guardam o próprio estado:** `ImageState` (handle, extent, format, uso atual). `GpuImage`, `GpuTexture::state()` e `Swapchain::state(i)` expõem a sua. Para mudar de uso: `state.use(cmd, vke::Use::X)`; a barreira sai da tabela, e `use()` devolve se gravou alguma.

- Uso novo (ex: depth, storage): uma linha em `info()` + `static_assert` dos pares que importam. O `static_assert` compara com uma `Transition` já validada pela sync validation.
- `Acquired` começa em `Stage::eColorOut` (o FrameRing espera o semáforo do acquire ali). `Present` termina em `Stage::eAll` (o semáforo do present é sinalizado em eAll): com `eNone` a transição fica fora do sinal e dá `SYNC-HAZARD-PRESENT-AFTER-WRITE`.
- Textura descansa em `ShaderRead` entre frames (o ImGui amostra assumindo isso). Quem pega emprestada devolve: `blit_fit` restaura o uso anterior da fonte.
- O estado vale "como gravado": correto enquanto os command buffers que tocam a imagem são submetidos na ordem em que foram gravados, numa fila.
- `transition(cmd, image, Transition)` cru existe só para testes que gravam uma barreira errada de propósito.

## Frame: a ordem está no tipo

```cpp
auto next = vkl::Frame::begin(ring, *swap);   // wait -> acquire -> reset fence + begin
if (!next) { resize = true; continue; }      // fence não foi resetada: o próximo begin não trava
vkl::Frame& f = *next;
// ... gravar em f.cmd(); f.target().use(f.cmd(), vke::Use::ColorTarget); render em f.view() ...
if (std::move(f).present() != vke::SwapStatus::Ok) resize = true;   // Present + submit + present
```

- `present() &&`: o `std::move` na chamada mostra que o frame acabou. Frame destruído sem present gera log.
- `acquire()` reseta o estado da imagem para `Acquired`.
- Offscreen (sem swapchain): `ring.wait()` / `ring.begin()` / `ring.submit()`.

## Tempo de vida na GPU: DeletionQueue

- Nenhum destrutor chama `vkDestroy*`/`vmaDestroy*` direto: chama `ctx->deletion().retire(obj)`.
- Sem FrameRing, destrói na hora (todo submit é síncrono). Com FrameRing, marca com o frame em gravação e libera quando a fence desse frame sinaliza.
- `Retired` é um `std::variant` com visitor `overloaded`. Handle novo do Vulkan-Hpp: só acrescentar ao variant (o lambda genérico `[this]<Handle H>` já destrói). Tipo novo da VMA: struct `RetiredX` + handler; esquecer o handler não compila.
- **`defer(ação)`** para o que a fila não conhece (descriptor set do ImGui, referência a uma textura): mesmo relógio de frames, ação **executada fora do lock**. Uma ação que solta um objeto da GPU chama `retire()` no mesmo mutex; dentro do lock seria deadlock (o teste headless prova).
- Padrão para soltar algo que a tela ainda pode estar usando: `defer([set, texture = std::move(t)]() mutable { RemoveTexture(set); texture = nullptr; })`.
- `Allocator::~Allocator` chama `flush_all()` antes de `vmaDestroyAllocator`. Antes de desligar uma biblioteca cujas funções estão em ações pendentes (ex: `ImGui_ImplVulkan_Shutdown`), chame `ctx->deletion().flush_all()`.

## Threads e fila

- **`GpuQueue`** (`ctx->queue()`): `submit`, `present`, `wait_idle` com mutex. `ctx->wait_idle()` também pega o lock (`vkDeviceWaitIdle` exige todas as filas sincronizadas). Nenhum `.cpp` chama `vk::Queue::submit2` direto. Código de terceiros com o handle cru (`ImGui_ImplVulkan_RenderDrawData` faz upload com `vkQueueSubmit`): `const auto lock = ctx->queue().lock();` em volta.
- **`GpuThread`** = `ManagedThread` do projeto, mas para a GPU: um `jthread` com `CommandPool` próprio (pool é de uma thread só, então não precisa de lock), N command buffers em voo e um timeline semaphore.
  - `submit(record, done) -> Ticket`: o ticket é o valor da timeline, dado sob o mesmo lock da fila de jobs (valores de signal sempre crescentes, exigência do spec).
  - Cada submit espera o ticket anterior com `Stage::eAll`: jobs em ordem e com dependência de memória, como instruções de uma thread.
  - Job que falha (record lança, submit falha) ainda sinaliza o ticket com um submit vazio: quem espera acorda e os próximos seguem em ordem.
  - Recurso usado por um job: o lambda de record pega o handle cru, o `done` segura o `ref_ptr` (vive até a GPU terminar).
  - O loop acorda pelo menos a cada `gpu_timeout / 2` (contrato do watchdog); `heartbeat` no Desc liga um watchdog de fora sem a vkl depender dele.
  - GPU lenta vira `Hung` e conta em `hangs`, mas **não reinicia**: o trabalho está na fila do hardware, e hang de verdade vira `DEVICE_LOST` do device inteiro, que falha todos os jobs.
  - `gpu_threads()` devolve o snapshot de todas as vivas (painel do bench).
- `condition_variable_any::wait_for(lock, stop_token, ...)`: o `request_stop()` do `jthread` acorda a espera sozinho.
- Contador lido por outra thread é `std::atomic`; estado só do worker (slots, `lost_`) nunca é lido de fora.

## Gravação: Cmd, CmdBuffer, Presenter

- Toda gravação recebe `vkl::Cmd`: herda de `vk::CommandBuffer` (chamadas do Vulkan-Hpp com ponto, conversão implícita), mais `use`, `blit_fit`, `fill`, `copy`, `upload(range, buf)`, `to_host()`, `render(target)` (RAII de `endRendering`), `label(nome)` (região de debug), `keep(ref)`.
- `keep(ref)` substitui o par record/done: o `ref_ptr` vai para a `KeepList` do slot (frame, GpuThread, CmdBuffer) e é solto quando a fence/ticket confirma. Lambda de record: `[buf](vkl::Cmd cmd) mutable { cmd.fill(*buf); cmd.keep(std::move(buf)); }`.
- `fill/copy/upload` terminam com barreira de buffer (transfer write → tudo): o sync validation pegou upload + copy do mesmo buffer sem barreira.
- `vkl::CmdBuffer cmd;` sem argumentos: device global, slot do `CmdCache` do `GpuContext` (pool transient + buffer + fence reciclados). `std::move(cmd).submit()` → `Pending` (espera no destrutor, como `std::future` do `std::async`); `.run()` espera na hora.
- `Presenter::create(ctx, { .surface, .extent })` adota a surface; `begin(tamanho_da_janela)` devolve `optional<Frame>` (nada se minimizado ou reconstruindo); compara com o tamanho pedido, não com o da swapchain (o driver pode limitar). `present(std::move(f))` marca stale se suboptimal/out-of-date.
- `concept Handle` aceita derivados (`objectType` + `CType`): `c(cmd)` devolve `VkCommandBuffer` (sem isso caía na sobrecarga de struct e devolvia referência a temporário).

## Donos únicos

- `unique_ref<T>`: segura a única referência de um `RefCounted`; só move (sem atômico); `reset()` solta (o objeto morre: buffer retira a memória, thread faz stop + join); `std::move(u).share()` vira `ref_ptr`; `adopt(ref_ptr&&)` só para objeto recém-criado. Em debug, `reset` avisa se `ref_count() != 1`.
- `vram_unique_ptr<T>` exige `VramObject` (`using vram_tag = void;` em GpuBuffer, GpuImage, GpuTexture). `create_buffer_unique` / `create_image_unique`; textura: `vram_unique_ptr<GpuTexture>::adopt(std::move(*tex))`.
- `unique_thread_ptr` (`GpuThread::create_unique`): o registro `gpu_threads()` observa por ponteiro cru e o `heartbeat` alimenta um watchdog de fora; nenhum dos dois é dono. Soltar o dono dentro do próprio corpo da thread funciona (hook `destroy`).
- `cmd.keep(std::move(unique))`: o command buffer vira o dono até a GPU terminar.
- Teste de vazamento com o próprio rastreador da VMA: `alloc.allocation_count()` antes/depois do escopo.

## Dono global e corpo da thread

- `RefSlot<T>`: `get()` (cópia forte sob mutex), `exchange(novo)` (devolve o dono antigo), `take()`; o antigo é solto fora do lock. `global::worker` é um `RefSlot<GpuThread>`; `global::submit(record)` devolve `JobHandle { thread, ticket }` (segura a thread, então `wait` vale mesmo se o worker foi trocado).
- `GpuThread::assign(lambda ou função, período)`: troca o bloco de código que a thread roda a cada passada; a troca acontece entre duas passadas e o corpo antigo (com as capturas) morre no worker. Aceita `void(GpuThread&)` e `void()`, inclusive `void(*)()`. Não capture o próprio `ref_ptr` no corpo (ciclo).
- Último `ref_ptr` solto no próprio worker (num `done` ou no corpo): `RefCounted` chama `T::destroy(p)` se existir; o do `GpuThread` entrega a destruição a uma thread que faz o join (sem isso: `std::system_error: Resource deadlock avoided`, provado).

## Shaders e pipelines (vkc, vkshd, vkpipe)

- Fonte de shader é arquivo do vkc (`blur.comp.glsl`: o estágio vai no nome); `vkshd::shader<Stage>::compile` lembra o fonte para o hot reload.
- Nenhum layout à mão: `vkshd::Layout` sai da reflexão. Recurso novo no shader = só o `bind("nome", ...)` novo.
- Gravar sempre por `vkpipe::use(cmd, prog)...dispatch/draw` e checar o `Result`: ele aloca os sets, segura pool e programa no `keep` e recusa binding esquecido.
- Shader object e pipeline têm a mesma interface de gravação; o estado de raster do shader object vem do `DrawState` e é todo setado no bind.
- Objeto que segura `vk::ShaderModule`/pipeline segura também o `GpuContext` (senão morre depois do device).

## GLES (vkg)

- Android desenha com GLES pelo Qt: o código de shader é o mesmo `.glsl`; `vkc::build(..., { .gles = true })` gera o `.gles` e o `vkg` o carrega. Nunca Vulkan no Android.
- `vkg` não vê Vulkan nem Qt: as funções vêm do `getProcAddress` do contexto (`vkg::init`). Dentro do Qt, roda num `QSGRenderNode` e o `changedStates()` devolve tudo que o vkg mexe (fim do `vkg.hpp`).
- Quadro de vídeo: `sampler2D` no fonte + `// vkg:external nome`; no Android vira `samplerExternalOES`. Textura externa é adotada (`adopt_external`), nunca apagada pelo vkg.
- Readback no GLES é sempre `vkg::Readback` (PBO + fence, ler no quadro seguinte); `Buffer::read()` trava e é só para teste.

## Ferramentas

- `build.py`: clang mais novo por padrão (`--gcc` para GCC), `compile_commands.json` linkado na raiz, `--emit ast,ir,asm` (refaz o comando exato de cada .cpp, sem unity, `-g0`), `--tidy` (configure próprio sem PCH: .pch de um clang não abre em outro clang-tidy), `--setup-vcpkg` + `vcpkg.json` (reflect-cpp, só para o exemplo).
- `APP_LOG` passa por `log_quietly` (noexcept); `noexcept` + `std::visit` = `bugprone-exception-escape` → `get_if` por alternativa.
- Travou? Evidência antes de hipótese: lldb (`frame variable`, o `expr` do lldb 18 quebra em binário do GCC), `WAYLAND_DEBUG=client` para o protocolo, comparação com um cliente mínimo (`weston-simple-shm`). Weston que parou de mandar frame callbacks trava o present em FIFO de qualquer cliente: Weston novo por sessão.

## Várias janelas

- Uma `BenchWindow` por janela: SDL window, surface, swapchain, pool + FrameRing, `ImGuiContext` e a `TestScreen`. Compartilhados: `GpuContext` (device, fila com lock, deletion queue) e o allocator.
- ImGui tem um contexto atual global: toda chamada (inclusive dos backends) vai dentro de um `ContextScope` da janela. Todo evento vai para todos os contextos; o backend SDL3 descarta os de outra janela pelo ID.
- Ação do `defer` que solta um descriptor set do ImGui captura o contexto dono e o torna atual antes de `RemoveTexture` (cada contexto tem backend e pool próprios).
- `DeletionQueue` conta os FrameRings: o relógio é um só (uma fence cobre tudo que foi submetido antes na fila), e só o último `detach_ring` volta ao modo imediato. Janelas gravam um quadro por vez, na mesma thread.
- Fechar uma janela: `flush_all()` primeiro (ações ainda podem usar o backend dela), depois a tela, depois `ImGui_ImplVulkan_Shutdown` sob `queue().lock()` (ele chama `vkDeviceWaitIdle` cru).
- `take_all_locked` também faz `waitIdle`: a `DeletionQueue` recebe o `GpuQueue&` e pega o lock dele.

## Cor

- Swapchain sRGB (`B8G8R8A8Srgb`). O ImGui escreve cores pensando em UNORM: com swapchain sRGB, decodifique a paleta uma vez (`linearize(ImGui::GetStyle())` quando `is_srgb(swap->format())`), senão tudo sai lavado.
- Blit entre sRGB e UNORM converte a codificação (fonte sRGB em alvo UNORM sai escura); `blit_fit` avisa uma vez em debug.
- No Qt (QtMediaPlayer) a regra do projeto é UNORM para o que o scene graph amostra.

## Debug e Release

- `build::debug` (`constexpr bool`, vem de `APP_LOGGING` no CMake: Debug e RelWithDebInfo). Use `if constexpr (build::debug)` em vez de `#ifdef`: o ramo é checado nas duas builds e some do binário em Release.
- Fora de template, o ramo descartado ainda compila: variável usada só pelo `APP_LOG` precisa de `[[maybe_unused]]`.
- Todo objeto Vulkan novo ganha nome: `debug::name(device, handle, "frame {} cmd", i)` (`std::format_string` checada na compilação; usa `H::objectType`). Buffers e imagens pelo campo `.name` do Desc.
- A GpuFactory liga validação, `VK_EXT_debug_utils` (messenger no `pNext` e um messenger longo no `GpuContext`, que vive mais que o device) e sync validation (`layer_settings`, ou `validation_features` em layer antiga).

## Compile time sempre que der

- Toda função de tradução `constexpr` (enum → flag, versão → enum, uso → barreira, cálculo de retângulo) ganha 2 ou 3 `static_assert` logo abaixo: o caso normal e um de borda.
- Struct só de retorno (sem setters, ex: `SurfaceCapabilitiesKHR`): monte o valor de teste com lambda `constexpr` chamada na hora.
- Struct com `operator== = default` pode ser comparada num `static_assert` (ex: `Transition`, `Rect`).
- Contas com inteiros quando dá (ex: `fit` compara `sw*dh` com `sh*dw` em `uint64_t`).
- Flags em lista: fold expression (`(Flags{0} | ... | static_cast<Flags>(bits))`).
- Dados de teste podem ser gerados por `consteval` (textura xadrez embutida no binário).

## Verificar antes de entregar

1. Build Debug **e** Release com `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wold-style-cast -Wshadow` (deps como `SYSTEM`). Zero warnings no código do vkl.
2. `tests/headless/headless.cpp` (sem janela; casos do boost-ext/ut, `vkl_headless <caso>` roda um só; valores com `ut::that % a == b`) no lavapipe (`mesa-vulkan-drivers` + `vulkan-validationlayers`) ou na GPU real, com `timeout` (um deadlock aparece como travamento). Cada recurso novo ganha um caso.
3. **A bancada de verdade:** `vkl_test --frames N` roda o autopilot (exercita tudo, inclusive soltar textura em uso) e sai com código 2 se a validação reclamar. Sem monitor: Weston headless com `--renderer=pixman` (o padrão é noop e não guarda pixels), `--debug` para o `weston-screenshooter`, `SDL_VIDEO_DRIVER=wayland`. Só a janela pega erros de swapchain/present: o headless não tem swapchain.
4. Teste de ferramenta de debug provoca o erro de propósito e confere o contador de `debug::stats()`; o caminho limpo precisa dar zero erros com sync validation ligada.
5. Para provar que uma barreira ou mecanismo é necessário: desligue temporariamente, rode, mostre o erro (ou o travamento) e restaure.
6. Dependências fixadas por commit no FetchContent.

## Armadilhas já encontradas

- `vk::DeviceQueueCreateInfo{ {}, family, priority }` com um `float` solto: o 1.0F cai em `queueCount`. Use `{ {}, family, 1, &priority }`.
- `extent = { a, b }` num membro `vk::Extent2D` é ambíguo (aceita também `VkExtent2D`): escreva `vk::Extent2D{ a, b }`.
- Barreira para `Present` com `dst_stage = eNone`: `SYNC-HAZARD-PRESENT-AFTER-WRITE` a cada frame (resolvido na tabela).
- Com volk, `vkGetInstanceProcAddr` é variável: `&vkGetInstanceProcAddr` pega o endereço errado; para VMA use `vmaImportVulkanFunctionsFromVolk`.
- Destrutor declarado apaga o move implícito: declare `= default` nos moves (regra dos 5). Membro referência: move ctor sim, move assign `= delete`.
- `return std::move(x);` para variável de structured binding (não é movida implicitamente).
- `major`/`minor` podem ser macros da glibc: não use como nome de campo.
- Canto inicial de uma região de blit tem `z = 0`; o final, `z = 1`.
- `std::from_chars` pede ponteiros: `std::to_address(view.end())`, não `data() + size()`.
- ImGui 1.93: `IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE` e `ImGui_ImplVulkan_AddTexture(view, layout)` sem sampler.
- `queue.submit2` não é thread-safe: tirar o lock do `GpuQueue` dá `UNASSIGNED-Threading-MultipleThreads-Write` no headless.
- Dois submits seguidos na mesma fila começam em ordem, mas sem dependência de memória: dois jobs escrevendo o mesmo buffer dão `SYNC-HAZARD-WRITE-AFTER-WRITE`.
- Constante `constexpr` com o mesmo nome em dois `.cpp` (`one_time`) colide no unity build: vai para `vk_names.hpp`.
- Timeline semaphore precisa de `Vulkan12Features::timelineSemaphore` ligado no device.
- No shell de teste: `pkill -f padrão` casa com a própria linha de comando e mata o shell; use `pkill -x nome`.

## Estilo (além do cpp-style do João)

- Comentários em inglês, Doxygen no `.cpp`; linha não óbvia ganha comentário; comentários longos quebrados em linhas curtas (leitura no celular).
- Só `static_cast` e `std::bit_cast`; RAII sempre; `std::span` no lugar de ponteiro + tamanho; nada de aritmética de ponteiro.
- Membros inicializados na initializer list do `.cpp`.
- Log só por `APP_LOG`; em Release, só o crítico com `std::println(stderr, ...)`.

## Como responder ao João

- Português, direto, sem parede de texto; diagrama quando o fluxo é complexo.
- Mostre o código com o raciocínio de como chegar nele sozinho ("o próprio tipo diz qual é o par em C, então um template deduz").
- Alternativa mais eficiente só quando o ganho é relevante.
- Entregue com commit por etapa, para `git show HEAD` mostrar só a mudança.