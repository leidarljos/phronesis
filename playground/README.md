# phronesis playground (WASM)

Browser/Node playground for Cap'n policy checks against the product TCB sources.
The default Meson build leaves it out; `-Dplayground=true` builds and tests it.

**UI system:** [`DESIGN.md`](DESIGN.md), dark forensic-tool chrome synthesized from
[awesome-design-md](https://github.com/VoltAgent/awesome-design-md) patterns
(Linear canvas + accent, Raycast semantic status, Warp mono, Mintlify encyclopedia density).
CSS tokens live in `astro/src/styles/global.css`.


## Multi-pack (product parity)

The WASM evaluator uses the same colon-list / `packs.d` multi-pack host as
product `PHRONESIS_JANET_PACK` and Cap'n `reloadShellPack`:

| MEMFS path | Role |
|------------|------|
| `/policy/shell.janet` | Product entry (shell-check + audio-check) |
| `/policy/seat.janet` | Opt-in seat law (uv and pixi rules) |
| `/policy/lib/*.janet` | Pure helpers for both entries |
| `/policy/packs.d/*.janet` | Optional extra packs (seeded canary) |

Default load: `/policy/shell.janet:/policy/seat.janet:/policy/packs.d`. An
installed library loads `shell.janet` alone, so the playground refuses more: take
`seat.janet` out of the list in Author mode to see the product default. Host
composition is **deny > prompt > allow**. Author mode reloads the full colon list
after MEMFS edits.

## Quick start

Needs `emcc` and **Node 20+** besides what the library needs, see [Build](#build).

```bash
# from this repo root
bash playground/wasm/build.sh
# writes playground/dist-wasm/phronesis-playground.{js,wasm,data}

# 1) Node checks (no browser)
node playground/scripts/wasm-smoke.mjs
# expect: OK checkShell allow code=20

node playground/scripts/wasm-smoke.mjs --expect-trace
# expect: OK checkShell deny code=24 ... spans+shortCircuit

node playground/scripts/parity-node.mjs
# expect: parity OK 15 fixtures

# 2) Web UI (dev server)
cd playground/astro
npm ci
PUBLIC_BASE=/ npm run dev -- --host 127.0.0.1 --port 4321
# open http://127.0.0.1:4321/play
#   1. Click Load evaluator (or Cmd+L / Ctrl+L)
#   2. Leave default curl|sh argv (or pick fixture curl_sh_deny)
#   3. Click Evaluate (Cmd+Enter) for DENY / PolicyReason 24 / token highlights / TRACE steps
#   4. Press ? for the full shortcuts list (chips under the toolbar always show the main chords)
```

Or from repo root: `pixi run playground-dev` (runs `npm ci` + `astro dev` under
`playground/astro`; set `PUBLIC_BASE=/` if asset paths look wrong).

### JavaScript quality (Astro / TypeScript)

Meson does not build or check the playground UI. **Biome** (lint + format) and
**`tsc --noEmit`** cover `playground/astro` + `playground/scripts`:

```bash
# from this repo root
cd playground/astro && npm ci && npm run check
# or: pixi run playground-check
```

| Command | What |
|---------|------|
| `npm run lint` | Biome check (TS/TSX + Node scripts) |
| `npm run lint:fix` | Biome write fixes |
| `npm run typecheck` | `tsc --noEmit` (strict) |
| `npm run check` | lint + typecheck |

CI job `playground` runs `npm run check`. Astro `.astro` pages are out of Biome's
TypeScript scope (frontmatter false positives); `tsc` covers the island components.

### Static site (Pages-shaped, optional)

```bash
# from this repo root
PUBLIC_BASE=/phronesis/ bash playground/scripts/build-site.sh
python3 -m http.server 8765 --directory playground/astro/dist
# if base is /phronesis/, serve a parent dir that contains phronesis/ as
# the dist tree, or use PUBLIC_BASE=/ for a root-relative static preview:
PUBLIC_BASE=/ bash playground/scripts/build-site.sh
python3 -m http.server 8765 --directory playground/astro/dist
# open http://127.0.0.1:8765/play/
```

## Build

```bash
meson setup build -Dplayground=true -Dplayground_trace=true
meson compile -C build
meson test -C build --print-errorlogs
```

`wasm/meson.build` compiles the library's own source list, the same generated
schema code, both wraps and the Janet amalgamation with `emcc`, next to the native
targets, and packs the MEMFS files. The page and the library cannot differ in their
sources.

| Option (default `false`) | Effect |
|--------------------------|--------|
| `playground` | `build/playground/wasm/phronesis-playground.{js,wasm,data}`; tests `playground_smoke`, `playground_parity`, `playground_no_trace` |
| `playground_trace` | Compiles the TRACE ring in (`-DPHRONESIS_TRACE=1`) and packs `wasm/trace-spans.janet`, which marks the argv words a refusal turned on; test `playground_trace` in place of `playground_no_trace` |

`playground_trace` without `playground` is an error. With `playground` the build
takes c-capnproto from the wrap even when pkg-config has one, because it compiles
those sources for wasm32. The library itself never gets the TRACE ring;
`scripts/check_shared_link.sh` checks that.

`playground/wasm/build.sh` runs this build in `build-playground/` with both options
and copies the files to `playground/dist-wasm/` (not tracked), where the site and the
Node scripts look for them. `PHRONESIS_PLAYGROUND_DIST` names another directory for
the scripts.

`emcc` has to be on `PATH`. CI uses emsdk 4.0.9:

```bash
git clone https://github.com/emscripten-core/emsdk.git
emsdk/emsdk install 4.0.9
emsdk/emsdk activate 4.0.9
source emsdk/emsdk_env.sh
```

### Smoke

```bash
node playground/scripts/wasm-smoke.mjs
# stdout: OK checkShell allow code=20

node playground/scripts/wasm-smoke.mjs --expect-trace
# stdout: OK checkShell deny code=24 trace_events=N spans+shortCircuit
#         OK trace ring: last 64 events, 8 spans, text survives
```

Smoke flow (default):

1. Dynamic `import()` of the MODULARIZE ES module.
2. `pd_supervisor_open("/pd-state", "/pd-runtime")` (runtime is **not** under `/tmp`).
3. Agent workspace `/ws` from seeded slot file (no `fork`/`start`).
4. Cap'n `ShellCheck` fixture: `["uv","run","--script","ok.py"]`, cwd `/ws`.
5. Expect `Decision.allow` (1) and `PolicyReason.shellExecAllow` (20).
6. No built file contains the path of the checkout.

`--expect-trace` uses `shell_check_curl_sh.bin` (`curl URL | sh`), expects deny
code 24, and asserts the TRACE events of the refusal: the rule with the argv words it
turned on, and the pack whose answer ended the check. It then loads a pack that
records more events than the ring buffer stores. `--expect-no-trace` asserts that the module
has no ring.

### Fixture catalog + parity

JSON fixtures under `playground/fixtures/{shell,path,seat,risk}/` mirror
cmocka cases (`test_shell_pack`, path/seat/risk policy). Schema:
`playground/fixtures/schema.json`. Cap'n request bytes are built by
`playground/scripts/capnp-encode.mjs`. A fixture with a golden `bin` also runs the
bytes the C library wrote for the same request.

```bash
node playground/scripts/parity-node.mjs   # or: pixi run playground-parity
# stdout: parity OK N fixtures
```

Parity fails the process if any fixture's `decision`+`code` drifts. The Meson test
`playground_parity` is the same script, and CI job `playground` runs it.

### MEMFS layout (preload root `/`)

| Path | Purpose |
|------|---------|
| `/policy/shell.janet`, `/policy/seat.janet`, `/policy/lib/*.janet` | The packs as they are installed |
| `/policy/packs.d/extra-canary.janet` | Extra pack, from `wasm/seed/` |
| `/ws/ok.py`, `/ws/bare.py` | Script with and without PEP 723 for path probes |
| `/pd-state/...` | Supervisor state (not `/tmp`), created on open |
| `/pd-runtime/agents/<id>.slot` | Agent with workspace `/ws`, from `wasm/seed/` |
| `PHRONESIS_JANET_PACK` | Default `/policy/shell.janet:/policy/seat.janet:/policy/packs.d` |
| `PHRONESIS_PACK_ROOT` | `/policy` |
| `PHRONESIS_DEV_PACK` | `1` |

### KEEPALIVE API (`wasm/embind_api.c`)

| Symbol | Role |
|--------|------|
| `pd_supervisor_open` | Open TCB; returns opaque handle |
| `pd_supervisor_close` | Close |
| `pd_check_shell` | Cap'n in, returns malloc'd Cap'n `PolicyDecision` (clears TRACE ring) |
| `pd_check_path` | Cap'n `PathCheck` to `PolicyDecision` |
| `pd_check_seat` | Cap'n `SeatCheck` to `PolicyDecision` |
| `pd_check_risk` | Cap'n `RiskCheck` to `PolicyDecision` |
| `pd_reload_shell_pack` | Cap'n `ReloadShellPack` to `PolicyDecision` |
| `pd_reload_pack_path` | Absolute path string, returns 0 / -1 / -2 (no Cap'n) |
| `pd_read_decision` | Decode decision + code for JS |
| `pd_clear_trace` | Clear TRACE ring (no-op without `PHRONESIS_TRACE`) |
| `pd_take_trace_json` | Malloc JSON array of TraceEvents; clears ring; free with `pd_free` |
| `pd_free` | Free malloc'd out buffers |

A build without `playground_trace` returns NULL from `pd_take_trace_json`.

## Astro site (Probe / Author UI)

Three-pane island under `playground/astro/` (Astro 5 + Preact):

| Route | Role |
|-------|------|
| `/` | Landing |
| `/play` | Probe (method form + decision + TRACE) and Author (MEMFS pack editor) |
| `/fixtures` | Fixture catalog |
| `/fixtures/<id>` | Fixture detail + link into `/play?fixture=` |
| `/encyclopedia` | PolicyReason index (all ordinals) |
| `/encyclopedia/<code>` | Per-code page (codegen + product notes) |

### Lazy WASM

`/play` renders HTML without loading WASM. Click **Load evaluator** to
dynamic-import `public/wasm/phronesis-playground.js` (copied from
`playground/dist-wasm` by `copy-wasm-assets.mjs` on `predev` / `prebuild`).

### Base path

Default `base` is `/phronesis/`, so the site can live below a group's Pages host.
Override:

```bash
PUBLIC_BASE=/ npm run build          # site at domain root
PUBLIC_BASE=/phronesis/ npm run build
```

### GitLab Pages (members-only)

The playground is **not** a public demo. Access level must be **Only project
members** (API: `pages_access_level=private`).

| Setting | Value |
|---------|--------|
| Pages access | **Only project members** |
| Public custom domain | **Do not** attach one for the playground |
| Live URL | GitLab `CI_PAGES_URL` + `/play/` |

In the GitLab UI, open Settings, then General, then Visibility, then Pages, and choose *Only project members*.
Under Deploy, open Pages to view the site URL after the first deployment.

**Checklist / API assert:**

```bash
bash playground/scripts/assert-pages-private.sh          # print checklist
bash playground/scripts/assert-pages-private.sh --check  # glab / token API
```

#### Publish path

The workflow in `.github/` builds and checks the evaluator and does not publish the
site. A job that does runs `playground/wasm/build.sh`, then
`playground/scripts/build-site.sh`, and hands `playground/astro/dist` to Pages as
`public/`. `build-site.sh` only warns when `playground/dist-wasm` is missing, so the
job has to build the evaluator first: without it `/play` cannot load one.

### Build site (no emcc)

```bash
# Required for a working /play: the output of playground/wasm/build.sh
ls playground/dist-wasm/phronesis-playground.{js,wasm,data}

cd playground/astro
npm ci
npm run build    # writes playground/astro/dist/

# or from repo root:
pixi run playground-build
# / bash playground/scripts/build-site.sh
```

Dev server:

```bash
cd playground/astro && npm run dev
# open /play, click Load evaluator, pick fixture curl_sh_deny, check DENY / 24 / trace
```

### Share URL

Hash payload `#v1.<base64url(JSON)>` carries mode + method + request fields.
**Share URL** warns when argv looks secret (such as `glpat-`, `ghp_`, or basic-auth tokens).

### Author mode

Edit MEMFS files under `/policy/` (entry `shell.janet` + `lib/*.janet`), then
**Write + reload pack** (`pd_reload_pack_path` / `pd_reload_shell_pack`).
Next Probe `checkShell` uses the reloaded pack.
