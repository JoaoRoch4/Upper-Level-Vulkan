# Progresso da vkl

Estado em 2026-12-23. Uma etapa por commit: `git log` conta a história; `git show <hash>` mostra só aquela mudança.

![bench](bench.png)

![duas janelas](bench-2-windows.png)

![vkl, vkg e glesk](bench-3-ways.png)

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
| Threads da owl-stl | 2026-12-22 | `GpuThread` e `glesk::GpuThread` sobre o `owl::async::thread`; registro e watchdog da stl veem os jobs; nomes `<nome>-owl`; `vkl::Mutex`/`Lock` e as macros `VKL_GUARDED_BY` saíram pelas da stl; as escadas de `if constexpr` viraram conceitos; `vkl_meta.py` lê o AST com o clang do próprio build; a bancada ganhou as janelas "three ways" e "owl::async threads" |
| Menos alocações | 2026-12-22 | `JobLabel` (rótulo por template), `SetPlan` (pool e sets calculados uma vez por layout), arrays `consteval` dos shader objects: 2,1 → 0,2 alocações por job, 8,4 → 3,4 por desenho |

## Verificado

- Headless: 83 verificações, 0 falhas; as 2 mensagens de validação são os erros provocados de propósito.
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
- vkc (`libvkc.a`): `vkl::file` + `vkc::file<T>` (create/open/build/validate/disassemble/load), `build`/`build<T>`/`build<tool>`/`clean`/`rebuild` incrementais, `vkc::spirv` (SPIRV-Tools), `os::run_program` (posix_spawn / CreateProcessW). `vkl_example_vkc`: GLSL, HLSL (glslang) e SPIR-V à mão rodam no lavapipe (1000 valores dobrados), incremental, clean/rebuild e cada erro; clang, GCC, Release e MinGW+wine (SPIR-V + `cmd` pelo executor) verdes. O slangc e o dxc foram testados em 2026-12-22 (SDK 1.4.363.0); falta o clspv.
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

## vkg: textura comprimida (2026-12-20)

Para as miniaturas do OwlView em ASTC 4×4 (o desenho mora no OwlView: `docs/superpowers/specs/2026-12-18-miniaturas-astc-design.md`).

- `vkg::Format::astc_4x4` (`GL_COMPRESSED_RGBA_ASTC_4x4`, 0x93B0) ao lado do `rgba8`; `vkg::Level` e `Texture::Desc::levels` levam a pirâmide de mipmaps inteira, enviada com um `TexStorage2D` e um `(Compressed)TexSubImage2D` por nível, com filtro trilinear.
- Antes de qualquer chamada GL, a textura recusa: um nível que não é a metade do anterior (`next_level`), bytes diferentes de `level_bytes(format, w, h)` (`constexpr`, com `static_assert`), e ASTC onde `vkg::supports(astc_4x4)` é falso (a extensão `GL_KHR_texture_compression_astc_ldr`, lida uma vez pelo `glGetStringi`).
- Testes no `vkl_example_gles`: um bloco ASTC void-extent escrito à mão amostrado de volta com a cor dele, uma pirâmide RGBA8 lida no nível 2 pelo `textureLod`, e as duas recusas. **O llvmpipe do Mesa daqui (Ubuntu 24.04) tem a extensão e decodifica o ASTC**, então o teste roda, sem `[SKIP]`. Tirar o filtro trilinear faz o teste da pirâmide falhar (conferido).

## vkg: ASTC 8×8, e GLSL ES 3.10 na vkc (2026-12-26)

O usuário, para as texturas do Owl 3D: "Usa 8x8", "Entao faz um patch pra 8x8".

- `vkg::Format::astc_8x8` (`GL_COMPRESSED_RGBA_ASTC_8x8`, 0x93B7): os mesmos 16 bytes por bloco para 64 pixels, 2 bits por pixel. `block_side()`, `to_string(Format)` e `format_count` são novos; a tabela das respostas do `supports()` tem o tamanho do enum (tinha 2 fixo, e o terceiro formato estouraria).
- `Texture::from_ktx2` aceita um arquivo ASTC 8×8 como está. Um arquivo ASTC, 4×4 ou 8×8, é decodificado na CPU para RGBA8 onde o GL não tem a extensão (antes era recusado).
- `BuildDesc::gles_version` (320, ou 310): o emulador do Android só vai até o GLES 3.1.
- Testes no `vkl_example_gles` com `VKL_KTX` e `slangc`: 0 falhas, também com o ASTC desligado no Mesa (`MESA_EXTENSION_OVERRIDE=-GL_KHR_texture_compression_astc_ldr MESA_GLES_VERSION_OVERRIDE=3.2`).

