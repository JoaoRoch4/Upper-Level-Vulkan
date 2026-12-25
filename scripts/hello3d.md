# O MCP hello3d (uma cena 3D que você controla e fotografa)

O usuário não alcança o localhost desta máquina: ele só vê o que você mandar como imagem. O fluxo:

1. `get_browser_connection_url` dá a URL. Ela muda a cada processo do servidor.
2. `node scripts/view.mjs open '<url>'` abre a página num Chrome sem tela e espera o `connected`.
3. Use as ferramentas (`change_model_color`, `set_model_rotation` com `x`, `y` e `z`…).
4. `node scripts/view.mjs shot <arquivo.png>` fotografa a mesma página, sem recarregar.
5. Olhe a imagem e mostre-a ao usuário.

No fim, `node scripts/view.mjs close`.

**Se as ferramentas não aparecerem** (numa sessão com vários repositórios, o Claude Code não lê o `.mcp.json` de cada um), o plano B faz o mesmo pela linha de comando:

```sh
node scripts/hello3d-client.mjs serve     # em segundo plano, até o "ready"
node scripts/hello3d-client.mjs tools
node scripts/hello3d-client.mjs call change_model_color '{"color":"#ff3300"}'
node scripts/hello3d-client.mjs stop
```

- **Mudou algo nos scripts ou em `vendor/`:** `node scripts/hello3d-client.mjs test <arquivo.png>` tem de terminar em `ALL PASSED`.
- **"Port 3001 is already in use":** sobrou um servidor; ele não termina quando o stdin fecha. `pkill -f hello3dmcp-server/server.js`.
- **Logs** do Vite e do Chrome: `/tmp/hello3d-<uid>/`.
- O stdout do `hello3d-mcp.sh` é só do protocolo. `vendor/` é código de terceiros: o que mudou nele está em `vendor/README.md`.
