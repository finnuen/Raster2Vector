// UI logic. The page never touches the model itself: it sends commands and
// renders the events that come back.

const $ = (id) => document.getElementById(id);

const el = {
  app: $("app"),
  split: $("split"),
  ver: $("ver"),
  gpuName: $("gpu-name"),
  gpuDot: $("gpu-dot"),
  modelName: $("model-name"),
  modelDot: $("model-dot"),
  btnGpu: $("btn-gpu"),
  btnModel: $("btn-model"),
  btnDownload: $("btn-download"),
  downloadLabel: $("download-label"),
  btnUpdate: $("btn-update"),
  updateLabel: $("update-label"),
  btnCollapse: $("btn-collapse"),
  btnChoose: $("btn-choose"),
  drop: $("drop"),
  dropHint: $("drop-hint"),
  preview: $("preview"),
  imageMeta: $("image-meta"),
  btnStart: $("btn-start"),
  btnStop: $("btn-stop"),
  stage: $("stage"),
  art: $("art"),
  placeholder: $("placeholder"),
  source: $("source"),
  btnSource: $("btn-source"),
  btnSave: $("btn-save"),
  stats: $("stats"),
  status: $("status"),
  spinner: $("spinner"),
  fill: $("fill"),
  sheet: $("sheet"),
  sheetClose: $("sheet-close"),
  sheetDone: $("btn-sheet-done"),
  projector: $("projector"),
  quants: $("quants"),
  ctxChips: $("ctx-chips"),
  ctxHint: $("ctx-hint"),
  cpuToggle: $("cpu-toggle"),
  cpuHint: $("cpu-hint"),
  btnAdd: $("btn-add"),
  btnFolders: $("btn-folders"),
  btnRepo: $("btn-repo"),
  toasts: $("toasts"),
};

const ctxOptions = [32768, 16384, 8192, 4096];

// Can this machine run the selected quant at all? In GPU mode the answer comes
// from the fit arithmetic the server already did, not from "a GPU exists":
// a 6 GB card has a GPU but cannot hold the model's image encoder.
function selectedFits(s) {
  if (!s) return false;
  const q = (s.quants || []).find((x) => x.selected) || (s.extra || []).find((x) => x.selected);
  if (q) return !!q.fits;
  return (s.quants || []).some((x) => x.fits);
}

function runnable(s) {
  return !!s && (!!s.gpu.cpu_mode || selectedFits(s));
}

const model = {
  state: null,
  image: null,
  text: "",
  drawing: false,
  dirty: false,
  lastRender: 0,
  download: null, // { file, got, total }
};

const send = (obj) => window.chrome.webview.postMessage(JSON.stringify(obj));

// The newest release the launch check (or a manual check) found.
const update = { url: "" };

function gb(n) {
  if (!n) return "0";
  return (n / 1073741824).toFixed(n >= 10737418240 ? 0 : 1) + " GB";
}

function shortCtx(n) {
  return n >= 1024 ? Math.round(n / 1024) + "k" : String(n);
}

function toast(text, kind = "info") {
  const div = document.createElement("div");
  div.className = "toast " + kind;
  div.textContent = text;
  el.toasts.appendChild(div);
  setTimeout(() => {
    div.style.transition = "opacity .25s";
    div.style.opacity = "0";
    setTimeout(() => div.remove(), 260);
  }, kind === "error" ? 6000 : 3200);
}

// ---------------------------------------------------------------- rendering