## pbr: as mesmas classes em Vulkan, OpenGL e OpenGL ES (2026-12-26)

O usuário: "Faz mais classes no VKL para cuidar do PBR", "faz uma abstração tanto para Vulkan quanto para OpenGL e OpenGLS". Saiu do Owl 3D, que desenhava um modelo com o próprio código.

- `pbr::Mesh`, `Material`, `ShadowMap`, `Canvas` e `Renderer`, com a API no template (resumo no `CLAUDE.md`).
- `vkg::Bound::draw_indexed` e `vkpipe::Bound::draw_indexed`; `vkpipe::GraphicsDesc::vertices` (antes toda pipeline tirava os vértices do shader).
- `vkl_example_pbr` no llvmpipe e no lavapipe, três cenas (lisa, com relevo, materiais em KTX2 ASTC 8×8): OpenGL igual ao OpenGL ES em todos os pixels, Vulkan a 0,3% (as bordas), sem nenhum erro da camada de validação.
- Sombra e oclusão ajustáveis (o usuário: "adiciona um combo de resolução da sombra e ao", "um combo box de anti-aliasing"): `Scene::shadows`, `Scene::occlusion` e as amostras do `Canvas`. O teste desenha cada caso nas três APIs.
- **Em aberto:** com a camada de validação do Ubuntu 24.04 (1.3.275), o `example_pipe` acusa um `SYNC-HAZARD-READ-AFTER-WRITE` (um compute que amostra uma imagem preparada pelo `Use::ShaderRead`, que só cobre o fragment shader). Já era assim antes da pbr.

## glesk: contexto e thread de GLES (2026-12-22)

O usuário: "Da mesma forma que tem glk faça glesk", "Faz a glesk", "Mas você não vai incluir o GLEs no include?".

- `libglesk.a`, por cima do vkg: `Context`, `Current`, `GpuThread`, `Worker` e as mensagens do driver (resumo no `CLAUDE.md`). Preenche o que o vkg deixava para quem usa: o OwlView monta o EGL à mão no `gpuastc.cpp`.
- `vkg::init` e `vkg::supports` podem ser chamados de várias threads. Com o `gl.cpp` antigo, o TSan acusa a corrida no mesmo teste.
- `vkl_example_glesk` no llvmpipe: Debug, Release, GCC 14, libc++, ASan + UBSan e TSan. **Sem teste:** a perda do contexto (o llvmpipe nunca reinicia) e o Adreno 610.
- Próximo: `owl::glesk` na owl-stl (subir o `OWL_VKL_COMMIT`) e o `gpuastc.cpp` do OwlView em cima dela.

## Slang inteiro (2026-12-22)

O usuário: "Adiciona suporte a slang spirv". O vkc já chamava o `slangc`, mas só um arquivo com uma função passava pelo resto. Agora um `.slang` com o pipeline inteiro vai do fonte ao pixel: vkc, vkshd, vkpipe e os textos do GLES (resumo no `CLAUDE.md`).

- `vkl_example_pipe`: vertex e fragment do mesmo arquivo, por pipeline e por shader object, com os pixels do teste em GLSL; compute escolhido pelo nome; `import` editado e recarregado; `ParameterBlock` com textura e sampler separados.
- `vkl_example_vkc`: pasta com um módulo, dependências com espaço no caminho, uma função por arquivo, o que o `clean` deixa.
- `vkl_example_gles`: um arquivo com cinco funções, cinco textos, no llvmpipe.
- Sem o `shaderDrawParameters`, a validação acusou o `SV_VertexID` do Slang ("SPIR-V Capability DrawParameters was declared"); a `GpuFactory` passou a ligá-lo.
- Sem o `slangc` no PATH, esses testes viram `[SKIP]`.

- Achado no caminho: um `.mesh.hlsl` ou `.task.hlsl` nunca compilava pelo dxc, porque o vkc pedia `ms_6_0`; os mesh shaders só existem a partir do shader model 6.5. O perfil agora vem inteiro da tabela de estágios.

## Os atributos do clang (2026-12-22)

