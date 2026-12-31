#!/usr/bin/env python3
"""Pack the XPhage website into one self-contained HTML file.

Inlines wasi_shim.js, fusion_webgpu.js, fusion_dl.wgsl and the
fusion_web.wasm module (base64) into index.html, so the result
can be shared as a single link/file and opened in any browser
with no server and no other assets. The Fusion scene, engine
and presentation paths are unchanged; only asset loading moves
from fetch() to embedded data.

Usage: python3 pack_single_file.py [out.html]
"""
import base64
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "xphage_website.html"

html = (HERE / "index.html").read_text()
shim = (HERE / "wasi_shim.js").read_text()
gpu = (HERE / "fusion_webgpu.js").read_text()
wgsl = (HERE / "fusion_dl.wgsl").read_text()
wasm_b64 = base64.b64encode((HERE / "fusion_web.wasm").read_bytes()).decode()

def script_safe(js: str) -> str:
    return js.replace("</script", "<\\/script")

# 1. WASI shim: external script -> inline.
tag = '<script src="wasi_shim.js"></script>'
assert tag in html
html = html.replace(tag, "<script>\n" + script_safe(shim) + "\n</script>")

# 2. WebGPU renderer: ES module import -> inline, exports stripped.
imp = "import { FusionWebGpu, parseDl } from './fusion_webgpu.js';"
assert imp in html
gpu_inline = "\n".join(
    line[len("export "):] if line.startswith("export ") else line
    for line in gpu.splitlines()
)
html = html.replace(imp, script_safe(gpu_inline))

# 3. WGSL: fetch -> embedded text.
fetch_wgsl = "const wgsl = await (await fetch('fusion_dl.wgsl')).text();"
assert fetch_wgsl in html
html = html.replace(fetch_wgsl, f"const wgsl = {json.dumps(wgsl)};")

# 4. Wasm module: fetch + streaming -> embedded base64 bytes.
fetch_wasm = """  const response = await fetch('fusion_web.wasm');
  const { instance: inst } = await WebAssembly.instantiateStreaming(
    response, { wasi_snapshot_preview1: shim.imports });"""
assert fetch_wasm in html
embedded = f"""  const wasmBytes = Uint8Array.from(
    atob({json.dumps(wasm_b64)}), (c) => c.charCodeAt(0));
  const {{ instance: inst }} = await WebAssembly.instantiate(
    wasmBytes, {{ wasi_snapshot_preview1: shim.imports }});"""
html = html.replace(fetch_wasm, embedded)

out.write_text(html)
print(f"wrote {out} ({out.stat().st_size} bytes, single file)")
