#!/usr/bin/env node
// A small MCP client for scripts/hello3d-mcp.sh: its test, and the way to use
// hello3d when Claude Code didn't load .mcp.json.
//
//   node scripts/hello3d-client.mjs test [file.png]   the whole flow, checked
//   node scripts/hello3d-client.mjs serve             keeps a server running
//                                                     (leave it in the background)
//   node scripts/hello3d-client.mjs tools             its tools, with their arguments
//   node scripts/hello3d-client.mjs call <tool> ['{"color":"#ff3300"}']
//   node scripts/hello3d-client.mjs stop
import { spawn, spawnSync } from 'node:child_process';
import { mkdirSync, rmSync } from 'node:fs';
import { connect, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const state = join(tmpdir(), `hello3d-${process.getuid()}`);
const socketPath = join(state, 'client.sock');
const EXPECTED_TOOLS = 61;

/** The server on stdio, one JSON-RPC message a line. */
class Mcp {
  #waiting = new Map();
  #id = 0;
  /** Lines on stdout that aren't the protocol's: there must be none. */
  strays = [];

  constructor() {
    this.child = spawn('bash', [join(here, 'hello3d-mcp.sh')],
                       { stdio: ['pipe', 'pipe', 'inherit'] });
    this.child.on('exit', (code, signal) => {
      for (const { reject } of this.#waiting.values()) {
        reject(new Error(`the server ended (${signal ?? code})`));
      }
    });
    createInterface({ input: this.child.stdout }).on('line', (line) => {
      let message;
      try {
        message = JSON.parse(line);
      } catch {
        this.strays.push(line);
        return;
      }
      const waiting = this.#waiting.get(message.id);
      this.#waiting.delete(message.id);
      if (message.error) waiting?.reject(new Error(message.error.message));
      else waiting?.resolve(message.result);
    });
  }

  #send(message) {
    this.child.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', ...message })}\n`);
  }

  request(method, params = {}, seconds = 120) {
    const id = ++this.#id;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error(`${method}: no answer in ${seconds} s`)),
                               seconds * 1000);
      const done = (then) => (value) => { clearTimeout(timer); then(value); };
      this.#waiting.set(id, { resolve: done(resolve), reject: done(reject) });
      this.#send({ id, method, params });
    });
  }

  async initialize() {
    const answer = await this.request('initialize', {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'hello3d-client', version: '1.0.0' },
    });
    this.#send({ method: 'notifications/initialized' });
    return answer;
  }

  /** The tool's text; an answer marked as an error throws. */
  async call(name, args = {}) {
    const answer = await this.request('tools/call', { name, arguments: args }, 30);
    const text = (answer.content ?? []).map((part) => part.text ?? `[${part.type}]`).join('\n');
    if (answer.isError) throw new Error(`${name}: ${text}`);
    return text;
  }

  stop() {
    this.child.kill('SIGTERM');
  }
}

function view(...args) {
  const ran = spawnSync(process.execPath, [join(here, 'view.mjs'), ...args],
                        { encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit'] });
  return { ok: ran.status === 0, text: ran.stdout.trim() };
}

async function test(file) {
  let failed = 0;
  const check = (what, ok, said) => {
    if (!ok) ++failed;
    console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}: ${said}`);
  };
  const start = performance.now();
  const mcp = new Mcp();
  try {
    const { serverInfo } = await mcp.initialize();
    const seconds = ((performance.now() - start) / 1000).toFixed(2);
    check('initialize', Boolean(serverInfo?.name),
          `${serverInfo?.name} ${serverInfo?.version} in ${seconds} s`);
    const { tools } = await mcp.request('tools/list');
    check('tools/list', tools.length === EXPECTED_TOOLS, `${tools.length} tools`);
    const url = (await mcp.call('get_browser_connection_url')).match(/https?:\/\/\S+/)?.[0];
    check('get_browser_connection_url', Boolean(url), url);
    const opened = view('open', url);
    check('view.mjs open', opened.ok, opened.text);
    check('change_model_color', true, await mcp.call('change_model_color', { color: '#ff3300' }));
    check('change_background_color', true,
          await mcp.call('change_background_color', { color: '#101018' }));
    const color = await mcp.call('get_model_color');
    check('get_model_color', color.toLowerCase().includes('#ff3300'), color);
    const shot = view('shot', file);
    check('view.mjs shot', shot.ok, shot.text);
  } catch (error) {
    check('the flow', false, error.message);
  }
  check('stdout is only the protocol', mcp.strays.length === 0,
        mcp.strays.length === 0 ? 'yes' : JSON.stringify(mcp.strays));
  mcp.stop();
  console.log(failed === 0 ? 'ALL PASSED' : `${failed} FAILED`);
  process.exit(failed === 0 ? 0 : 1);
}

// One server, for the commands of other processes: a JSON line in, one out.
async function serve() {
  const mcp = new Mcp();
  await mcp.initialize();
  mkdirSync(state, { recursive: true, mode: 0o700 });
  rmSync(socketPath, { force: true });
  const end = () => {
    mcp.stop();
    rmSync(socketPath, { force: true });
    process.exit(0);
  };
  mcp.child.on('exit', end);
  process.on('SIGTERM', end).on('SIGINT', end);
  const answer = async ({ command, name, args }) => {
    if (command === 'call') return mcp.call(name, args);
    if (command === 'stop') return 'stopped';
    const { tools } = await mcp.request('tools/list');
    return tools.map((tool) =>
      `${tool.name}(${Object.keys(tool.inputSchema?.properties ?? {}).join(', ')})`).join('\n');
  };
  createServer((client) => {
    createInterface({ input: client }).once('line', async (line) => {
      const asked = JSON.parse(line);
      const reply = await answer(asked).then((text) => ({ text }), (error) => ({ error: error.message }));
      client.end(`${JSON.stringify(reply)}\n`, () => asked.command === 'stop' && end());
    });
  }).listen(socketPath, () => console.log('ready'));
}

function ask(message) {
  const client = connect(socketPath);
  client.on('error', () => {
    console.error('no server: start "hello3d-client.mjs serve" in the background');
    process.exit(1);
  });
  client.write(`${JSON.stringify(message)}\n`);
  createInterface({ input: client }).once('line', (line) => {
    const { text, error } = JSON.parse(line);
    if (error) console.error(error);
    else console.log(text);
    process.exitCode = error ? 1 : 0;
  });
}

const [command, name, json] = process.argv.slice(2);
if (command === 'test') await test(name ?? 'hello3d.png');
else if (command === 'serve') await serve();
else if (command === 'call' && name) ask({ command, name, args: JSON.parse(json ?? '{}') });
else if (command === 'tools' || command === 'stop') ask({ command });
else {
  console.error('usage: hello3d-client.mjs test [file.png] | serve | tools | call <tool> [json] | stop');
  process.exit(1);
}
