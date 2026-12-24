/* The page around the game: keeps its files in the browser's private store, starts it, shows its frames, and passes on
   keys, the pointer and controllers. The game itself runs on a worker (runtime/wasm/web_host.c). */
"use strict";
const $ = id => document.getElementById(id), DATA = "data";
let info, game, words, shot, lines = [];
const say = t => { $("status").textContent = t; };
const panel = (heading, text) => { $("heading").textContent = heading; $("words").textContent = text || ""; for (const i of ["bar", "ask", "ready"]) $(i).hidden = true; };
const size = n => n > 1e9 ? (n / 1e9).toFixed(1) + " GB" : Math.round(n / 1e6) + " MB";

/* ---- the game's files. A marker is written last, so a copy that was cut short is made again. */
const root = () => navigator.storage.getDirectory();
const mark = () => DATA + ".ready";
async function have() { try { return JSON.parse(await (await (await (await root()).getFileHandle(mark())).getFile()).text()); } catch { return null; } }
async function forget() { const r = await root(); for (const n of [mark(), DATA, "home"]) await r.removeEntry(n, { recursive: true }).catch(() => {}); }
/* files: [{path, size, stream()}], paths below the game's folder */
async function keep(files) {
  const total = files.reduce((a, f) => a + f.size, 0); let done = 0, last = 0; panel("Copying the game", ""); $("bar").hidden = false;
  const room = await navigator.storage.estimate().catch(() => ({})); if (room.quota && room.quota - room.usage < total) throw new Error(`The browser has room for ${size(room.quota - room.usage)}, and the game needs ${size(total)}.`);
  await navigator.storage.persist?.().catch(() => {});
  await forget(); const top = await (await root()).getDirectoryHandle(DATA, { create: true }), dirs = new Map([["", top]]);
  const dir = async p => { if (dirs.has(p)) return dirs.get(p); const i = p.lastIndexOf("/"), h = await (await dir(i < 0 ? "" : p.slice(0, i))).getDirectoryHandle(p.slice(i + 1), { create: true }); dirs.set(p, h); return h; };
  for (const f of files) { const i = f.path.lastIndexOf("/"); await dir(i < 0 ? "" : f.path.slice(0, i)); }
  const put = async f => {
    const i = f.path.lastIndexOf("/"), h = await (await dir(i < 0 ? "" : f.path.slice(0, i))).getFileHandle(f.path.slice(i + 1), { create: true }), w = await h.createWritable();
    const count = new TransformStream({ transform(c, o) { done += c.byteLength; const now = performance.now(); if (now - last > 100) { last = now; $("bar").value = done / total; $("words").textContent = `${size(done)} of ${size(total)}`; } o.enqueue(c); } });
    await (await f.stream()).pipeThrough(count).pipeTo(w);
  };
  const next = files[Symbol.iterator](); await Promise.all(Array.from({ length: 6 }, async () => { for (const f of next) await put(f); }));
  const m = await (await (await root()).getFileHandle(mark(), { create: true })).createWritable(); await m.write(JSON.stringify({ files: files.length, bytes: total })); await m.close();
}
/* the folder the program is in is the game's folder, however deep a zip or a pick holds it */
function below(files) {
  const exe = info.exe.toLowerCase(), hit = files.filter(f => f.path.toLowerCase().split("/").pop() === exe).sort((a, b) => a.path.length - b.path.length)[0];
  if (!hit) throw new Error(`${info.exe} is not in there. Choose the folder that has it, or a zip of that folder.`);
  const top = hit.path.slice(0, hit.path.length - exe.length); return files.filter(f => f.path.startsWith(top)).map(f => ({ ...f, path: f.path.slice(top.length) }));
}
async function unzip(file) {
  const view = async (at, n) => new DataView(await file.slice(at, at + n).arrayBuffer()), tail = Math.min(file.size, 65557 + 20), t = await view(file.size - tail, tail);
  let e = tail - 22; while (e >= 0 && t.getUint32(e, true) !== 0x06054b50) e--; if (e < 0) throw new Error("That is not a zip file.");
  let n = t.getUint16(e + 10, true), len = t.getUint32(e + 12, true), at = t.getUint32(e + 16, true);
  if (e >= 20 && t.getUint32(e - 20, true) === 0x07064b50) { const q = await view(Number(t.getBigUint64(e - 12, true)), 56); n = Number(q.getBigUint64(32, true)); len = Number(q.getBigUint64(40, true)); at = Number(q.getBigUint64(48, true)); }
  const d = await view(at, len), out = [], text = new TextDecoder(); let p = 0;
  for (let i = 0; i < n; i++) {
    const how = d.getUint16(p + 10, true), nl = d.getUint16(p + 28, true), xl = d.getUint16(p + 30, true), cl = d.getUint16(p + 32, true);
    let packed = d.getUint32(p + 20, true), full = d.getUint32(p + 24, true), off = d.getUint32(p + 42, true); const path = text.decode(new Uint8Array(d.buffer, p + 46, nl)).replaceAll("\\", "/");
    for (let x = p + 46 + nl, end = x + xl; x + 4 <= end; x += 4 + d.getUint16(x + 2, true)) if (d.getUint16(x, true) === 1) { let y = x + 4; const big = () => { const v = Number(d.getBigUint64(y, true)); y += 8; return v; }; if (full === 0xffffffff) full = big(); if (packed === 0xffffffff) packed = big(); if (off === 0xffffffff) off = big(); }
    p += 46 + nl + xl + cl;
    if (path.endsWith("/") || path.startsWith("__MACOSX/") || path.split("/").includes("..")) continue;
    if (how !== 0 && how !== 8) throw new Error("The zip is packed in a way browsers cannot read. Make it again with ordinary compression.");
    out.push({ path, size: full, stream: async () => { const h = await view(off, 30), from = off + 30 + h.getUint16(26, true) + h.getUint16(28, true), s = file.slice(from, from + packed).stream(); return how ? s.pipeThrough(new DecompressionStream("deflate-raw")) : s; } });
  }
  return out;
}
async function bring(get) {
  try { await keep(below(await get())); ready(await have()); }
  catch (e) { console.error(e); const f = await have(); if (f) ready(f); else ask(); $("words").textContent = e.message; }
}
async function served() { try { const r = await fetch("data.json"); return r.ok ? await r.json() : null; } catch { return null; } }
async function ask() {
  panel(info.name, "Give the page your copy of the game. It stays in this browser and is copied once."); $("ask").hidden = false;
  const list = await served(); $("local").hidden = !list;
  $("local").onclick = () => bring(async () => list.map(f => ({ ...f, stream: async () => (await fetch("data/" + f.path.split("/").map(encodeURIComponent).join("/"))).body })));
}
function ready(f) { panel(info.name, `${size(f.bytes)} of game files are in this browser.`); $("ready").hidden = false; $("play").focus(); }