O usuário: "Usa o clang 23 com as flags", "Incluse adiciona no codigo os atributos do clang". A owl-stl passou para a 0.27.0, e as macros são as dela.

- `OWL_LIFETIMEBOUND` nos métodos que devolvem uma referência, um `std::span` ou `*this`, e nos parâmetros que o objeto guarda (o `Bound` do vkg, o `Cmd`). As travas já tinham `OWL_GUARDED_BY`.
- `-Wlifetime-safety-permissive` do clang 23 em diante. O `-Wlifetime-safety` inteiro fica de fora: ele dá dois alarmes falsos aqui, em lambdas que capturam um contêiner por referência (`finish` no `vkc/build.cpp`, `drop` no `vkg/program.cpp`), porque os trata como se guardassem um elemento dele.
- Conferido com três erros de propósito (o `path()` de um `address` local, a `GpuFactory` local devolvida pelo builder, um `Bound` local devolvido pelo `push`): o clang acusa os três. No código da vkl, nenhum aviso.
- O `--tidy` do `build.py` passou a achar o clang-tidy 22 e o 23.

## Próximos passos

1. **Fila separada para o `GpuThread`** (família transfer ou compute, quando a GPU tiver): hoje ele divide a fila gráfica, e um job longo atrasa o quadro.
2. **`FrameRing` esperando um ticket na GPU** (`timeline()` + valor no submit do quadro): upload em outra thread sem `wait()` na CPU.
3. **Uploads de textura pelo `GpuThread`**, com staging solto no `done`.
4. **Integração no QtMediaPlayer desktop** (fase B): device do projeto entregue ao Qt (`QQuickGraphicsDevice::fromDeviceObjects`), FFmpeg Vulkan Video com filas próprias.
5. Depth, storage e compute na tabela `vke::Use`.
6. `VK_EXT_memory_budget` para o orçamento real de VRAM.

## Limites conhecidos

- Adreno 610 (celular) expõe só Vulkan 1.1; a vkl pede 1.3. No Termux ela compila, mas o headless pode cair em "no suitable GPU".
- Android nunca usa Vulkan no player (vídeo do MediaCodec só por `ExternalOES` em GL).

## Um cubo no Qt Quick (2026-12-23)

O usuário: "janela em QML mostrando um cubo girando pelo GLEs", "Eu quero um no Qt Click", "colocar agora um efeito de iluminação no cubo", "põe um chão e uma parede branca para poder ver as sombras projetadas", "Poe essa textura" (a `dark_rock_02` da Poly Haven), "E faz pbr".

![cubo](qml-cube.png)

- `vkl_example_qml_cube` (`build.py --qml`): `Main.qml` → `GlesCube` (`QQuickItem`) → `QSGRenderNode` → vkg, no contexto GLES 3.2 do próprio Qt.
- Luz por pixel: uma lâmpada quente que gira em volta (queda com o quadrado da distância), um céu frio por cima e a borda arredondada só na normal. A conta é em cor linear.
- A pedra é PBR: GGX, Smith e Schlick para a lâmpada, e o ajuste do Karis para o reflexo da sala. A parte fosca fica com o que o reflexo não mandou ao olho: numa conta à parte ("forno branco"), uma superfície branca devolve no máximo 1,05 do que recebeu, em qualquer ângulo e aspereza; com o `1 - F(h·v)` de costume, chegava a 1,28.
- As três imagens (1K) têm os mipmaps feitos na CPU e carregam em 164 ms em Debug, no container. A oclusão só escurece a luz da sala; a da lâmpada já tem a normal.
- O relevo do mapa some numa face vista quase de lado: um relevo de verdade esconderia o lado de trás, e o mapa o mostrava, em tracinhos escuros. Achado percorrendo as 360 poses.
- O ffmpeg 6.1 lê o EXR de aspereza (um canal, DWAA) como zero, um espelho perfeito; a OpenEXR lê de 0,70 a 0,98.
- Chão e parede num retângulo só, do tamanho do item: o fragment shader acha onde o olhar bate e pergunta quanto da lâmpada o cubo deixa ver (16 pontos dela, contra a caixa do cubo). Sem mapa de sombras nem textura: com um cubo só, a conta é direta. Com muitos objetos, seria a hora do mapa.
- As 16 bordas apareciam como listras na parede: o padrão gira em cada pixel. Longe do cubo, um teste contra a esfera em volta dele evita os 16 caminhos.
- Conferido no llvmpipe (Xvfb), por EGL e por GLX, em Debug e Release: opacidade, `clip`, rotação e escala do item. O teste falha com a lâmpada apagada no shader, com a sombra desligada, sem a cor da pedra (só desde a versão em Vulkan, abaixo) e sem o mapa de normais.
- **Sem teste:** Adreno 610 e a RTX 3060. **Limite:** `layer.enabled` sai errado, porque o vkg usa o viewport da janela.

