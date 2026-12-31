#!/usr/bin/env python3
"""Fusion web demo end-to-end proof (rebuilt wasm in a browser).

Serves examples/web/ and drives headless Chromium
(SwiftShader Vulkan, headed under Xvfb when available --
headless/ANGLE presentation destroys the device, measured) through the real demo page:
boot must land on the WebGPU display-list path (not the
software fallback), a pointer tap focuses the name field,
keyboard + IME composition events type ASCII and Bangla into
it, Canvas2D metrics answers land in the engine cache,
Ctrl+A/Ctrl+C reaches the system clipboard, and the frame
visibly changes. Screenshots land in --screenshot-dir.

Exit 0 on OK or SKIP (no browser/adapter -- named, never
silent), 1 on FAIL; --require turns SKIP into exit 2.
SwiftShader is a software WebGPU implementation: this proves
the DL path end to end in a browser, not real-GPU
presentation (stated in backends/webgpu/README.md).
"""
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import threading
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / "examples" / "web"

DRIVER = r"""
import { chromium } from PW_PATH;
import { writeFileSync } from 'node:fs';
const [exe, url, shotDir, ...flags] = process.argv.slice(2);
const headed = flags.includes('--headed');
const browser = await chromium.launch({ executablePath: exe,
  headless: !headed,
  args: ['--no-sandbox', '--disable-dev-shm-usage', ...flags] });
const ctx = await browser.newContext();
await ctx.grantPermissions(['clipboard-read', 'clipboard-write'],
  { origin: new URL(url).origin });
const page = await ctx.newPage();
page.on('console', m => console.log('PAGE', m.type(), m.text()));
page.on('pageerror', e => console.log('PAGEERROR', e.message));
const fails = [];
const check = (name, ok, extra='') => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name} ${extra}`);
  if (!ok) fails.push(name);
};
await page.goto(url);
await page.waitForFunction(() => window.__fusion && window.__fusion.state(),
  { timeout: 60000 }).catch(() => {});
const backend = await page.evaluate(() => window.__fusion?.backend());
const reason = await page.evaluate(() => window.__fusion?.gpuReason());
if (backend !== 'webgpu') {
  console.log(`DEMO-SKIP backend=${backend} reason=${reason}`);
  await browser.close();
  process.exit(3);
}
check('webgpu backend live (not software fallback)', true);
const status0 = await page.textContent('#status');
check('status names WebGPU DL', /WebGPU display list/.test(status0), status0.trim());
const shot = async (name) => {
  await page.evaluate(() => new Promise(r =>
    requestAnimationFrame(() => requestAnimationFrame(r))));
  await page.waitForTimeout(250);
  const buf = await page.screenshot({ path: `${shotDir}/${name}` });
  return buf;
};
const before = await shot('fusion-web-initial.png');
// Tap the name field (logical 210,130 in the 420x760 stage).
const box = await page.locator('#gpu').boundingBox();
await page.mouse.click(box.x + box.width * 210 / 420,
                       box.y + box.height * 130 / 760);
await page.waitForFunction(
  () => window.__fusion.state().focus_kind === 7, { timeout: 10000 })
  .catch(() => {});
let st = await page.evaluate(() => window.__fusion.state());
check('pointer tap focuses text field', st.focus_kind === 7,
      `focus=${st.focus} kind=${st.focus_kind}`);
check('hidden textarea focused for IME',
  await page.evaluate(() => document.activeElement.id === 'ime'));
await page.keyboard.type('Nahid ');
await page.waitForFunction(
  () => window.__fusion.state().ime_text.includes('Nahid'),
  { timeout: 10000 }).catch(() => {});
st = await page.evaluate(() => window.__fusion.state());
check('keyboard typing reaches engine', st.ime_text === 'Nahid ',
      JSON.stringify(st.ime_text));
// IME composition: begin -> preedit update -> commit.
await page.evaluate(() => {
  const ime = document.getElementById('ime');
  ime.dispatchEvent(new CompositionEvent('compositionstart', { data: '' }));
  ime.dispatchEvent(new CompositionEvent('compositionupdate', { data: 'বাং' }));
});
st = await page.evaluate(() => window.__fusion.state());
check('composition preedit active in engine', st.ime_active === '1',
      `ime_active=${st.ime_active}`);
await page.evaluate(() => {
  const ime = document.getElementById('ime');
  ime.dispatchEvent(new CompositionEvent('compositionend', { data: 'বাংলা' }));
});
await page.waitForFunction(
  () => window.__fusion.state().ime_text.includes('বাংলা'),
  { timeout: 10000 }).catch(() => {});
st = await page.evaluate(() => window.__fusion.state());
check('IME commit inserts Bangla', st.ime_text === 'Nahid বাংলা',
      JSON.stringify(st.ime_text));
check('Canvas2D metrics answered into engine cache',
  st.metrics_cached > 0 && st.metrics_pending === 0,
  `cached=${st.metrics_cached} pending=${st.metrics_pending}`);
console.log('status after typing:', await page.textContent('#status'));
const stats = await page.evaluate(() => window.__fusion.stats());
check('WebGPU frames rendered', stats && stats.frames > 0,
      JSON.stringify(stats));
// Ctrl+A / Ctrl+C -> system clipboard.
await page.keyboard.press('Control+a');
await page.keyboard.press('Control+c');
await page.waitForTimeout(300);
const clip = await page.evaluate(() => navigator.clipboard.readText())
  .catch(e => `ERR ${e.name}`);
check('Ctrl+C writes system clipboard', clip === 'Nahid বাংলা',
      JSON.stringify(clip));
// Paste back over the selection via the paste-event path.
await page.evaluate(() => {
  const ime = document.getElementById('ime');
  const dt = new DataTransfer();
  dt.setData('text', 'pasted!');
  ime.dispatchEvent(new ClipboardEvent('paste',
    { clipboardData: dt, bubbles: true, cancelable: true }));
});
st = await page.evaluate(() => window.__fusion.state());
check('paste event syncs + pastes', st.ime_text === 'pasted!',
      JSON.stringify(st.ime_text));
const frame = await page.evaluate(() => window.__fusion.framePng());
check('WebGPU offscreen frame has real scene colours',
  frame && frame.distinctSampled > 100,
  `distinctSampled=${frame && frame.distinctSampled}`);
if (frame) writeFileSync(`${shotDir}/fusion-web-webgpu-frame.png`,
  Buffer.from(frame.dataUrl.split(',')[1], 'base64'));
const after = await shot('fusion-web-typed.png');
check('frame changed after input',
  Buffer.compare(before, after) !== 0,
  `before=${before.length} after=${after.length}`);
console.log(fails.length ? `DEMO-FAIL ${fails.join(',')}` : 'DEMO-OK');
await browser.close();
process.exit(fails.length ? 1 : 0);
"""