/* ---- running it */
async function play() {
  panel("Starting", ""); let sound = null;
  const screen = $("screen"), draw = screen.getContext("bitmaprenderer", { alpha: false }), log = t => { lines.push(t); if (lines.length > 20000) lines.splice(0, 5000); console.log(t); };
  let pending = null, last = 0, wants = 0;
  const mod = {
    canvas: null, print: log, printErr: log, arguments: ["/store"],
    preRun: [m => { for (const [k, v] of new URLSearchParams(location.search)) if (/^(PE2|DAISY)_/.test(k)) m.ENV[k] = v; }],
    onStatus: say, onTitle: t => { document.title = t; },
    onPointer: held => { wants = held; if (!held && document.pointerLockElement) document.exitPointerLock(); },
    onFrame: b => { pending?.close(); pending = b; if ($("stage").classList.contains("off")) { $("stage").classList.remove("off"); $("panel").hidden = true; $("full").hidden = $("log").hidden = false; screen.focus(); } },
    onSound: async (at, frames, rate) => {
      const c = new AudioContext({ latencyHint: "interactive", sampleRate: rate }); await c.audioWorklet.addModule("sound.js"); sound = c; c.resume();
      new AudioWorkletNode(c, "ring", { numberOfInputs: 0, outputChannelCount: [2], processorOptions: { memory: game.wasmMemory, at, frames } }).connect(c.destination);
    },
    onExit: code => { say(`The game ended (code ${code}).`); }, onAbort: w => { say("The game stopped: " + w); log("abort: " + w); },
  };
  game = await createGame(mod);
  const at = i => game._web_frame_words(i) >>> 2, sent = at(0), shown = at(1), away = at(2); words = { sent, shown, away };
  const beat = now => {
    requestAnimationFrame(beat); pad();
    if (!pending || now - last < 1000 / 60 - 3) return;               /* a faster screen: still 60 a second */
    if (screen.width !== pending.width || screen.height !== pending.height) { screen.width = pending.width; screen.height = pending.height; }
    draw.transferFromImageBitmap(pending); pending = null; last = now;
    Atomics.add(game.HEAPU32, shown, 1); Atomics.notify(new Int32Array(game.HEAPU32.buffer), shown);
  };
  requestAnimationFrame(beat);
  document.addEventListener("visibilitychange", () => { const h = document.hidden ? 1 : 0; Atomics.store(game.HEAPU32, away, h); Atomics.notify(new Int32Array(game.HEAPU32.buffer), away); if (h) { game._host_release_all(); sound?.suspend(); } else sound?.resume(); });
  input(screen, () => wants);
  addEventListener("beforeunload", e => e.preventDefault());         /* closing the page by accident would lose the game */
}

