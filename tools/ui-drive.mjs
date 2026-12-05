// Drives the running app's page over the Chrome DevTools Protocol. Used to
// check the UI without a person clicking: WebView2 exposes CDP when started
// with WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=--remote-debugging-port=<port>.
//
//   node tools/ui-drive.mjs 9223 "document.querySelectorAll('.quant').length"
//   node tools/ui-drive.mjs 9223 --cdp '{"method":"Input.dispatchDragEvent","params":{...}}'
const port = process.argv[2] || "9223";
const cdpFlag = process.argv.indexOf("--cdp");
const fileFlag = process.argv.indexOf("--cdp-file");
const cdpRaw = cdpFlag >= 0 ? process.argv[cdpFlag + 1]
             : fileFlag >= 0 ? (await import("node:fs")).readFileSync(process.argv[fileFlag + 1], "utf8")
             : null;
const expr = cdpFlag >= 0 || fileFlag >= 0 ? null : (process.argv[3] || "1");

const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
const page = list.find((t) => t.type === "page");
if (!page) {
  console.error("no page target", JSON.stringify(list));
  process.exit(1);
}

const ws = new WebSocket(page.webSocketDebuggerUrl);
await new Promise((res, rej) => {
  ws.onopen = res;
  ws.onerror = () => rej(new Error("ws error"));
});

const payload = cdpRaw
  ? JSON.parse(cdpRaw)
  : { method: "Runtime.evaluate", params: { expression: expr, returnByValue: true, awaitPromise: true } };

const result = await new Promise((resolve, reject) => {
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id === 1) resolve(msg);
  };
  ws.send(JSON.stringify({ id: 1, ...payload }));
  setTimeout(() => reject(new Error("timeout")), 15000);
});

ws.close();

if (result.error) {
  console.error(JSON.stringify(result.error, null, 1));
  process.exit(1);
}
if (result.result?.exceptionDetails) {
  console.error(JSON.stringify(result.result.exceptionDetails, null, 1));
  process.exit(1);
}
console.log(JSON.stringify(result.result?.result?.value ?? result.result ?? "ok", null, 1));