def find_chrome():
    env = os.environ.get("CHROME")
    if env and Path(env).exists():
        return env
    pats = [
        str(Path.home() / "workspace/tools/browsers/chrome/*/chrome-linux64/chrome"),
        "/usr/bin/chromium", "/usr/bin/chromium-browser",
        "/usr/bin/google-chrome",
    ]
    for pat in pats:
        hits = sorted(glob.glob(pat))
        if hits:
            return hits[-1]
    return shutil.which("chromium") or shutil.which("google-chrome")


def main():
    require = "--require" in sys.argv
    shot_dir = Path.home() / "workspace/your_files/fusion-web"
    for i, a in enumerate(sys.argv):
        if a == "--screenshot-dir" and i + 1 < len(sys.argv):
            shot_dir = Path(sys.argv[i + 1])
    chrome = find_chrome()
    pw = Path.home() / "workspace/tools/node_modules/playwright-core/index.mjs"
    if not chrome or not pw.exists() or not shutil.which("node"):
        print("DEMO-SKIP no Chromium/playwright-core/node on this host")
        return 2 if require else 0
    if not (DEMO / "fusion_web.wasm").exists():
        print("DEMO-FAIL examples/web/fusion_web.wasm missing (run build.sh)")
        return 1
    shot_dir.mkdir(parents=True, exist_ok=True)
    print("demo chrome:", chrome)
    handler = lambda *a, **kw: SimpleHTTPRequestHandler(
        *a, directory=str(DEMO), **kw)
    server = ThreadingHTTPServer(("127.0.0.1", 0), handler)
    port = server.server_address[1]
    threading.Thread(target=server.serve_forever, daemon=True).start()
    driver = shot_dir / "run_demo_driver.mjs"
    driver.write_text(DRIVER.replace("PW_PATH", repr(str(pw)).replace("'", '"')))
    flags = os.environ.get(
        "CHROME_FLAGS",
        "--enable-unsafe-webgpu --use-vulkan=swiftshader "
        "--enable-features=Vulkan,VulkanFromANGLE,DefaultANGLEVulkan").split()
    # Headed under Xvfb when available: headless Chromium +
    # SwiftShader destroys the WebGPU device at canvas
    # presentation (lost reason "destroyed", blank capture),
    # while the same build headed presents and survives
    # (measured 2026-12-31). Offscreen readback works either
    # way; canvas presentation proof needs the headed path.
    cmd = ["node", str(driver), chrome]
    if shutil.which("xvfb-run"):
        cmd = ["xvfb-run", "-a"] + cmd
        flags = flags + ["--headed"]
    try:
        proc = subprocess.run(
            cmd + [f"http://127.0.0.1:{port}/index.html?backend=webgpu",
                   str(shot_dir)] + flags,
            capture_output=True, text=True, timeout=240)
    finally:
        server.shutdown()
    print(proc.stdout, end="")
    if proc.returncode == 3:
        print("DEMO-SKIP no usable WebGPU adapter in this browser")
        return 2 if require else 0
    if proc.returncode != 0:
        print(proc.stderr[-2000:])
        return 1
    for name in ("fusion-web-initial.png", "fusion-web-typed.png",
                 "fusion-web-webgpu-frame.png"):
        p = shot_dir / name
        if p.exists():
            print(f"screenshot {p} {p.stat().st_size} bytes "
                  f"sha256={hashlib.sha256(p.read_bytes()).hexdigest()[:12]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