/* ---- keys: where a key is on the keyboard, as DirectInput numbers it, and its Windows virtual key */
const KEYS = { Escape: [1, 27], Digit1: [2, 49], Digit2: [3, 50], Digit3: [4, 51], Digit4: [5, 52], Digit5: [6, 53], Digit6: [7, 54], Digit7: [8, 55], Digit8: [9, 56], Digit9: [10, 57], Digit0: [11, 48], Minus: [12, 189], Equal: [13, 187], Backspace: [14, 8], Tab: [15, 9],
  BracketLeft: [26, 219], BracketRight: [27, 221], Enter: [28, 13], ControlLeft: [29, 17], Semicolon: [39, 186], Quote: [40, 222], Backquote: [41, 192], ShiftLeft: [42, 16], Backslash: [43, 220], Comma: [51, 188], Period: [52, 190], Slash: [53, 191], ShiftRight: [54, 16],
  NumpadMultiply: [55, 106], AltLeft: [56, 18], Space: [57, 32], CapsLock: [58, 20], NumLock: [69, 144], ScrollLock: [70, 145], Numpad7: [71, 103], Numpad8: [72, 104], Numpad9: [73, 105], NumpadSubtract: [74, 109], Numpad4: [75, 100], Numpad5: [76, 101], Numpad6: [77, 102], NumpadAdd: [78, 107],
  Numpad1: [79, 97], Numpad2: [80, 98], Numpad3: [81, 99], Numpad0: [82, 96], NumpadDecimal: [83, 110], F11: [87, 122], F12: [88, 123], NumpadEnter: [156, 13], ControlRight: [157, 17], NumpadDivide: [181, 111], AltRight: [184, 18], Home: [199, 36], ArrowUp: [200, 38], PageUp: [201, 33],
  ArrowLeft: [203, 37], ArrowRight: [205, 39], End: [207, 35], ArrowDown: [208, 40], PageDown: [209, 34], Insert: [210, 45], Delete: [211, 46] };
