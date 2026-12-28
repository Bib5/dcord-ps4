# Where "Share logs" goes

Dcord PS4 can send its own logs to the project once a day, if its user turns on **Settings → Privacy → Share logs**. [`ps4/ui/report.c`](../../ps4/ui/report.c) chooses and cleans the lines; the small program here, a Cloudflare Worker, takes them and puts each report into a file of a private GitHub repository. The key to that repository is only in the Worker. It must never be in the app: anyone can open a package.

To run one of your own:

1. Make a private repository on GitHub, for example `dcord-reports`, with at least one file in it. Write its name into `wrangler.toml`, at `REPO`.
2. On GitHub: Settings → Developer settings → Fine-grained tokens → a new one, **only** for that repository, with **Contents: Read and write** and nothing else.
3. With a free Cloudflare account, in this folder:

   ```bash
   npx wrangler login
   npx wrangler deploy
   npx wrangler secret put GITHUB_TOKEN
   ```

   `login` asks for far more than this needs; `npx wrangler login --scopes account:read user:read workers:write workers_scripts:write` is enough. The last one asks for the token. `deploy` prints the address, like `https://dcord-reports.<your name>.workers.dev`.
4. Build Dcord with `REPORT_URL=https://dcord-reports.<your name>.workers.dev/v1/report`, or write it into `ps4/ui/core.mk`. With an empty one the setting is not in the app at all.

To stop it for everyone: `npx wrangler delete`, or take the token back on GitHub. Dcord then says that the logs could not be sent.

`make test` sends a report made by the console's own code through this Worker, with GitHub played by the test.
