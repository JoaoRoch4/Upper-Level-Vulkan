#!/usr/bin/env node
// The hello3d page in a headless Chrome that stays open between commands.
//
//   node scripts/view.mjs open <url>        opens it and waits for "connected"
//   node scripts/view.mjs shot <file.png>   a picture of that page, not reloaded
//   node scripts/view.mjs close             ends that Chrome
//
// Chrome is $CHROME_PATH's; it draws WebGL on the CPU, so no GPU is needed.
import { spawn, spawnSync } from 'node:child_process';
import { closeSync, existsSync, mkdirSync, openSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const profile = join(tmpdir(), `hello3d-${process.getuid()}`, 'chrome');
const portFile = join(profile, 'DevToolsActivePort');

const FLAGS = [
  '--headless=new', '--no-sandbox', '--use-gl=angle', '--use-angle=swiftshader',
  '--enable-unsafe-swiftshader', '--no-proxy-server', '--no-first-run',
  // Large and at scale 1: the page draws its canvas one to one.
  '--hide-scrollbars', '--window-size=1600,1200',
  '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank',
];

const fail = (message) => {
  console.error(`view: ${message}`);
  process.exit(1);
};

async function loadPuppeteer() {
  if (!existsSync(join(here, 'node_modules', '.package-lock.json'))) {
    const npm = spawnSync('npm', ['ci', '--no-audit', '--no-fund', '--loglevel=error'],
                          { cwd: here, stdio: ['ignore', 2, 2] });
    if (npm.status !== 0) fail('npm ci failed in scripts/');
  }
  return (await import('puppeteer-core')).default;
}

// The Chrome left by an earlier open, or null.
async function running(puppeteer) {
  if (!existsSync(portFile)) return null;
  const [port, path] = readFileSync(portFile, 'utf8').trim().split('\n');
  try {
    return await puppeteer.connect({
      browserWSEndpoint: `ws://127.0.0.1:${port}${path}`,
      defaultViewport: null, // Else each connection would resize the page.
    });
  } catch {
    return null; // It ended without removing its file.
  }
}

// Started here and not by puppeteer.launch(), which ends its Chrome with the
// process that asked for it.
async function start(puppeteer) {
  const chrome = process.env.CHROME_PATH;
  if (!chrome || !existsSync(chrome)) fail(`$CHROME_PATH isn't a Chrome: "${chrome ?? ''}"`);
  rmSync(portFile, { force: true });
  mkdirSync(profile, { recursive: true, mode: 0o700 });
  const log = openSync(`${profile}.log`, 'w');
  spawn(chrome, FLAGS, { detached: true, stdio: ['ignore', log, log] }).unref();
  closeSync(log);
  for (let i = 0; i < 100; ++i) {
    await sleep(200);
    const browser = await running(puppeteer);
    if (browser) return browser;
  }
  return fail(`Chrome didn't start: see ${profile}.log`);
}

async function open(url) {
  const puppeteer = await loadPuppeteer();
  const browser = (await running(puppeteer)) ?? (await start(puppeteer));
  const [page] = await browser.pages();
  // The first time, the page's own server may still be installing.
  const deadline = Date.now() + 120_000;
  for (;;) {
    try {
      await page.goto(url, { waitUntil: 'load', timeout: 60_000 });
      break;
    } catch (error) {
      if (Date.now() > deadline) fail(`${url}: ${error.message}`);
      await sleep(500);
    }
  }
  const label = () => document.querySelector('.ws-status-label')?.textContent;
  try {
    await page.waitForFunction(`(${label})() === 'connected'`, { timeout: 30_000 });
  } catch {
    // Said below, whatever it is.
  }
  const status = await page.evaluate(label);
  await browser.disconnect();
  console.log(status ?? 'the page has no connection label');
  if (status !== 'connected') process.exit(1);
}

async function shot(file) {
  const browser = await running(await loadPuppeteer());
  if (!browser) fail('no page open: view.mjs open <url> first');
  const [page] = await browser.pages();
  await page.screenshot({ path: resolve(file) });
  await browser.disconnect();
  console.log(resolve(file));
}

async function close() {
  const browser = await running(await loadPuppeteer());
  await browser?.close();
  console.log(browser ? 'closed' : 'nothing was open');
}

const [command, argument] = process.argv.slice(2);
if (command === 'open' && argument) await open(argument);
else if (command === 'shot' && argument) await shot(argument);
else if (command === 'close') await close();
else fail('usage: view.mjs open <url> | shot <file.png> | close');