"QWERTYUIOP".split("").forEach((c, i) => KEYS["Key" + c] = [16 + i, c.charCodeAt(0)]); "ASDFGHJKL".split("").forEach((c, i) => KEYS["Key" + c] = [30 + i, c.charCodeAt(0)]); "ZXCVBNM".split("").forEach((c, i) => KEYS["Key" + c] = [44 + i, c.charCodeAt(0)]);
for (let i = 1; i <= 10; i++) KEYS["F" + i] = [58 + i, 111 + i];
/* a controller presses keys and mouse buttons, the same ones as on an iPhone (ios/TouchController.m, sendKeys:) */
const PAD = ["Space", "Escape", 1, 3, "ShiftLeft", "Space", "KeyS", "KeyW", "Tab", "Enter", "Numpad5", "Numpad0", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"];
let padHeld = new Set();
function pad() {
  const now = new Set();
  for (const g of navigator.getGamepads()) if (g?.connected && g.mapping === "standard") {
    g.buttons.forEach((b, i) => { if (PAD[i] && (b.pressed || b.value > 0.3)) now.add(PAD[i]); });
    const [lx, ly, rx, ry] = g.axes, far = 0.3; if (lx < -far) now.add("KeyA"); if (lx > far) now.add("KeyD"); if (ly < -far) now.add("KeyW"); if (ly > far) now.add("KeyS");
    if (rx < -far) now.add("Numpad4"); if (rx > far) now.add("Numpad6"); if (ry < -far) now.add("Numpad8"); if (ry > far) now.add("Numpad2");
  }
  const send = (k, down) => { if (typeof k === "number") game._host_mouse(k + (down ? 0 : 1), -1, -1); else game._host_key(KEYS[k][1], KEYS[k][0], down ? 1 : 0, 0); };
  for (const k of padHeld) if (!now.has(k)) send(k, false); for (const k of now) if (!padHeld.has(k)) send(k, true); padHeld = now;
}
function input(screen, wants) {
  const key = (e, down) => {
    const k = KEYS[e.code]; if (!k || e.metaKey) return; e.preventDefault();
    const ch = !down ? 0 : e.key.length === 1 && !e.ctrlKey && !e.altKey ? e.key.charCodeAt(0) : { Enter: 13, Backspace: 8, Tab: 9, Escape: 27 }[e.key] || 0; game._host_key(k[1], k[0], down ? 1 : 0, ch);
  };
  addEventListener("keydown", e => key(e, true)); addEventListener("keyup", e => key(e, false)); addEventListener("blur", () => game._host_release_all());
  const locked = () => document.pointerLockElement === screen;
  const spot = e => { const b = screen.getBoundingClientRect(), s = Math.min(b.width / screen.width, b.height / screen.height); return [(e.clientX - b.left - (b.width - screen.width * s) / 2) / s, (e.clientY - b.top - (b.height - screen.height * s) / 2) / s].map((v, i) => Math.max(0, Math.min(v, (i ? screen.height : screen.width) - 1))); };
  screen.addEventListener("pointermove", e => { if (locked()) game._host_turn(e.movementX, e.movementY); else game._host_mouse(0, ...spot(e)); });
  const button = (e, down) => { const b = e.button === 0 ? 1 : e.button === 2 ? 3 : 0; if (!b) return; e.preventDefault(); const p = locked() ? [-1, -1] : spot(e); game._host_mouse(b + (down ? 0 : 1), ...p); };
  screen.addEventListener("pointerdown", e => { screen.focus(); if (wants() && !locked()) screen.requestPointerLock()?.catch?.(() => {}); if (!locked()) screen.setPointerCapture(e.pointerId); button(e, true); });
  screen.addEventListener("pointerup", e => button(e, false)); screen.addEventListener("contextmenu", e => e.preventDefault());
  screen.addEventListener("wheel", e => { e.preventDefault(); game._host_wheel(-Math.sign(e.deltaY) * 120); }, { passive: false });
}

$("zip").onclick = () => $("zipfile").click(); $("folder").onclick = () => $("dirfiles").click();
$("zipfile").onchange = e => e.target.files[0] && bring(() => unzip(e.target.files[0]));
$("dirfiles").onchange = e => e.target.files.length && bring(async () => [...e.target.files].map(f => ({ path: f.webkitRelativePath, size: f.size, stream: async () => f.stream() })));
$("play").onclick = () => play().catch(e => { console.error(e); panel("It did not start", e.message); }); $("forget").onclick = async () => { if (confirm("Remove the game and your saved games from this browser?")) { await forget(); ask(); } };
/* in full screen the game gets Escape too (hold it to leave), and keys such as Ctrl+W that are the browser's elsewhere */
$("full").onclick = async () => { await $("stage").requestFullscreen(); navigator.keyboard?.lock?.().catch(() => {}); $("screen").focus(); };
$("log").onclick = () => { const a = document.createElement("a"); a.href = URL.createObjectURL(new Blob([lines.join("\n")], { type: "text/plain" })); a.download = "transplant-log.txt"; a.click(); };
(async () => {
  info = await (await fetch("game.json")).json(); $("name").textContent = document.title = info.name;
  if (!self.crossOriginIsolated) return panel("The page cannot run here", "Its server has to send the Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy headers. tools/serve_web.py does.");
  const f = await have(); if (f) ready(f); else ask();
})().catch(e => panel("The page did not load", e.message));