function renderState() {
  const s = model.state;
  if (!s) return;

  el.ver.textContent = "v" + s.version;

  // GPU chip
  const budget = s.gpu.usable ? gb(s.gpu.usable) : "";
  const cpu = s.gpu.cpu_mode;
  el.gpuName.textContent = cpu
    ? "CPU mode · slow"
    : s.gpu.ok
      ? (s.gpu.name.length > 26 ? s.gpu.name.slice(0, 25) + "…" : s.gpu.name) + (budget ? " · " + budget : "")
      : "no GPU";
  el.gpuDot.className = "dot " + (cpu ? "warn" : s.gpu.usable_now && s.gpu.ok ? "on" : "off");
  el.btnGpu.title = cpu
    ? "Drawing on the CPU. About ten times slower than the GPU."
    : s.gpu.ok
      ? `${s.gpu.name}\nVRAM ${gb(s.gpu.dedicated)}\nUsable by this app ${budget}${s.gpu.usable_now ? "" : "\nThis GPU cannot hold the model's image encoder."}`
      : s.gpu.error;

  // model chip
  const ready = !!s.model && s.projector.have;
  const label = s.quant || (s.model ? s.model.split("\\").pop() : "no model");
  el.modelName.textContent = label;
  el.modelDot.className = "dot " + (ready ? "on" : "warn");

  // ctx chips
  if (el.ctxChips.childElementCount === 0) {
    const mk = (label, value) => {
      const b = document.createElement("button");
      b.className = "chip-btn";
      b.textContent = label;
      b.dataset.ctx = value;
      b.onclick = () => send({ cmd: "setCtx", n: value });
      el.ctxChips.appendChild(b);
    };
    mk("auto", 0);
    for (const c of ctxOptions) mk(shortCtx(c), c);
  }
  for (const b of el.ctxChips.children) {
    const v = Number(b.dataset.ctx);
    b.classList.toggle("sel", v === s.ctx_pref);
    if (v === 0) {
      b.disabled = false;
      b.title = "largest context that fits the selected quant";
    } else {
      const fit = (s.ctx_fit || []).find((c) => c.n === v);
      const ok = !fit || fit.fits;
      b.disabled = !ok;
      b.title = ok ? `${shortCtx(v)} tokens` : `${shortCtx(v)} does not fit the selected quant on this GPU`;
    }
  }
  el.ctxHint.textContent =
    s.ctx_pref === 0 ? `largest that fits: ${shortCtx(s.ctx)}` : `${shortCtx(s.ctx)} tokens`;

  renderProjector();
  renderQuants();

  const canRun = runnable(s);
  el.btnStart.disabled = model.drawing || !ready || !model.image || !canRun;

  el.cpuToggle.classList.toggle("sel", !!s.gpu.cpu_mode);
  el.cpuHint.textContent = s.gpu.cpu_mode
    ? "draws on the CPU — about ten times slower"
    : canRun
      ? "the GPU can hold the selected quant"
      : "this GPU cannot hold the model's image encoder";
}

function renderProjector() {
  const s = model.state;
  const p = s.projector;
  el.projector.innerHTML = "";

  const text = document.createElement("div");
  text.className = "ptext";
  text.innerHTML = p.have
    ? `Vision projector <small>${p.path.split("\\").pop()} · ${gb(p.bytes)}</small>`
    : `Vision projector <small>required · ${gb(p.bytes)} — the text model cannot see an image without it</small>`;
  el.projector.appendChild(text);

  const act = document.createElement("div");
  act.className = "act";

  if (p.have) {
    const tag = document.createElement("span");
    tag.className = "tag ok";
    tag.textContent = "ready";
    act.appendChild(tag);
  } else {
    const dl = document.createElement("button");
    dl.className = "primary";
    dl.textContent = model.download && model.download.file === "mmproj-Unlimited-SVG-BF16.gguf"
      ? pctText()
      : "Download";
    dl.onclick = () => {
      if (model.download) return;
      send({ cmd: "download", file: "mmproj-Unlimited-SVG-BF16.gguf", bytes: p.bytes });
    };
    act.appendChild(dl);
  }
  el.projector.appendChild(act);
}

function pctText() {
  const d = model.download;
  if (!d) return "Working…";
  if (!d.total) return gb(d.got);
  return Math.floor((d.got / d.total) * 100) + "%";
}

// "Unlimited-SVG-IQ4_XS.gguf" -> "IQ4_XS"
function shortFile(file) {
  return String(file).replace(/^Unlimited-SVG-/, "").replace(/^mmproj-Unlimited-SVG-/, "projector ").replace(/\.gguf$/, "");
}

