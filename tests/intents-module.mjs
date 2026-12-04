// intents_module delivers evm.transactions.send to this app's backend, eth_wallet_ui_backend.
// The fixture app eth_wallet_intent_probe (tests/fixtures/intent-probe) asks for it from its own
// backend; the chooser offers the wallet, the person picks it, and the probe reads the answer.
// ui-tests open the probe beside this app with --intents-attention immediate (see flake.nix), so
// a request opens without a click. A test profile holds no account, so the wallet refuses the
// send as busy, with why, and puts nothing on screen. intents_module passes `failed` for a code
// it does not know, and a refusal's data not at all, so the wallet's word and its reason are
// read from its log line. Run with `nix run .#ui-tests`.
import { readdirSync, readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const root = process.env.LOGOS_QT_MCP || new URL("../result-mcp", import.meta.url).pathname;
const { test, run } = await import(resolve(root, "test-framework/framework.mjs"));

const APP = "eth_wallet_ui";

function sessionLog() {
  const logs = join(process.env.BASECAMP_TEST_USER_DIR, "logs");
  const file = readdirSync(logs).filter((f) => /^basecamp_.*\.log$/.test(f)).sort().pop();
  if (!file) throw new Error(`no session log in ${logs}`);
  return readFileSync(join(logs, file), "utf8");
}

// Evaluated in the context of the object, so the ids of its file resolve.
async function evalOn(app, objectName, expression) {
  const match = ((await app.findByProperty("objectName", objectName)).matches ?? [])[0];
  if (!match) throw new Error(`no ${objectName}`);
  const res = await app.inspector.send("evaluate", { objectId: match.id, expression });
  if (res.error) throw new Error(res.error);
  return res.result;
}
const probe = (app, expression) => evalOn(app, "probe.root", expression);

// The probe asks; the chooser offers the wallet, and it is picked; the probe's answer.
async function ask(app, intent, params) {
  await probe(app, `backend.ask(${JSON.stringify(intent)}, ${JSON.stringify(JSON.stringify(params))})`);
  // From the chooser's Open button: an item inside its file, where the file's ids resolve.
  await app.waitFor(async () => {
    const shown = await evalOn(app, "intentChooserConfirm",
      `JSON.stringify({ visible: root.visible, intent: d.intentName, offered: d.providers.map(function (p) { return p.moduleName }) })`);
    const s = JSON.parse(shown);
    if (!s.visible || s.intent !== intent || !s.offered.includes(APP))
      throw new Error(`${shown}; the probe: ${await probe(app, "backend.outcome")}`);
  }, { timeout: 20000, interval: 250, description: `the chooser for ${intent} offering the wallet` });
  await evalOn(app, "intentChooserConfirm", `d.answer("${APP}")`);
  let outcome = "";
  await app.waitFor(async () => {
    outcome = await probe(app, "backend.outcome");
    if (outcome === "asking" || outcome === "waiting") throw new Error(outcome);
  }, { timeout: 20000, interval: 250, description: `the answer to ${intent}` });
  return { outcome, data: JSON.parse(await probe(app, "backend.data")) };
}

test("intents: the wallet and the probe are up", async (app) => {
  await app.waitFor(async () => {
    if (await evalOn(app, "ethWalletRoot", "root.ready") !== true) throw new Error("the wallet");
    if (await probe(app, "ready") !== true) throw new Error("the probe");
  }, { timeout: 60000, interval: 500, description: "both views and their backends" });
});

test("intents: evm.transactions.send reaches the wallet's backend, which refuses it as busy with no account", async (app) => {
  const { outcome, data } = await ask(app, "evm.transactions.send", {
    purpose: "Probe a send",
    calls: [{ to: "0x68b3465833fb72A70ecDF485E0e4C7bD8665Fc45", value: "0", label: "Probe" }],
  });
  if (outcome !== "error: failed") throw new Error(`the probe got ${outcome} ${JSON.stringify(data)}`);
  const log = sessionLog();
  const said = log.split("\n").find((l) => l.includes(`${APP}: evm.transactions.send from eth_wallet_intent_probe`));
  if (!said || !said.includes("refused: busy") || !said.includes("no account"))
    throw new Error(`the backend did not say it refused evm.transactions.send as busy, and why: ${said}`);
  const dropped = log.split("\n").find((l) => l.includes(`dropped a response from ${APP}_backend`));
  if (dropped) throw new Error(dropped);
  if (await evalOn(app, "ethWalletRoot", "root.intentSendOpen") !== false)
    throw new Error("a review opened for a send the wallet refused");
});

run();
