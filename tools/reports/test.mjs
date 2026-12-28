// SPDX-License-Identifier: AGPL-3.0-or-later
// node tools/reports/test.mjs <a report made by ps4/ui/report.c>: the worker, with GitHub played here.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import worker from "./worker.js";

const report = readFileSync(process.argv[2], "latin1");
let asked = [], answers = [], calls = 0;
globalThis.fetch = async (url, options) => (asked.push({ url, ...options }), new Response("{}", { status: answers.shift() ?? 201 }));
console.error = () => {};
const limit = (most) => ({ seen: {}, async limit({ key }) { return { success: (this.seen[key] = (this.seen[key] ?? 0) + 1) <= most }; } });
const env = { REPO: "someone/logs", GITHUB_TOKEN: "the-key", EACH: limit(3), ALL: limit(1000) };
const send = (body, { method = "PUT", path = "/v1/report", from = `10.0.0.${calls++}`, size = body?.length } = {}) =>
  worker.fetch(new Request("https://reports.example" + path, { method, body: method === "GET" ? undefined : body, headers: { "content-length": String(size), "cf-connecting-ip": from } }), env);

// A report made by the console's own code goes in, whole, under a name of its own.
assert.equal((await send(report)).status, 201);
assert.equal((await send(report)).status, 201);
assert.equal(asked.length, 2);
assert.match(asked[0].url, /^https:\/\/api\.github\.com\/repos\/someone\/logs\/contents\/reports\/\d{4}-\d\d-\d\d\/\d{6}-[0-9a-f]{8}\.txt$/);
assert.notEqual(asked[0].url, asked[1].url);
assert.equal(atob(JSON.parse(asked[0].body).content), report);
assert.equal(asked[0].headers.authorization, "Bearer the-key");
assert.ok(!asked[0].body.includes("10.0.0."), "whoever sent it is not written down");

// Two at the same moment: once more. GitHub says no: so do we, and the console tries later.
asked = [], answers = [409, 409, 201];
assert.equal((await send(report)).status, 201);
assert.equal(asked.length, 3);
answers = [403];
assert.equal((await send(report)).status, 502);

// Anything else does not reach GitHub.
asked = [];
const after = (line) => report + line + "\n";
for (const [body, options, status] of [
  ["hello", {}, 400], [report.replace("report 1", "report 2"), {}, 400],
  [after("a friend is 123456789012345678"), {}, 400], [after("from 192.168.1.20"), {}, 400], [after("see https://example.com"), {}, 400], [after("Zo\xeb"), {}, 400],
  [report, { path: "/" }, 404], [report, { method: "POST" }, 405], [undefined, { method: "GET", size: 0 }, 405],
  [report, { size: 300 * 1024 }, 413], [report, { size: "x" }, 413], [report + "x".repeat(300 * 1024), { size: 1000 }, 400],
]) assert.equal((await send(body, options)).status, status, JSON.stringify([String(body).slice(-40), options]));
assert.equal(asked.length, 0);

// One address, over and over; and what it is told does not have the key in it.
for (let i = 0; i < 5; i++) {
  const answer = await send(report, { from: "10.9.9.9" });
  assert.equal(answer.status, i < 3 ? 201 : 429);
  assert.ok(!(await answer.text()).includes("key"));
}
console.log("ok: a report of the console goes in; nothing else does, and nobody can send all day");