function renderQuants() {
  const s = model.state;
  el.quants.innerHTML = "";

  for (const q of s.quants) {
    const li = document.createElement("li");
    li.className = "quant";
    if (q.selected) li.classList.add("sel");
    if (!q.fits) li.classList.add("off");

    const id = document.createElement("div");
    id.className = "id";
    id.textContent = q.id;

    const size = document.createElement("div");
    size.className = "size";
    size.textContent = gb(q.bytes);

    const note = document.createElement("div");
    note.className = "note";
    note.textContent = s.gpu.cpu_mode
      ? `${q.note} · runs on the CPU`
      : q.fits
        ? `${q.note} · needs ${gb(q.need + 320 * 1024 * 1024)}`
        : `${q.note} · needs ${gb(q.need + 320 * 1024 * 1024)} — too big for this GPU`;

    const act = document.createElement("div");
    act.className = "act";

    if (!q.fits) {
      const tag = document.createElement("span");
      tag.className = "tag no";
      tag.textContent = "won't fit";
      act.appendChild(tag);
    } else if (q.have) {
      const tag = document.createElement("span");
      tag.className = "tag " + (q.selected ? "ok" : "");
      tag.textContent = q.selected ? "selected" : "use";
      act.appendChild(tag);
      li.onclick = () => send({ cmd: "setQuant", id: q.id });
    } else {
      const dl = document.createElement("button");
      dl.className = "ghost small";
      dl.textContent = model.download && model.download.file === q.file ? pctText() : "Download";
      dl.onclick = (e) => {
        e.stopPropagation();
        if (model.download) return;
        send({ cmd: "download", file: q.file, bytes: q.bytes });
      };
      act.appendChild(dl);
    }

    li.append(id, size, note, act);
    el.quants.appendChild(li);
  }

  for (const m of s.extra) {
    const li = document.createElement("li");
    li.className = "quant";
    if (!m.fits) li.classList.add("off");
    if (m.selected) li.classList.add("sel");

    const id = document.createElement("div");
    id.className = "id";
    id.textContent = "custom";

    const size = document.createElement("div");
    size.className = "size";
    size.textContent = gb(m.bytes);

    const note = document.createElement("div");
    note.className = "note";
    note.textContent = m.label;

    const act = document.createElement("div");
    act.className = "act";
    const tag = document.createElement("span");
    tag.className = "tag " + (m.fits ? (m.selected ? "ok" : "") : "no");
    tag.textContent = m.fits ? (m.selected ? "selected" : "use") : "won't fit";
    act.appendChild(tag);

    if (m.fits) li.onclick = () => send({ cmd: "setModel", path: m.path });
    li.append(id, size, note, act);
    el.quants.appendChild(li);
  }
}

function renderArt() {
  model.dirty = false;
  if (!model.text) {
    el.stage.classList.remove("filled");
    el.art.innerHTML = "";
    return;
  }

  const start = model.text.indexOf("<svg");
  if (start < 0) {
    el.stats.textContent = `${model.text.length.toLocaleString()} chars`;
    return;
  }

  let svg = model.text.slice(start);
  const close = svg.indexOf("</svg>");
  if (close >= 0) svg = svg.slice(0, close + 6);

  // A partially received drawing is re-parsed whole on each frame. The browser
  // closes whatever is still open, which is what makes the preview live.
  el.art.innerHTML = svg;
  el.stage.classList.add("filled");
  el.stats.textContent = `${svg.length.toLocaleString()} chars`;
}

function tick(now) {
  if (model.dirty && now - model.lastRender > 90) {
    model.lastRender = now;
    renderArt();
  }
  requestAnimationFrame(tick);
}
requestAnimationFrame(tick);

// ---------------------------------------------------------------- sheet

function openSheet() {
  el.sheet.hidden = false;
}
function closeSheet() {
  el.sheet.hidden = true;
}

// ---------------------------------------------------------------- events

