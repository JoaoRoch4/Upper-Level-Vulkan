# Third-party sources of the hello3d MCP

Copied without their history, for `scripts/hello3d-mcp.sh`.

| Folder | From | Commit | License |
|---|---|---|---|
| `hello3dmcp-server` | https://github.com/aidenlab/hello3dmcp-server | `586d351` | MIT (its `package.json`), Douglass Turner |
| `hello3dmcp-frontend` | https://github.com/aidenlab/hello3dmcp-frontend | `8742ccd` | MIT (its `package.json`), Douglass Turner |

What differs from them:

- `hello3dmcp-server/server.js`: the WebSocket server listens only on `127.0.0.1`.
- both `.gitignore`: `package-lock.json` is no longer ignored, and both have one.

The model, `hello3dmcp-frontend/public/models/gltf/LeePerrySmith/LeePerrySmith.glb`,
is "Infinite, 3D Head Scan" by Lee Perry-Smith (http://www.ir-ltd.net/), based on a
work at www.triplegangers.com, under
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/), from three.js's examples.
