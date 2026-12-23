/**
 * The built evaluator, opened in Node. wasm-smoke.mjs and parity-node.mjs
 * share this module.
 *
 * PHRONESIS_PLAYGROUND_DIST names the directory of the built files. Without it
 * they come from playground/dist-wasm.
 */
import { existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

/** The checkout. */
export const root = join(dirname(fileURLToPath(import.meta.url)), "..", "..");

const dist =
  process.env.PHRONESIS_PLAYGROUND_DIST ?? join(root, "playground", "dist-wasm");

export const builtFiles = ["js", "wasm", "data"].map((extension) =>
  join(dist, `phronesis-playground.${extension}`),
);

/** Request method → export of wasm/embind_api.c. */
export const METHODS = {
  checkShell: "pd_check_shell",
  checkPath: "pd_check_path",
  checkSeat: "pd_check_seat",
  checkRisk: "pd_check_risk",
};

/** Load the module and open a supervisor on the file system it ships. */
export async function openEvaluator() {
  const [script] = builtFiles;
  if (!existsSync(script)) {
    throw new Error(`missing ${script}; playground/wasm/build.sh builds it`);
  }
  const { default: createModule } = await import(pathToFileURL(script).href);
  const Module = await createModule({ locateFile: (name) => join(dist, name) });
  const supervisor = Module.ccall(
    "pd_supervisor_open",
    "number",
    ["string", "string"],
    ["/pd-state", "/pd-runtime"],
  );
  if (!supervisor) throw new Error("pd_supervisor_open returned null");

  return {
    /** Write files into the module: absolute path → text. */
    write(files) {
      for (const [path, text] of Object.entries(files)) {
        if (!path.startsWith("/")) throw new Error(`path must be absolute: ${path}`);
        Module.FS.mkdirTree(dirname(path));
        Module.FS.writeFile(path, text);
      }
    },

    /** Load the packs of a colon-separated spec in place of the current ones. */
    reloadPacks(spec) {
      const rc = Module.ccall("pd_reload_pack_path", "number", ["string"], [spec]);
      if (rc !== 0) throw new Error(`pd_reload_pack_path(${spec}) returned ${rc}`);
    },

    /** Decision and PolicyReason ordinals for a Cap'n request. */
    check(method, request) {
      const name = METHODS[method];
      const input = Module._malloc(request.length);
      const results = Module._malloc(12); // reply pointer, decision, code
      Module.HEAPU8.set(request, input);
      const length = Module[`_${name}`](supervisor, input, request.length, results);
      Module._free(input);
      if (length < 0) throw new Error(`${name} returned ${length}`);
      const reply = Module.getValue(results, "i32");
      const rc = Module._pd_read_decision(reply, length, results + 4, results + 8);
      if (rc !== 0) throw new Error(`pd_read_decision returned ${rc}`);
      const answer = {
        decision: Module.getValue(results + 4, "i32"),
        code: Module.getValue(results + 8, "i32"),
      };
      Module._pd_free(reply);
      Module._free(results);
      return answer;
    },

    /** The recorded events, or null in a build without the trace ring. */
    takeTrace() {
      const json = Module._pd_take_trace_json();
      if (!json) return null;
      const text = Module.UTF8ToString(json);
      Module._pd_free(json);
      return JSON.parse(text);
    },

    clearTrace: () => Module._pd_clear_trace(),
    close: () => Module._pd_supervisor_close(supervisor),
  };
}
