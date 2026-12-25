(async () => {
  const el = document.getElementById("status");
  try {
    const resp = await fetch("./app.wasm");
    if (!resp.ok) {
      throw new Error("HTTP " + resp.status);
    }
    const bytes = await resp.arrayBuffer();
    const mod = await WebAssembly.instantiate(bytes, {});
    const ok = Boolean(mod && mod.instance);
    if (el) {
      el.textContent = "Wasm instantiated (isolated=" + String(self.crossOriginIsolated) + ")";
    }
    window.__x0xWasmToyReady = ok;
  } catch (err) {
    if (el) {
      el.textContent = "Wasm load failed: " + String(err);
    }
    window.__x0xWasmToyReady = false;
  }
})();