function onEvent(ev) {
  switch (ev.ev) {
    case "state":
      model.state = ev;
      renderState();
      if (ev.collapsed !== undefined) {
        el.split.classList.toggle("collapsed", ev.collapsed);
        el.btnCollapse.textContent = ev.collapsed ? "⟩" : "⟨";
      }
      if (ev.downloading) {
        el.btnDownload.hidden = false;
        if (!model.download) el.downloadLabel.textContent = shortFile(ev.download);
      } else if (!model.download) {
        el.btnDownload.hidden = true;
      }
      break;

    case "image":
      model.image = ev;
      el.preview.src = ev.url;
      el.drop.classList.add("has-image");
      el.imageMeta.textContent = ev.name + " · " + ev.path;
      el.btnStart.disabled = !runnable(model.state) || model.drawing;
      break;

    case "piece":
      model.text += ev.text;
      model.dirty = true;
      if (!model.drawing) {
        model.drawing = true;
        el.btnStop.hidden = false;
        el.btnStart.disabled = true;
        el.spinner.hidden = false;
        el.fill.classList.add("indeterminate");
        el.fill.style.width = "";
        el.source.textContent = "";
        el.stage.classList.remove("filled");
        el.art.innerHTML = "";
      }
      if (!el.source.hidden) el.source.textContent = model.text;
      break;

    case "stage":
      el.status.textContent = ev.text;
      el.spinner.hidden = false;
      el.fill.classList.add("indeterminate");
      break;

    case "done": {
      model.drawing = false;
      el.btnStop.hidden = true;
      el.spinner.hidden = true;
      el.fill.classList.remove("indeterminate");
      el.fill.style.width = "100%";

      if (ev.cancelled) {
        el.status.textContent = `Stopped · kept ${ev.tokens.toLocaleString()} tokens`;
      } else if (ev.ok) {
        const draw = Math.max(0, (ev.ms - (ev.prefill_ms || 0)) / 1000);
        el.status.textContent = `Done · ${ev.tokens.toLocaleString()} tokens · ${(ev.ms / 1000).toFixed(0)} s`;
        el.status.title = `image ${((ev.prefill_ms || 0) / 1000).toFixed(0)} s + drawing ${draw.toFixed(0)} s`;
        el.fill.style.width = "100%";
      } else {
        el.status.textContent = "Failed";
        el.fill.style.width = "0%";
        toast(ev.error, "error");
      }
      renderArt();
      if (model.state) renderState();
      break;
    }

    case "progress":
      model.download = { file: ev.file, got: ev.got, total: ev.total };
      el.btnDownload.hidden = false;
      el.downloadLabel.textContent = shortFile(ev.file) + " · " + pctText();
      renderProjector();
      renderQuants();
      break;

    case "downloaded":
      model.download = null;
      el.btnDownload.hidden = true;
      if (ev.ok) toast("Download finished.", "ok");
      else if (!ev.cancelled) toast(ev.error, "error");
      break;

    case "sizes":
      toast("Sizes re-checked.", "ok");
      break;

    case "needModel":
      openSheet();
      break;

    case "update":
      update.url = ev.url;
      el.updateLabel.textContent = `Update ${ev.latest}`;
      el.btnUpdate.hidden = false;
      toast(`Version ${ev.latest} is available — this is ${(model.state && model.state.version) || ""}.`);
      break;

    case "toast":
      toast(ev.text, ev.kind);
      break;
  }
}

window.chrome.webview.addEventListener("message", (e) => onEvent(e.data));

// ---------------------------------------------------------------- actions

el.btnChoose.onclick = () => send({ cmd: "chooseImage" });
el.drop.onclick = () => send({ cmd: "chooseImage" });
el.btnModel.onclick = () => openSheet();
el.btnGpu.onclick = () => openSheet();
el.btnDownload.onclick = () => openSheet();
el.btnUpdate.onclick = () => {
  if (update.url) send({ cmd: "openUrl", url: update.url });
};
el.ver.onclick = () => send({ cmd: "checkUpdate" });
el.cpuToggle.onclick = () => {
  const s = model.state;
  if (!s) return;
  send({ cmd: "setCpuMode", on: !s.gpu.cpu_mode });
};
el.sheetClose.onclick = closeSheet;
el.sheetDone.onclick = closeSheet;
el.btnAdd.onclick = () => send({ cmd: "addModel" });
el.btnFolders.onclick = () => send({ cmd: "openModels" });
el.btnRepo.onclick = () => send({ cmd: "openRepo" });

