#!/usr/bin/env node
/**
 * Run every JSON fixture under playground/fixtures/{shell,path,seat,risk}/ in
 * the built evaluator and compare Decision and PolicyReason.
 *
 * capnp-encode.mjs encodes the request. A fixture with `bin` also names the
 * same request as the C library writes it (export_shell_msg.c), and that one
 * has to get the same answer.
 *
 * Exit 0: "parity OK N fixtures". Exit 1: a mismatch, or no evaluator.
 */
import assert from "node:assert/strict";
import { readdirSync, readFileSync } from "node:fs";
import { dirname, join, relative } from "node:path";
import { encodeFixtureRequest } from "./capnp-encode.mjs";
import { METHODS, openEvaluator, root } from "./evaluator.mjs";

const files = ["shell", "path", "seat", "risk"].flatMap((domain) => {
  const dir = join(root, "playground/fixtures", domain);
  const names = readdirSync(dir).filter((name) => name.endsWith(".json"));
  return names.sort().map((name) => join(dir, name));
});

const evaluator = await openEvaluator();
let failed = 0;
for (const file of files) {
  const name = relative(root, file);
  try {
    const fixture = JSON.parse(readFileSync(file, "utf8"));
    assert.ok(METHODS[fixture.method], `unsupported method ${fixture.method}`);
    const requests = [encodeFixtureRequest(fixture)];
    if (fixture.bin) requests.push(readFileSync(join(dirname(file), fixture.bin)));
    evaluator.write(fixture.memfs ?? {});
    for (const request of requests) {
      assert.deepEqual(evaluator.check(fixture.method, request), fixture.expect);
    }
    const { decision, code } = fixture.expect;
    console.log(`OK ${name} decision=${decision} code=${code}`);
  } catch (error) {
    failed += 1;
    console.error(`FAIL ${name}: ${error.message}`);
  }
}
evaluator.close();

if (failed > 0) {
  console.error(`parity FAILED: ${failed} of ${files.length} fixtures`);
  process.exit(1);
}
console.log(`parity OK ${files.length} fixtures`);
