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
python build.py --install ~/.local
```

- Pastas: `build/<tipo>` no PC, `build/termux-<tipo>` no Termux; saída em `lib/` e `bin/`.
- Compilador: g++ ≥ 14 no PC (tenta `g++`, `g++-15`, `g++-14`), clang ≥ 18 + libc++ no Termux.
- Dependências por FetchContent em commits fixos (`CMakeLists.txt`). Offline: checkouts em `deps/` (gitignored, usado automaticamente) ou `--deps <pasta>`.
- O `build.py` passa todas as opções a cada configure: o cache nunca guarda valor velho (o `VKL_UNITY_BATCH` já ficou preso em 0 assim).

Opções CMake: `VKL_BUILD_TESTS`, `VKL_BUILD_BENCH` (OFF no Android), `VKL_PCH`, `VKL_UNITY`, `VKL_UNITY_BATCH` (`auto` = uma unidade por núcleo).

## Layout

- `include/vkl/`: API pública. `vk_config.hpp` sempre primeiro (volk + Vulkan-Hpp sem exceções, dispatcher dinâmico).
- `src/`: implementação; `pch.hpp`; `vma_impl.cpp` e `stb_impl.cpp` têm as metades de implementação (fora do unity e do PCH).
- `tests/headless/`: 45 verificações sem janela (ctest `headless`).
- `tests/examples/`: um programa por recurso (`vkl_example_gpu_thread`), também roda no ctest.
- `tests/bench/`: SDL3 + ImGui em Wayland, N janelas num processo (`--windows N`, padrão 2); `vkl_bench --frames N` sai sozinho, código 2 se a validação reclamou.
- A biblioteca nunca vê SDL nem ImGui.

## Peças da API

- `GpuContext` (gpu_factory): instância, device, debug messenger, `DeletionQueue`.
- `Allocator`/`GpuBuffer`/`GpuImage` (VMA), `GpuTexture` (PNG por stb), `Swapchain`, `FrameRing`/`Frame` (`Frame::begin` → `present() &&`).
- Barreiras: `vke::Use` + `barrier(from, to)` constexpr; `ImageState::use(cmd, next)` rastreia o layout.
- `GpuQueue` (`ctx->queue()`): toda submissão/present/waitIdle passa pelo mutex dele; código de terceiros que usa o handle cru (ImGui) segura `queue().lock()`.
- `GpuThread`: worker com pool próprio, `submit(record, done) -> Ticket` (valor de timeline), jobs em ordem e cada um vê as escritas do anterior; `done` roda quando a GPU terminou (solte recursos ali). GPU travada é reportada (`Hung`), nunca reiniciada; device lost falha tudo. `gpu_threads()` para o painel.
- `blit_fit` (letterbox inteiro), `DeletionQueue::retire/defer` por fence de quadro.
- Nomes curtos em `vk_names.hpp` (`Stage::eFrag`, `Layout::eShaderRead`...), metaprogramação em `vk_meta.hpp` (`c()`, `result()`, `failed()`, `vke::Ext`).

## Testar

- Sem GPU: lavapipe + `VK_LAYER_KHRONOS_validation` (com sincronização). Qualquer mensagem de validação reprova.
- Bench sem monitor: Weston headless `--renderer=pixman` + `weston-screenshooter`.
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
- Unity build: nada de função livre com o mesmo nome em dois `.cpp` (`failed()` foi para `vk_meta.hpp`).
- Destruição: `deletion().flush_all()` antes do `ImGui_ImplVulkan_Shutdown`; `Allocator` faz `flush_all` antes de `vmaDestroyAllocator`.

## Progresso

`docs/PROGRESSO.md`: o que já foi feito, medições e próximos passos. Atualize ao fechar cada etapa.

## Estilo

C++23, RAII sempre, sem `new`, sem `reinterpret_cast`, `std::expected` para erros, structs `Desc` com designated initializers, comentários em inglês dizendo o porquê. Commits em português.