el.btnStart.onclick = () => {
  const s = model.state;
  if (!s) return;
  if (!s.model || !s.projector.have) { openSheet(); return; }
  if (!runnable(s)) { toast("This GPU cannot hold the image encoder - switch on CPU mode in the Model sheet.", "error"); openSheet(); return; }

  model.text = "";
  model.dirty = true;
  model.drawing = true;
  el.stage.classList.remove("filled");
  el.art.innerHTML = "";
  el.source.textContent = "";
  el.btnStart.disabled = true;
  el.btnStop.hidden = false;
  el.spinner.hidden = false;
  el.fill.classList.add("indeterminate");
  el.fill.style.width = "";
  el.status.textContent = "loading model";
  send({ cmd: "start" });
};

el.btnStop.onclick = () => send({ cmd: "stop" });

el.btnSave.onclick = () => {
  if (!model.text) { toast("Nothing has been drawn yet.", "error"); return; }
  let svg = model.text;
  const s = svg.indexOf("<svg");
  if (s >= 0) svg = svg.slice(s);
  const e = svg.indexOf("</svg>");
  if (e >= 0) {
    svg = svg.slice(0, e + 6);
  } else {
    // A run stopped part way through still saves something that opens: close
    // the root element rather than writing truncated markup.
    svg = svg.replace(/\s+$/, "") + "\n</svg>\n";
  }
  send({ cmd: "saveSvg", text: svg });
};

el.btnSource.onclick = () => {
  el.source.hidden = !el.source.hidden;
  el.source.textContent = model.text;
  el.btnSource.textContent = el.source.hidden ? "Source" : "Hide source";
};

el.btnCollapse.onclick = () => {
  const on = !el.split.classList.contains("collapsed");
  el.split.classList.toggle("collapsed", on);
  el.btnCollapse.textContent = on ? "⟩" : "⟨";
  send({ cmd: "setCollapsed", on });
};

document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") {
    if (!el.sheet.hidden) closeSheet();
    else if (model.drawing) send({ cmd: "stop" });
  }
  if (e.key === "Enter" && (e.ctrlKey || e.metaKey)) el.btnStart.click();
  if (e.key.toLowerCase() === "o" && (e.ctrlKey || e.metaKey)) { e.preventDefault(); send({ cmd: "chooseImage" }); }
});

// A dropped file cannot be handed over by path: the page gets a File object
// with no location on disk. It is read here and shipped to the app as base64 in
// chunks, which works no matter what the browser does with the drag itself.
async function handleDrop(file) {
  if (!file) return;
  if (file.size > 64 * 1024 * 1024) {
    toast("That file is larger than 64 MB.", "error");
    return;
  }

  el.status.textContent = `reading ${file.name}…`;

  let bytes;
  try {
    bytes = new Uint8Array(await file.arrayBuffer());
  } catch (e) {
    toast("That file could not be read.", "error");
    return;
  }

  // btoa needs a binary string; 32k at a time keeps the spread call small.
  let binary = "";
  const step = 0x8000;
  for (let i = 0; i < bytes.length; i += step) {
    binary += String.fromCharCode.apply(null, bytes.subarray(i, i + step));
  }
  const b64 = btoa(binary);

  send({ cmd: "dropBegin", name: file.name, size: file.size });
  const chunk = 256 * 1024;
  for (let i = 0; i < b64.length; i += chunk) {
    send({ cmd: "dropChunk", data: b64.slice(i, i + chunk) });
  }
  send({ cmd: "dropEnd" });

  el.status.textContent = "Ready";
}

document.addEventListener("dragover", (e) => {
  e.preventDefault();
  el.drop.classList.add("hot");
});
document.addEventListener("dragleave", () => el.drop.classList.remove("hot"));
document.addEventListener("drop", (e) => {
  e.preventDefault();
  el.drop.classList.remove("hot");
  const files = e.dataTransfer && e.dataTransfer.files;
  handleDrop(files && files[0]);
});

// ---------------------------------------------------------------- diagnostics

function diag(text) {
  try { send({ cmd: "log", text: text }); } catch (e) { /* bridge not there yet */ }
}

window.addEventListener("error", (e) => {
  diag(`js error: ${e.message} at ${e.filename}:${e.lineno}`);
});

window.addEventListener("unhandledrejection", (e) => {
  diag("js rejection: " + (e.reason && e.reason.message ? e.reason.message : String(e.reason)));
});

diag(`viewport ${window.innerWidth}x${window.innerHeight} dpr=${window.devicePixelRatio}`);

send({ cmd: "ready" });
diag("ready sent");