## O cubo em Vulkan e a vkl dentro do Qt (2026-12-23)

O usuário: "Fazer o quadrado com sombra na parede, no chão, só que no vulcão agora" e "Aí no VLK você faz um wrapper pro QT".

![cubo em Vulkan](qml-cube-vulkan.png)

- A `vkqt` (`libvkqt.a`, `build.py --qml`) é o wrapper: `Quick` entrega o device da vkl ao Qt Quick, `Item` é um item de QML desenhado pela vkl, e `Window` é uma janela sem QML (`QVulkanWindow`). Quem desenha é um `Painter`, o mesmo nos dois.
- O item desenha no command buffer do próprio Qt, antes do quadro dele, numa imagem que o Qt amostra sem cópia. Cada quadro em voo segura o que usa; um item apagado espera a GPU.
- O cubo em Vulkan usa o mesmo `Main.qml` e os mesmos shaders do GLES. Lado a lado no llvmpipe, a diferença média é de 0,6 a 0,7 em 255, e 0,22% dos pixels passam de 8.
- **O device é da vkl, mas o Qt supõe coisas dele:** que toda feature do Vulkan 1.0 que a GPU tem está ligada. Daí o `GpuFactory::optional_features`.
- **A fila:** o Qt a usa sem a trava da vkl. Com o laço `threaded` do Qt e duas janelas, a validação acusou duas threads na mesma fila; com o `basic`, que o `Quick` escolhe, não.
- **Um defeito antigo da vkc apareceu:** dois programas compilando os mesmos shaders ao mesmo tempo, e um lia o `.spv` ainda vazio. Agora cada build trabalha numa pasta própria e troca os arquivos por `rename`; o `vkl_example_vkc` tem o teste (4 builds do mesmo shader ao mesmo tempo, 6 vezes), que falhava antes.
- **O teste do cubo não via a falta da cor da pedra:** com a normal e a oclusão, o brilho varia mesmo numa tinta lisa. Agora ele mede o tom (vermelho sobre azul), que só a imagem de cor muda: 0,018 com a pedra, 0,004 a 0,005 sem.
- Conferido no lavapipe, no Xvfb, em Debug e Release, com a validação de sincronização: opacidade, `visible`, `layer`, tamanho, item que sai, janela escondida e mostrada de novo, duas janelas, e escala 1 e 2. Tirando uma peça por vez (a barreira, o que segura as imagens, a espera, o aviso de imagem nova, a transição do present, as features), algum teste falha.
- Uma mensagem da validação é do Qt e o teste da janela a desconta: a `QVulkanWindow` reaproveita o semáforo do present antes da hora (`VUID-vkQueueSubmit-pSignalSemaphores-00067`).
- **Sem teste:** a RTX 3060, Wayland e Windows.
- **Próximo passo possível:** uma segunda fila para o Qt quando a GPU tiver (a RTX tem; o lavapipe só tem uma). Aí o laço `threaded` e um `GpuThread` ao lado de uma janela ficam seguros.

## O cubo só com o SDL3, no Wayland (2026-12-23)

O usuário: "Você vai fazer a mesma coisa, mas usando apenas o SDL3. No Wayland." e "E também você vai ter que ampliar a STL com as funções do SDL3."

![cubo pelo SDL3, em GLES e em Vulkan](sdl-cube.png)

