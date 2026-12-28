// SPDX-License-Identifier: AGPL-3.0-or-later
// Takes the logs that consoles send ("Share logs", ps4/ui/report.c) and puts each into a file of a GitHub repository.
// It is here for one reason: the key to that repository stays with it, and is not in a package that anyone can open.
// It keeps nothing itself. An address is used only to count how often it asks, and is not written anywhere.
const MOST = 200 * 1024;
const BEGINS = /^Dcord PS4 report 1\nversion: [\x20-\x7e]{1,80}\nconsole: [\x20-\x7e]{1,80}\n== [\w.-]+\n/;
// The console has taken these out already. Whoever sends them anyway is not Dcord, or a Dcord with a mistake: refused.
const PRIVATE = /[^\n\x20-\x7e]|\d{15}|:\/\/|(?<![\d.])(?:\d{1,3}\.){3}\d{1,3}(?![\d.])/;

const say = (status, text) => new Response(text + "\n", { status });

async function keep(text, env) {
  const now = new Date().toISOString(); // 2026-12-28T17:01:02.345Z
  const name = `reports/${now.slice(0, 10)}/${now.slice(11, 19).replaceAll(":", "")}-${crypto.randomUUID().slice(0, 8)}.txt`;
  for (let left = 3; left > 0; left--) {
    const answer = await fetch(`https://api.github.com/repos/${env.REPO}/contents/${name}`, {
      method: "PUT",
      headers: {
        authorization: `Bearer ${env.GITHUB_TOKEN}`,
        accept: "application/vnd.github+json",
        "x-github-api-version": "2022-11-28",
        "user-agent": "dcord-reports",
      },
      body: JSON.stringify({ message: text.split("\n", 3).slice(1).join(", "), content: btoa(text) }),
    });
    if (answer.status === 201) return true;
    if (answer.status !== 409) return console.error(`GitHub: ${answer.status}`), false; // 409: two at the same moment
  }
  return false;
}

export default {
  async fetch(request, env) {
    if (new URL(request.url).pathname !== "/v1/report") return say(404, "nothing here");
    if (request.method !== "PUT") return say(405, "PUT");
    const size = Number(request.headers.get("content-length"));
    if (!(size > 0 && size <= MOST)) return say(413, "too large");
    const mine = await env.EACH.limit({ key: request.headers.get("cf-connecting-ip") ?? "" });
    const all = mine.success && (await env.ALL.limit({ key: "all" }));
    if (!all.success) return say(429, "too often");
    const text = await request.text();
    if (text.length > MOST || !BEGINS.test(text) || PRIVATE.test(text)) return say(400, "not a report");
    return (await keep(text, env)) ? say(201, "thank you") : say(502, "not kept");
  },
};
