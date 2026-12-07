// The backend runs as the core module eth_wallet_ui_backend ("backend": "module"):
// it is loaded and restricted to this app, it reaches eth_wallet_backend, and the
// view shows what it answers. Run with `nix run .#ui-tests`.
import { readdirSync, readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

const APP = "eth_wallet_ui";
const BACKEND = `${APP}_backend`;

function sessionLog() {
  const logs = join(process.env.BASECAMP_TEST_USER_DIR, "logs");
  const file = readdirSync(logs).filter((f) => /^basecamp_.*\.log$/.test(f)).sort().pop();
  if (!file) throw new Error(`no session log in ${logs}`);
  return readFileSync(join(logs, file), "utf8");
}

// Evaluated in the context of the object, so the view's ids resolve.
async function evalOn(app, objectName, expression) {
  const match = ((await app.findByProperty("objectName", objectName)).matches ?? [])[0];
  if (!match) throw new Error(`no ${objectName}`);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(res.error);
  return res.result;
}

test("backend module: the view shows the backend's answer from eth_wallet_backend", async (app) => {
  let v;
  await app.waitFor(async () => {
    v = await evalOn(app, "ethWalletRoot", "root.backend.networksJson");
    if (!(v && v !== "[]")) throw new Error(`root.backend.networksJson: ${v}`);
  }, { timeout: 60000, interval: 500, description: "the backend to reach eth_wallet_backend" });
});

test("backend module: loaded as a core module, restricted to the app", async () => {
  const log = sessionLog();
  const restricted = log.indexOf(`Restricted ${BACKEND} to ${APP}`);
  const loaded = log.indexOf(`Module loaded: ${BACKEND}`);
  if (restricted < 0) throw new Error("no restriction line in the session log");
  if (loaded < 0) throw new Error("no load line for the backend in the session log");
  if (restricted > loaded) throw new Error("the backend was loaded before its restriction");
});

test("backend module: no ui-host deprecation for the app", async () => {
  const hit = sessionLog().split("\n").find((l) => l.includes("DEPRECATED") && l.includes(APP));
  if (hit) throw new Error(`deprecation logged: ${hit}`);
});

// A review's Confirm waits until the backend's sendSubmitting goes down, which it does at the end
// of every submit, refused ones included: here eth_wallet_backend refuses a send from no account.
// Two at once: one may arrive inside the other's sync send and be refused as busy; both end.
test("backend module: every submit ends with sendSubmitting down, and the review is given back", async (app) => {
  const view = (expression) => evalOn(app, "ethWalletRoot", expression);
  await view(`Qt.createQmlObject('import QtQuick; Item { id: w; objectName: "submitWatch"; property int ups: 0; ` +
             `property int downs: 0; Connections { target: root.backend; function onSendSubmittingChanged() { ` +
             `if (root.backend.sendSubmitting) w.ups++; else w.downs++ } } }', root)`);
  const seen = async () => (await evalOn(app, "submitWatch", "ups + ',' + downs")).split(",").map(Number);
  const request = JSON.stringify(JSON.stringify({ chainId: 11155111, to: "0x1234567890123456789012345678901234567890", amount: "0.01" }));
  for (const calls of [`root.backend.submitSend(${request})`,
                       `root.backend.submitSend(${request}); root.backend.submitSend(${request})`]) {
    const [before] = await seen();
    await view(`sendReview.open(); sendReview.shownError = ""; root.sendSubmittedFrom = "send"; root.sendSubmitting = true; ${calls}`);
    const ended = async () => {
      const [ups, downs] = await seen();
      if (ups <= before || ups !== downs) throw new Error(`sendSubmitting up ${ups}, down ${downs}, before ${before}`);
      if (await view("root.backend.sendSubmitting") !== false) throw new Error("the backend still submitting");
    };
    await app.waitFor(ended, { timeout: 30000, interval: 250, description: "the submits to end" });
    await new Promise((r) => setTimeout(r, 1000));
    await ended();
    if (await view("sendReview.busy") !== false) throw new Error("the review still busy");
    if (await view("root.sendSubmitting") !== false) throw new Error("the view still waiting");
    await view("sendReview.close()");
  }
});

test("backend module: no stopped panel", async (app) => {
  const res = await app.findByProperty("objectName", "appStopped.root");
  const shown = (res.matches ?? []).filter((m) => m.visible !== false);
  if (shown.length) throw new Error("the app's stopped panel is shown");
});

run();