- A janela, os eventos e o contexto são o `owl::sdl` da owl-stl (0.28.0), feito para isto. Sem Qt nem ImGui.
- `vkl_example_sdl_cube` desenha pelo vkg e `vkl_example_sdl_cube_vulkan` pela vkl, com os mesmos shaders e a mesma pedra do `qml_cube`. O laço, os argumentos e o teste são um template só (`window.hpp`); cada programa dá o seu `Painter`.
- Só Wayland: sem compositor, o programa diz isso e sai com 1, em vez de cair no X11.
- **A cor:** os shaders já escrevem em sRGB, e a swapchain sRGB do `Presenter` codificaria de novo. Daí o `.encoded = true`, que pede uma UNORM.
- GLES e Vulkan lado a lado no Mesa (llvmpipe e lavapipe), em 4 poses: diferença média de 0,37 a 0,46 em 255, e 0,16% dos pixels passam de 8.
- Conferido num Weston sem monitor, com a validação de sincronização: a pedra, o relevo, a luz, a sombra, a mudança de tamanho e o fechamento da janela. O teste falha sem a sombra, com a lâmpada apagada, sem a cor da pedra e sem o mapa de normais (visto no cubo em GLES; o juiz é o mesmo dos dois).
- Debug e Release sem avisos no código daqui; os 12 ctests passam, com a stl baixada do commit fixado.
- **Sem teste:** a RTX 3060, a Adreno e um desktop Wayland de verdade (KDE, GNOME).

## A demo do OwlView em Vulkan (2026-12-25)

O usuário: "Cria uma demo dentro do app usando o GLS e o QML … um cubo que dá para girar com o touch, com a pinça ele vai para mais perto … um confete também caindo no cubo", "faz um suporte a HDRI" e "E faz no Vulkan também". No app é GLES (`src/presentation/demo/` do OwlView): o vídeo de lá precisa dele, e a GPU do celular só tem o Vulkan 1.1. A versão em Vulkan fica aqui, no desktop.

![a demo em Vulkan: vidro e pedra, de dia e de noite](confetti-cube.png)

- `vkl_example_confetti_cube` (`tests/examples/confetti_cube/`): um `vkqt::Item`. O movimento, a luz e os shaders são os do app.
- A luz vem de dois HDRIs de Greg Zaal, da Poly Haven (CC0): o sol vira uma lâmpada, o resto a luz ambiente (9 termos) e 6 níveis de reflexo borrado.
- Os números de cada quadro vão num buffer novo, que o `cmd.keep` segura: a GPU ainda pode estar lendo o anterior.
- **O vidro** ("faz com material de vidro"): o raio de cada pixel dobra ao entrar, ricocheteia por dentro quando o ângulo é raso e sai para o HDRI; o confete de trás aparece dobrado. Para isso o `vkqt::Painter` ganhou o `prepare()`, chamado antes de o rendering abrir. A pedra ficou no duplo clique.
- Conferido no lavapipe com a validação de sincronização, sem nenhum erro: o confete, o vidro e a pedra, dia e noite, a pinça e o giro.
- **Sem teste:** a RTX 3060, Wayland e Windows.

## BC e meia precisão (2026-12-26)

O usuário: "faz ser compativel com bc pro vk", sobre as texturas em ASTC 8×8 do Owl 3D, e "é para usar EXR", com a página do tutorial do Vulkan sobre KTX2.

- As placas de PC não leem ASTC. Até aqui a `pbr` em Vulkan decodificava o arquivo para RGBA8, 16 vezes o tamanho do ASTC 8×8. Agora os pixels viram BC7 ao carregar: 5,3 MB por textura de 2048×2048 com os níveis, em vez de 21,3.
- `vkl::bc7::encode()`: só o modo 6 (duas cores com alfa e 16 passos entre elas), com a reta dos pixels por análise de componentes e até dois ajustes por mínimos quadrados. Medido com as texturas do Owl 3D, lidas de volta por outro decodificador (`texture2ddecoder`): cor 51 dB, normais 41 a 45, oclusão, aspereza e metal 41 a 48; de 89 a 97 ms cada uma em 4 núcleos.
- Um KTX2 em Basis vai direto para BC7 pela libktx, e um em BC1, BC3, BC7 ou meia precisão, como está. Sem BC7 na placa, os pixels, como antes.
- `R16G16B16A16_SFLOAT` nos dois carregadores (`vke::Packing::Rgba16f`, `vkg::Format::rgba16f`), para luz mais clara que o branco. São 8 bytes por pixel: não é para as texturas de um modelo.
- Conferido no lavapipe e no llvmpipe: a placa lê o BC7 (até 10 de 255 de diferença numa figura de 37×21, que não é múltipla de 4), e a cena da `pbr` com arquivos em ASTC, Basis e BC7 difere da de pixels em 0,51%, 0,29% e 0,29%. Nenhum erro da validação.
- **Sem teste:** a RTX 3060, o BC6H (luz em blocos) e um arquivo em BC1 ou BC3.
